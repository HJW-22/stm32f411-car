/**
 * @file    main.c
 * @brief   STM32F411 校赛小车扩展板 —— 启动/初始化 + 电机输出 + 主循环
 *
 *  🔴 2026-10-04：原来 1651 行的 main.c 拆成三份（**行为一字未改**）：
 *      cmd.c  —— 命令解析与分发（cmd_handle / parse_sub·parse_count / 帮助）
 *      task.c —— 全部调度任务（控制环 / 遥测 / 诊断）+ 任务表 g_tasks[]
 *      main.c —— 本文件：运行时状态 / PWM+电机 / 链路守护 / ADC / main()
 *      app.h  —— 三者共享的内部符号（占空比命令、遥测开关、PWM 重载值……）
 *
 *  硬件 : WeAct MiniSTM32F4x1 (STM32F411CEU6 @100MHz) + 扩展板
 *  工具 : VS Code + EIDE + arm-none-eabi-gcc + OpenOCD
 *  引脚 : 全部集中在 board.h —— 与 硬件手册.md / 信号流图.md 对齐
 */

#include "board.h"
#include "auto.h"
#include "bsp.h"
#include "encoder.h"
#include "odom.h" /* 🔴 P1：里程积分（吃双编码器）*/
#include "esp8266.h"
#include "blackbox.h" /* O 命令：控制环黑匣子 */
#include "hmi.h"
#include "race.h"
#include "imu.h"
#include "speed.h"
#include "tof.h"
#include "track.h"
#include "turn.h"
#include "wifi_config.h"
#include "sched.h"
#include <math.h>
#include "app.h" /* fabsf：死区自测判"轮子动了没有" */
#include <stdio.h>
#include <stdlib.h>

TIM_HandleTypeDef htim2;
ADC_HandleTypeDef hadc1;

/* ---------------------------------------------------------------- 运行时状态 */
float g_duty_l = 0.0f;    /* 左轮命令 -1.0 ~ +1.0 */
float g_duty_r = 0.0f;    /* 右轮命令 */
uint8_t g_telemetry = 1U; /* 1 = 每秒打印一次状态 */

/* 调参模式（见 task_tune）：1 = 开。
 * 报文以 'T' 开头，跟 1 Hz 遥测的 '[' 区分得开，PC 脚本好抓。*/

uint8_t g_tune = 0U;

/* 死区自测的入口（定义在后面，这里先声明：命令处理要用）*/
void start_deadzone_sweep(void);

/* ---- 防撞保护接口（实现在 task_steer 上面，命令处理要用，所以先声明）----
 * 🔴 加它的原因：**我第一次跑巡线测试时车撞墙了** —— 完全没管前方。
 *    以后任何"让车自己跑"的测试，默认都要有这层兜底。*/

uint8_t wall_guard_on(void);
uint16_t wall_guard_mm(void);
uint8_t wall_stopped(void);
void wall_guard_set(uint8_t on);
void wall_guard_set_mm(uint16_t mm);
void wall_clear(void);

/* PWM 的 ARR —— 🔴 2026-10-04 起**固定 20 kHz，只读**。
 * TIM2 计数时钟 100 MHz → f_PWM = 100 MHz / (ARR+1) → MOT_PWM_ARR=4999 ⇒ 20 kHz
 *
 *  为什么去掉运行时的 `F P <kHz>`：20/30 kHz 切换只在排查电机啸叫时用过一两次，
 *  而 A4950 的 I_BB 规格是按 f_PWM < 30 kHz 给的 —— 留一个能把它调超的接口没有收益。
 *  ⇒ 要改频率就改 `board.h` 的 `MOT_PWM_ARR`（编译期定死）。*/
const uint16_t g_pwm_arr = MOT_PWM_ARR;

/* 某个轮子转的方向和命令相反时，把对应那行改成 1
 * 🔴 注意 09-26 定稿起 CN3/CN4 的 1/6 脚与 OUT1/OUT2 对应翻转过（硬件手册 §8.3）
 * 📌 2026-10-01 实测（两轮都挂 0.55）：左轮正 PWM = 前进 ✅；右轮正 PWM = 后退 ❌ */
#define MOT_L_INVERT 0
#define MOT_R_INVERT 1

/* ---------------------------------------------------------------- TIM2 四路 PWM（20 kHz）*/
static void motor_pwm_init(void) {
  GPIO_InitTypeDef g = {0};
  TIM_OC_InitTypeDef oc = {0};
  TIM_MasterConfigTypeDef mc = {0};

  __HAL_RCC_TIM2_CLK_ENABLE();

  g.Pin = MOT_R_IN2_PIN | MOT_R_IN1_PIN | MOT_L_IN2_PIN | MOT_L_IN1_PIN;
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF1_TIM2;
  HAL_GPIO_Init(MOT_GPIO_PORT, &g);

  htim2.Instance = MOT_PWM_TIM;
  htim2.Init.Prescaler = 0;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = MOT_PWM_ARR; /* 100 MHz / 5000 = 20 kHz */
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_PWM_Init(&htim2) != HAL_OK)
    Error_Handler();

  oc.OCMode = TIM_OCMODE_PWM1;
  oc.Pulse = 0;
  oc.OCPolarity = TIM_OCPOLARITY_HIGH;
  oc.OCFastMode = TIM_OCFAST_DISABLE;
  HAL_TIM_PWM_ConfigChannel(&htim2, &oc, TIM_CHANNEL_1);
  HAL_TIM_PWM_ConfigChannel(&htim2, &oc, TIM_CHANNEL_2);
  HAL_TIM_PWM_ConfigChannel(&htim2, &oc, TIM_CHANNEL_3);
  HAL_TIM_PWM_ConfigChannel(&htim2, &oc, TIM_CHANNEL_4);

  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1);
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_2);
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_3);
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_4);

  mc.MasterOutputTrigger = TIM_TRGO_RESET;
  mc.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  HAL_TIMEx_MasterConfigSynchronization(&htim2, &mc);
}

/**
 * @brief 设置一个轮子的占空比（互补驱动 / locked-antiphase）
 * @param ch_fwd 正转通道（IN2）
 * @param ch_rev 反转通道（IN1）
 * @param duty   [-1.0, +1.0]，正 = 前进；|duty| < 0.02 时两路都 0（滑行）
 *
 * 🔴 2026-10-01 实测：原来用"单极性 PWM（一路 PWM、另一路 0）"时，
 *    A4950 的关断相是**刹车**而不是续流，低占空比扭矩被吃光 ——
 *    编码器实测 0.30/0.55 都是 **0 counts/s**（完全不转），直到 0.75 才起转。
 *    改成两路互补后，任何占空比下电流都是连续的，低速就能平稳驱动。
 */
void motor_set(uint32_t ch_fwd, uint32_t ch_rev, float duty) {
  uint16_t a, b;

  if (duty > 1.0f)
    duty = 1.0f;
  if (duty < -1.0f)
    duty = -1.0f;

  if ((duty < 0.02f) && (duty > -0.02f)) { /* 停：两路全 0 -> 高阻滑行 */
    __HAL_TIM_SET_COMPARE(&htim2, ch_fwd, 0);
    __HAL_TIM_SET_COMPARE(&htim2, ch_rev, 0);
    return;
  }

  /* duty=+1 -> fwd 100% / rev 0%；duty=0 -> 各 50%；duty=-1 -> fwd 0% / rev 100% */
  a = (uint16_t)((duty + 1.0f) * 0.5f * (float)(g_pwm_arr + 1U));
  b = (uint16_t)((1.0f - duty) * 0.5f * (float)(g_pwm_arr + 1U));
  if (a > (g_pwm_arr + 1U))
    a = g_pwm_arr + 1U;
  if (b > (g_pwm_arr + 1U))
    b = g_pwm_arr + 1U;

  __HAL_TIM_SET_COMPARE(&htim2, ch_fwd, a);
  __HAL_TIM_SET_COMPARE(&htim2, ch_rev, b);
}

void motor_stop(void) /* 滑行 */
{
  motor_set(MOT_L_FWD_CH, MOT_L_REV_CH, 0.0f);
  motor_set(MOT_R_FWD_CH, MOT_R_REV_CH, 0.0f);
}

void motor_apply(void) {
  motor_set(MOT_L_FWD_CH, MOT_L_REV_CH, g_duty_l * (MOT_L_INVERT ? -1.0f : 1.0f));
  motor_set(MOT_R_FWD_CH, MOT_R_REV_CH, g_duty_r * (MOT_R_INVERT ? -1.0f : 1.0f));
}

/**
 * @brief 给速度环（speed.c）用的最终写入口：直接按左右占空比驱动电机
 *        与 motor_apply() 的区别：它不看 g_duty_l/g_duty_r，只认传进来的值。
 */
void motor_drive(float duty_l, float duty_r) {
  if (duty_l > 1.0f)
    duty_l = 1.0f;
  if (duty_l < -1.0f)
    duty_l = -1.0f;
  if (duty_r > 1.0f)
    duty_r = 1.0f;
  if (duty_r < -1.0f)
    duty_r = -1.0f;
  motor_set(MOT_L_FWD_CH, MOT_L_REV_CH, duty_l * (MOT_L_INVERT ? -1.0f : 1.0f));
  motor_set(MOT_R_FWD_CH, MOT_R_REV_CH, duty_r * (MOT_R_INVERT ? -1.0f : 1.0f));
}

/* ---------------------------------------------------------------- 链路守护
 * 🔴 2026-10-04 加。为什么必须有：
 *    `L`/`R` 是**开环**命令 —— 只写 g_duty_l/r 再 motor_set 一次，
 *    之后**没有任何东西会去刷新或清掉它**。
 *    所以 TCP 一断（网页关了 / 车走远 / ESP 掉线），车会以最后那个占空比
 *    **一直跑下去**。实测踩到：车原地保持 L=+0.60 R=-0.60 直到撞停。
 *
 *    这不是"遥控车该有的行为" —— 遥控信号丢了必须停。
 *
 *  ⚠️ 只停**开环手动**这一路。自主模式（巡线 / 避障 / 定角转弯 / 终点往返）
 *     自己有闭环，断链不影响它们把车停下来，所以不打断（否则黑色匣子倒数据时
 *     巡线会莫名断掉）。
 *  🔴 2026-10-04 第二轮改：**它现在和看门狗走同一条路**（watchdog_stop）——
 *     斜坡停车（默认 150 ms）+ **上锁**（要回中位才能再给动力）。
 *     原来这里是硬停 + 不上锁：硬停会点头，不上锁则下一条心跳就把车点着了。*/
void link_guard_stop(void) {
  race_note_stop(RACE_STOP_TCP);
  watchdog_stop();
  printf("[链路守护] TCP 断开 → 斜坡停车 + 上锁（回中位：X 或 L 0 + R 0）\r\n");
}

/* ================================================================ 🔴 保护停车的斜坡
 *  2026-10-04 第二轮加。为什么不是硬停：
 *    · 硬停（占空比一步到 0）在 0.6~0.8 m/s 时会点头、啃齿轮；
 *    · 丢链路/看门狗触发时车往往正在跑，硬停还可能把车甩到线外（脱轨判重来）。
 *  ⇒ 在 g_ramp_stop_ms（默认 150 ms）里把**当前施加的占空比**线性收到 0，收完再真正停车。
 *
 *  ⚠️ 两点必须记住：
 *    ① `X` 急停**不走这条路**（它是硬停）—— 人按的急停必须立刻生效；
 *    ② 斜坡期间**继续接受中位命令**（那正是解锁需要的），但拒绝任何新的动力命令。
 *  ⚠️ 两个量要分清：
 *     · `s_ramp_all_l/r` = **斜坡的起点**，也就是触发那一刻真正在施加的占空比
 *       （开环 = 命令值；闭环 = 速度环最后一次的输出 `speed_output()`）。
 *       插值就是在这个值和 0 之间做的 —— 必须用**实际输出**，
 *       不能用当前占空比逐帧递减：闭环下速度环会把降下去的那点顶回来，越收越慢。
 *     · `s_ramp_cmd_l/r` = **记录下来的完整命令值**，只用于区分"开环 / 闭环"，
 *       以及斜坡结束后把速度环目标清零（否则锁着的时候还残留目标）。*/
static uint8_t s_ramp_on = 0U;
static uint32_t s_ramp_t0 = 0U;
static float s_ramp_all_l = 0.0f, s_ramp_all_r = 0.0f; /* 斜坡起点 = 触发时的实际占空比 */
static float s_ramp_cmd_l = 0.0f, s_ramp_cmd_r = 0.0f; /* 记录的命令值（开环 duty / 闭环 m/s）*/

void failsafe_ramp_abort(void) {
  /* ⚠️ 这里**不能**因为"没有斜坡在跑"就提前 return：
   *    斜坡跑完的那一拍，占空比已经归零，但 m/s 目标/积分还有残值；
   *    此时人按 X 解锁，若不清理，解锁后下一次启动会带着陈旧目标冲出去。
   *    ⇒ 无条件是"让一切安静下来"，这是 X 的语义。
   *    （2026-10-04 主机测试 hosttest 抓到的真 bug：原来提前 return ⇒ 解锁失败。）*/
  s_ramp_on = 0U;
  g_duty_l = 0.0f;
  g_duty_r = 0.0f;
  speed_set_both(0.0f); /* 闭环：清掉残留目标 + 积分 */
  motor_stop();
}

static void failsafe_ramp_start(void) {
  s_ramp_t0 = HAL_GetTick();
  if (speed_enabled()) {
    /* 闭环：占空比是速度环自己写的 ⇒ 起点取它最后一次的输出，
     * 然后**先关掉它**（否则它每 10 ms 又把占空比顶回去）。*/
    s_ramp_all_l = speed_output(0);
    s_ramp_all_r = speed_output(1);
    s_ramp_cmd_l = speed_target(0);
    s_ramp_cmd_r = speed_target(1);
    speed_set_both(0.0f);
    speed_enable(0); /* ⚠️ 它内部会 motor_drive(0,0)：下面第一拍就按斜坡起点重写 */
  } else {
    s_ramp_all_l = g_duty_l;
    s_ramp_all_r = g_duty_r;
    s_ramp_cmd_l = g_duty_l;
    s_ramp_cmd_r = g_duty_r;
  }
  if (g_ramp_stop_ms == 0U) { /* 斜坡时长为 0 = 退回硬停 */
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    s_ramp_all_l = s_ramp_all_r = 0.0f;
    motor_stop();
    return;
  }
  s_ramp_on = 1U;
}

/* 1 ms 推进（task_enc 调用）。返回 1 = 斜坡还在进行 */
uint8_t failsafe_ramp_active(void) {
  return s_ramp_on;
}

void failsafe_ramp_tick(void) {
  uint32_t el;
  float k;

  if (!s_ramp_on)
    return;

  el = HAL_GetTick() - s_ramp_t0;
  if (el >= g_ramp_stop_ms) {
    s_ramp_on = 0U;
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    if (g_safe_lock) {
      /* 兜底：开环残留的 g_duty 已清零；闭环残留的目标也清掉 */
      g_duty_l = 0.0f;
      g_duty_r = 0.0f;
    } else {
      /* 没上锁（纯 M Z 调试）⇒ 把命令值恢复回去，别把用户的设置吃掉了 */
      if (s_ramp_cmd_l != 0.0f || s_ramp_cmd_r != 0.0f) {
        g_duty_l = s_ramp_cmd_l;
        g_duty_r = s_ramp_cmd_r;
        motor_apply();
      }
    }
    return;
  }
  k = (float)el / (float)g_ramp_stop_ms;
  if (k > 1.0f)
    k = 1.0f;
  motor_drive(s_ramp_all_l * (1.0f - k), s_ramp_all_r * (1.0f - k));
}

void watchdog_stop(void) {
  /* ⚠️ 这里**不要**先调 failsafe_ramp_abort()：它会把 g_duty_* 清零，
   *    而斜坡的起点正是当前的占空比 ⇒ 斜坡会从 0 开始（等于没斜坡）。
   *    不调是安全的：能走到这里就说明"有动力在输出、且没上锁"，
   *    此时不可能有斜坡在跑（斜坡一开始就立刻上锁了）。
   *    （2026-10-04 主机测试 hosttest 抓到的真 bug。）*/
  failsafe_ramp_start();
  auto_enable(0);  /* 避障会自己 speed_enable(1)，必须关（同链路守护）*/
  track_follow(0); /* 巡线会自己写目标速度 */
  turn_stop();     /* 定角转弯同理 */
  failsafe_lock(); /* 上锁：neutral-first */
}

void failsafe_release(void) {
  failsafe_ramp_abort(); /* 人按了 X ⇒ 立刻硬停，不等斜坡 */
  failsafe_clear_lock(); /* X 本身就是"两轮同时回中位" ⇒ 直接清锁 */
}

/* ---------------------------------------------------------------- ADC1: PB0 按键梯田 + PB1 电池 */
static void adc_init(void) {
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_ADC1_CLK_ENABLE();

  g.Pin = KEY_ADC_PIN | BAT_ADC_PIN;
  g.Mode = GPIO_MODE_ANALOG;
  g.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(ADC_GPIO_PORT, &g); /* PB0 = 按键梯田, PB1 = 电池电压 */

  /* 🔴 PA4 = 循迹模块 OUT（ADC1_IN4）也要配成模拟输入：
   *    不配的话引脚停在复位后的"浮空输入"，数字输入缓冲还开着，会引进噪声。*/
  g.Pin = TRK_OUT_PIN;
  HAL_GPIO_Init(TRK_GPIO_PORT, &g); /* PA4 */

  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4; /* 100/4 = 25 MHz, 上限 36 MHz */
  hadc1.Init.Resolution = ADC_RESOLUTION_12B;
  hadc1.Init.ScanConvMode = DISABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
  hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.NbrOfConversion = 1;
  hadc1.Init.DMAContinuousRequests = DISABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
    Error_Handler();
}

static uint16_t adc_read(uint32_t channel) {
  ADC_ChannelConfTypeDef ch = {0};
  ch.Channel = channel;
  ch.Rank = 1;
  ch.SamplingTime = ADC_SAMPLETIME_84CYCLES;
  ch.Offset = 0;
  if (HAL_ADC_ConfigChannel(&hadc1, &ch) != HAL_OK)
    return 0;

  HAL_ADC_Start(&hadc1);
  HAL_ADC_PollForConversion(&hadc1, 10);
  uint16_t v = (uint16_t)HAL_ADC_GetValue(&hadc1);
  HAL_ADC_Stop(&hadc1);
  return v;
}

float battery_volts(void) {
  return (float)adc_read(ADC_CHANNEL_9) * BAT_MV_PER_COUNT / 1000.0f; /* PB1 = ADC1_IN9 */
}

/* 给其它模块用的 ADC 读入口（track.c 要读 PA4 = ADC1_IN4 的 8 路灰度）*/
uint16_t board_adc_read(uint32_t channel) {
  return adc_read(channel);
}

/* ---------------------------------------------------------------- TCP 命令处理
 * 协议：一行一条，大小写不限，行尾 \r\n
 *   L 0.3   左轮占空比（最大 ±CMD_DUTY_MAX）
 *   R -0.3  右轮占空比
 *   X       急停（两轮占空比清零）
 *   N L/R/0 诊断：该轮 IN2 输出 100% 静态（万用表才好量）
 *   T       遥测开关
 *   ?       帮助
 */
float clampf(float v, float lo, float hi) {
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}

/* ---------------------------------------------------------------- main */
int main(void) {
  HAL_Init();
  bsp_init();       /* 时钟 100 MHz + GPIO + USART1 */
  motor_pwm_init(); /* 先把 TIM2 起起来，但占空比全 0 */
  enc_init();       /* TIM3/TIM4 编码器接口（S2）*/
  speed_init();     /* 速度环 S3 —— 默认关闭，用 V / U 命令打开 */
  auto_init();      /* 自动避障 —— 默认关闭，用 A 命令打开 */
  track_init();     /* 8 路灰度循迹 —— 默认关闭，用 G 命令打开 */
  turn_init();      /* 定角度转弯 —— 用 Y 命令触发 */
  adc_init();
  hmi_led_init();        /* WS2812B（PB2 bit-bang）*/
  hmi_led_set(0, 0, 32); /* 开机亮暗蓝 = "系统起来了"（WS2812B 会锁存，之后不动它）*/
  hmi_tft_init();        /* ST7789（SPI2）—— 复位+厂家初始化序列，约 200 ms */
  hmi_tft_fill(C_BLACK);
  race_init();
  tof_init(); /* VL53L1X 激光测距（I2C1: PB8/PB9 + XSHUT=PB3）*/
  imu_init(); /* BMI270（同一条 I2C1，0x68）—— 必须在 tof_init 之后 */

  printf("\r\n\r\n");
  printf("========================================\r\n");
  printf(" STM32F411 校赛小车扩展板\r\n");
  printf("========================================\r\n");
  printf(" SYSCLK : %lu Hz (HSE 25MHz, PLLM=25 N=200 P=2)\r\n", (unsigned long)HAL_RCC_GetHCLKFreq());
  printf(" HCLK   : %lu Hz\r\n", (unsigned long)HAL_RCC_GetHCLKFreq());
  printf(" PCLK1  : %lu Hz\r\n", (unsigned long)HAL_RCC_GetPCLK1Freq());
  printf(" PCLK2  : %lu Hz\r\n", (unsigned long)HAL_RCC_GetPCLK2Freq());
  printf(" 遥控(UART1)  : %lu bps  (PA9/PA10 = DAP_Link串口)\r\n", (unsigned long)BT_BAUD);
  printf(" 调试(USART6) : %lu bps (PA11/PA12/PA15 =ESP8266WIFI)  -> %s:%s\r\n", (unsigned long)ESP_BAUD,
         WIFI_SRV_IP, WIFI_SRV_PORT);
  printf("----------------------------------------\r\n");
  printf("\r\n>>> 系统就绪<<<\r\n");

  /* WiFi 调试通道：只初始化，真正的连接在 esp_task() 里做（失败不影响行车）*/
  esp_hw_init(WIFI_UART_BAUD);

  /* 🔴 2026-10-10 删掉了这里的一次 `dwt_init()`：`bsp_init()` 里已经调过一次
   *    （bsp.c 的 `bsp_init()` 末尾），再调一次只会把 `DWT->CYCCNT` **清零**、
   *    没有任何好处。（调度器量各环耗时已改用 SysTick 毫秒，不受影响。）*/
  sched_init(); /* 把周期表挂上去 */

  char line[64];

  while (1) {
    /* 心跳灯已经在 SysTick 中断里翻（heartbeat.c），主循环不用管。
     * 所以"PC13 还在闪"就证明中断没死，问题只可能在主循环/外设。*/

    sched_run(); /* 🔴 所有控制环都在这里按周期跑（见 sched.c）*/

    /* --- 收 TCP 命令（放在调度之后：先保证控制环准时，再处理命令）--- */
    /* 🔴 2026-10-05：命令来源**必须分开传**（`CMD_SRC_WIFI` / `CMD_SRC_SER`）——
     *    看门狗只认**串口**那条线的命令（用户决定：WiFi 一刀切死，不喂狗）。
     *    见 cmd.c 的 cmd_handle()。*/
    if (!race_local()) {
      while (esp_get_line(line, (int)sizeof(line))) {
        cmd_handle(line, CMD_SRC_WIFI);
      }
    }

    /* --- 🔴 2026-10-04 加：也收**蓝牙（JDY-31 / USART1）**来的命令 ---
     * 为什么要它：ESP8266 那条路依赖"PC 的桥接服务活着 + TCP 通"，
     * 一旦其中任何一环出问题（桥接挂了、跨频段被挡），**车就完全没法控制**，
     * 而且分不清是车的问题还是网的问题。
     * 蓝牙这条是**独立链路**（PC 直接开 COM 口），用来交叉验证：
     *   蓝牙能控、WiFi 不能 ⇒ 问题在 ESP/网络那一侧，不在车
     *   两条都不行        ⇒ 问题在车
     * 🔴 2026-10-05：这条是**唯一**的驾驶链路（DAP 虚拟串口），也是**唯一**喂看门狗的路。*/
    while (bsp_rx1_get_line(line, (int)sizeof(line))) {
      if (!race_local() || race_allow_serial(line)) {
        /* Replies to COM commands must not follow a stale ESP TCP session. */
        uint8_t saved_silent = g_uart6_silent;
        g_uart6_silent = 1U;
        cmd_handle(line, CMD_SRC_SER);
        g_uart6_silent = saved_silent;
        if (race_local())
          g_power_src = 0U;
      }
    }

    /* 🔴 链路守护：TCP 一断 → 立刻停车（见 link_guard_stop 的注释）。
     *    放在收命令**之后**：万一"断开"和"最后一条命令"同一拍到达，
     *    以断开为准 —— 安全优先。*/
    if (esp_take_link_lost() && !race_local()) {
      link_guard_stop();
    }

    /* 🔴 ESP 刚连上 TCP 时补打一份"上电状态报告"。wasaaaaaaaaaaaaaaaaaa
     * 开机那 20 秒的 printf 走的是 USART1（蓝牙座），TCP 通道还没建立、全丢了。
     * 这里不做日志缓存，直接报**当前**状态 —— 更实用。*/
    {
      static uint8_t reported = 0;
      if (!reported && !race_local() && esp_online()) {
        reported = 1;
        printf("\r\n===== 上电状态报告 =====\r\n");
        printf("  电池 : %.2f V\r\n", (double)battery_volts());
        printf("  TOF  : %s\r\n", tof_online() ? "OK" : "★失败");
        if (imu_online()) {
          printf("  IMU  : OK（航向 %+.1f°，%s）\r\n", (double)imu_heading(),
                 imu_calibrated() ? "已标定" : "未标定，发 J C");
        } else {
          printf("  IMU  : ★失败（err=%d）—— 发 D 扫 I2C 总线\r\n", (int)imu_last_error());
        }
        printf("  灰度 : 发 G 自查 · 按键 : 发 K 自查 · 屏幕 : 发 S 自查\r\n");
        printf("========================\r\n");
      }
    }

    /* TODO v0.4：十字直行 / 脱线找回 / 终点门控 / 绕障状态机（见 控制架构-2026-10-02.md）*/
  }
}

/* ---------------------------------------------------------------- 错误处理 */
void Error_Handler(void) {
  __disable_irq();
  while (1) {
    LED_TOGGLE();
    for (volatile uint32_t i = 0; i < 400000; i++) {
    }
  }
}
