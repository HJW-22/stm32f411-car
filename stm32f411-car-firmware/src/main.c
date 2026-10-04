/**
 * @file    main.c
 * @brief   STM32F411 校赛小车扩展板 —— 启动/初始化 + 电机输出 + 主循环
 *
 *  🔴 2026-10-05：原来 1651 行的 main.c 拆成三份（**行为一字未改**）：
 *      cmd.c  —— 命令解析与分发（cmd_handle / parse_sub·parse_count / 帮助）
 *      task.c —— 全部调度任务（控制环 / 遥测 / 诊断）+ 任务表 g_tasks[]
 *      main.c —— 本文件：运行时状态 / PWM+电机 / 链路守护 / ADC / main()
 *      app.h  —— 三者共享的内部符号（占空比命令、遥测开关、PWM 重载值……）
 *      👉 想读代码：`手册/代码导读.md`（推荐阅读顺序 + 十条最容易看错的地方）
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
#include "esp_diag.h" /* W 3/4/5：ESP 复位脚电平诊断（驱动主体保持原版）*/
#include "blackbox.h" /* O 命令：控制环黑匣子 */
#include "finish.h"   /* 终点检测 + 自动掉头（自动调参时不用人手搬车）*/
#include "hmi.h"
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

/* 🔴 2026-10-02 新增：**高频航向输出**（命令 `Y H 1` / `Y H 0`）
 *  为什么需要：定角度转弯的"抖动 / 惯性续转 / 收敛过程"是 100 ms 级现象，
 *  1 Hz 的常规遥测根本看不清（误差全被采样点掩盖了）。
 *  这里每 YAW_FAST_MS 打一行**只有航向和偏航率**的短报文 ——
 *  115200 下约 20 字节 ≈ 1.7 ms，100 Hz 也只占约 17% 带宽。
 *  ⚠️ 只打两个数，别往这行里加别的东西，否则高频率会被串口拖垮。*/

uint8_t g_yaw_fast = 0U; /* 1 = 高频航向输出开（周期由调度器管）*/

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

/* 当前 PWM 的 ARR（可用 `F <kHz>` 命令运行时改）
 * TIM2 计数时钟 100 MHz → f_PWM = 100 MHz / (ARR+1)
 *   20 kHz → 4999（默认）  25 kHz → 3999  30 kHz → 3332
 * ⚠️ A4950 的 I_BB 规格是按 f_PWM < 30 kHz 给的，别超过 30 kHz。*/
uint16_t g_pwm_arr = MOT_PWM_ARR;
uint32_t g_buzz_until = 0; /* 🔴 蜂鸣器到期时刻（0 = 没在响）；见 B 命令 */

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
 *  ⚠️ 顺序很重要：**先 motor_stop() 再复位别的**。反过来会有窗口期，
 *     被 speed_enable(0) → motor_drive(0,0) 之外的路径把占空比又写回去。
 */
void link_guard_stop(void) {
  g_duty_l = 0.0f;
  g_duty_r = 0.0f;
  motor_stop();    /* ← 先把 PWM 打到 0，这是唯一真正管用的一步 */
  speed_enable(0); /* 关速度环（它每 10 ms 会 writer motor_drive）*/
  track_follow(0); /* 关巡线（丢线时它会自己写目标速度）*/
  turn_stop();     /* 关定角转弯 */
  printf("[链路守护] TCP 断开 → 已停车（开环占空比清零）\r\n");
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
  hmi_tft_bars();        /* 🔴 开机必须画一屏！只 init 不画 = 显存是随机值 → 花屏 */
  tof_init();            /* VL53L1X 激光测距（I2C1: PB8/PB9 + XSHUT=PB3）*/
  imu_init();            /* BMI270（同一条 I2C1，0x68）—— 必须在 tof_init 之后 */

  printf("\r\n\r\n");
  printf("========================================\r\n");
  printf(" STM32F411 校赛小车扩展板 · 固件 v0.4（可运行时调参版）\r\n");
  printf("========================================\r\n");
  printf(" SYSCLK : %lu Hz (HSE 25MHz, PLLM=25 N=200 P=2)\r\n", (unsigned long)HAL_RCC_GetHCLKFreq());
  printf(" HCLK   : %lu Hz\r\n", (unsigned long)HAL_RCC_GetHCLKFreq());
  printf(" PCLK1  : %lu Hz\r\n", (unsigned long)HAL_RCC_GetPCLK1Freq());
  printf(" PCLK2  : %lu Hz\r\n", (unsigned long)HAL_RCC_GetPCLK2Freq());
  printf(" UART1  : %lu bps  (PA9/PA10 = 蓝牙 JDY-31 + 调试)\r\n", (unsigned long)BT_BAUD);
  printf(" WiFi   : USART6 115200 -> %s:%s\r\n", WIFI_SRV_IP, WIFI_SRV_PORT);
  printf(" 注意   : WeAct 板载 KEY 已物理拆除，PA0 只作右电机 IN2\r\n");
  printf("----------------------------------------\r\n");
  printf("\r\n>>> 系统就绪。电机占空比 0（滑行）。\r\n");

  /* WiFi 调试通道：只初始化，真正的连接在 esp_task() 里做（失败不影响行车）*/
  esp_hw_init(WIFI_UART_BAUD);

  dwt_init();   /* 微秒计时（调度器用）*/
  sched_init(); /* 把周期表挂上去 */

  char line[64];

  while (1) {
    /* 心跳灯已经在 SysTick 中断里翻（heartbeat.c），主循环不用管。
     * 所以"PC13 还在闪"就证明中断没死，问题只可能在主循环/外设。*/

    sched_run(); /* 🔴 所有控制环都在这里按周期跑（见 sched.c）*/

    /* --- 收 TCP 命令（放在调度之后：先保证控制环准时，再处理命令）--- */
    while (esp_get_line(line, (int)sizeof(line))) {
      cmd_handle(line);
    }

    /* --- 🔴 2026-10-04 加：也收**蓝牙（JDY-31 / USART1）**来的命令 ---
     * 为什么要它：ESP8266 那条路依赖"PC 的桥接服务活着 + TCP 通"，
     * 一旦其中任何一环出问题（桥接挂了、跨频段被挡），**车就完全没法控制**，
     * 而且分不清是车的问题还是网的问题。
     * 蓝牙这条是**独立链路**（PC 直接开 COM 口），用来交叉验证：
     *   蓝牙能控、WiFi 不能 ⇒ 问题在 ESP/网络那一侧，不在车
     *   两条都不行        ⇒ 问题在车
     * ⚠️ 两条路的命令走**同一个 cmd_handle()**，所以行为完全一致。*/
    while (bsp_rx1_get_line(line, (int)sizeof(line))) {
      cmd_handle(line);
    }

    /* 🔴 链路守护：TCP 一断 → 立刻停车（见 link_guard_stop 的注释）。
     *    放在收命令**之后**：万一"断开"和"最后一条命令"同一拍到达，
     *    以断开为准 —— 安全优先。*/
    if (esp_take_link_lost()) {
      link_guard_stop();
    }

    /* 🔴 ESP 刚连上 TCP 时补打一份"上电状态报告"。
     * 开机那 20 秒的 printf 走的是 USART1（蓝牙座），TCP 通道还没建立、全丢了。
     * 这里不做日志缓存，直接报**当前**状态 —— 更实用。*/
    {
      static uint8_t reported = 0;
      if (!reported && esp_online()) {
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
