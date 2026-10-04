/**
 * @file    main.c
 * @brief   STM32F411 校赛小车扩展板 —— 固件 v0.3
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
#include <math.h> /* fabsf：死区自测判"轮子动了没有" */
#include <stdio.h>
#include <stdlib.h>

TIM_HandleTypeDef htim2;
ADC_HandleTypeDef hadc1;

/* ---------------------------------------------------------------- 运行时状态 */
static float g_duty_l = 0.0f;    /* 左轮命令 -1.0 ~ +1.0 */
static float g_duty_r = 0.0f;    /* 右轮命令 */
static uint8_t g_telemetry = 1U; /* 1 = 每秒打印一次状态 */

/* 🔴 2026-10-02 新增：**高频航向输出**（命令 `Y H 1` / `Y H 0`）
 *  为什么需要：定角度转弯的"抖动 / 惯性续转 / 收敛过程"是 100 ms 级现象，
 *  1 Hz 的常规遥测根本看不清（误差全被采样点掩盖了）。
 *  这里每 YAW_FAST_MS 打一行**只有航向和偏航率**的短报文 ——
 *  115200 下约 20 字节 ≈ 1.7 ms，100 Hz 也只占约 17% 带宽。
 *  ⚠️ 只打两个数，别往这行里加别的东西，否则高频率会被串口拖垮。*/
#define YAW_FAST_MS 10U
static uint8_t g_yaw_fast = 0U; /* 1 = 高频航向输出开（周期由调度器管）*/

/* 调参模式（见 task_tune）：1 = 开。
 * 报文以 'T' 开头，跟 1 Hz 遥测的 '[' 区分得开，PC 脚本好抓。*/
#define TUNE_PERIOD_MS 20U
static uint8_t g_tune = 0U;

/* 死区自测的入口（定义在后面，这里先声明：命令处理要用）*/
static void start_deadzone_sweep(void);

/* ---- 防撞保护接口（实现在 task_steer 上面，命令处理要用，所以先声明）----
 * 🔴 加它的原因：**我第一次跑巡线测试时车撞墙了** —— 完全没管前方。
 *    以后任何"让车自己跑"的测试，默认都要有这层兜底。*/
#define WALL_GUARD_MM 250U /* 默认：前方 25 cm 内停车 */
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
static uint16_t s_pwm_arr = MOT_PWM_ARR;
static uint32_t s_buzz_until = 0; /* 🔴 蜂鸣器到期时刻（0 = 没在响）；见 B 命令 */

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
  a = (uint16_t)((duty + 1.0f) * 0.5f * (float)(s_pwm_arr + 1U));
  b = (uint16_t)((1.0f - duty) * 0.5f * (float)(s_pwm_arr + 1U));
  if (a > (s_pwm_arr + 1U))
    a = s_pwm_arr + 1U;
  if (b > (s_pwm_arr + 1U))
    b = s_pwm_arr + 1U;

  __HAL_TIM_SET_COMPARE(&htim2, ch_fwd, a);
  __HAL_TIM_SET_COMPARE(&htim2, ch_rev, b);
}

void motor_stop(void) /* 滑行 */
{
  motor_set(MOT_L_FWD_CH, MOT_L_REV_CH, 0.0f);
  motor_set(MOT_R_FWD_CH, MOT_R_REV_CH, 0.0f);
}

static void motor_apply(void) {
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
static void link_guard_stop(void) {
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

static float battery_volts(void) {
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
static float clampf(float v, float lo, float hi) {
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}

/* ---------------------------------------------------------------- 参数解析小工具
 * 🔴 别用 sscanf("%f")！newlib-nano 默认**不支持 scanf 的浮点转换**，
 *    需要链接选项 `-u _scanf_float` 才生效 —— 不加的话它**静默失败**（返回 0 个转换），
 *    表现为"命令没反应/落进用法提示"。踩过一次：A S / G S / G K / P / U 全部失效。
 *    atof() 不受影响（它走 strtod，nano 里是完整的），所以这里手工切词。*/

/* 解析 " <字母> <浮点> [<浮点>]"；返回大写后的字母（没有则 0），a/b 为后续数值 */
static char parse_sub(const char *s, float *a, float *b) {
  const char *p = s;
  char c;

  if (a)
    *a = 0.0f;
  if (b)
    *b = 0.0f;

  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (*p == '\0')
    return 0;

  c = *p++;
  if ((c >= 'a') && (c <= 'z'))
    c = (char)(c - 'a' + 'A');

  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (a && (*p != '\0'))
    *a = (float)atof(p);
  while ((*p != '\0') && (*p != ' ') && (*p != '\t'))
    p++; /* 跳过第一个数 */
  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (b && (*p != '\0'))
    *b = (float)atof(p);

  return c;
}

/* 解析最多 n 个浮点数（用于 P <kp> <ki> [kd]）；返回实际解析到的个数 */
static int parse_floats(const char *s, float *v, int n) {
  const char *p = s;
  int cnt = 0;

  while (cnt < n) {
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if (*p == '\0')
      break;
    v[cnt++] = (float)atof(p);
    while ((*p != '\0') && (*p != ' ') && (*p != '\t'))
      p++;
  }
  return cnt;
}

/* 🔴 2026-10-05 加：数一下"子命令字母后面到底有没有数字"。
 *
 *  为什么需要：parse_sub() **分不清"参数缺省"和"参数 = 0"** ——
 *  它没解析到数字时把 *a / *b 留成 0.0f，而 0 正好是很多参数的合法值。
 *  后果（都是实测踩过的）：
 *      `F P` 无参 → 不是查询，是把 PWM 设成 ARR 上限（1525 Hz）
 *      `Q B` 无参 → 不是查询，是把蓝牙波特率切成 9600（链路立刻失联）
 *      `A W` 无参 → 不是查询，是把防撞保护**关掉**
 *      `G K` 无参 → kp/kd 双双清零（历史上真发生过两次，调好的参数没了）
 *      `G S` / `A S` 无参 → 基础速度/巡航速度被写成 0.05 m/s
 *      `A P` / `A T` 无参 → 阈值被写成 50 mm
 *  ⇒ 有了它，上面这些无参形式才能安全地变成**真查询**。
 *
 *  返回：子命令字母后面出现的"数字字段"个数（0 = 只有字母、没有数字）。*/
static int parse_count(const char *s) {
  const char *p = s;
  int n = 0;

  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (*p == '\0')
    return 0;
  p++;                                    /* 跳过子命令字母 */
  while (1) {
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if (*p == '\0')
      break;
    if (((*p >= '0') && (*p <= '9')) || (*p == '+') || (*p == '-') || (*p == '.'))
      n++;
    while ((*p != '\0') && (*p != ' ') && (*p != '\t'))
      p++;
  }
  return n;
}

static void cmd_help(void) {
  printf("---- 命令 ----\r\n");
  printf("  L <v>   左轮占空比 (%+.1f ~ %+.1f)\r\n", -CMD_DUTY_MAX, CMD_DUTY_MAX);
  printf("  R <v>   右轮占空比\r\n");
  printf("  X       急停（清零）\r\n");
  printf("  N L/R/0 诊断：该轮 IN2 输出 100%% 静态（万用表才好量）\r\n");
  printf("  K       读一次按键（打印原始 ADC + 判键）\r\n");
  printf("  C r g b 设置 WS2812B 颜色，例：C 255 0 0\r\n");
  printf("  S       TFT 测试图样（红绿蓝白黑 + 彩条）\r\n");
  printf("  F P <kHz> 改电机 PWM 频率（1~30，默认 20）；只发 F P = 查当前频率\r\n");
  printf("  B <ms>  蜂鸣器响一下（有源，音调固定 2.7 kHz）\r\n");
  printf("  W 0/1   诊断：把 WS2812B 数据线钉在低/释放（万用表量 LED1 脚4）\r\n");
  printf("  W 2     强制退出 ESP 透传（模块卡在透传、AT 指令被吞时用）\r\n");
  printf("  E       调度器体检：各环周期/抖动/耗时 + WiFi 诊断（调参必看）\r\n");
  printf("  E R     清零调度统计（调参前后对比）\r\n");
  printf("  M 0/1   调参模式：每 20 ms 打目标/实测/输出/偏差/航向（配 tools\\tune.py）\r\n");
  printf("  M D     死区自测（⚠️ 轮子会转，先架空）；M ? = 全部子命令（可运行时改限幅/斜坡/转向环）\r\n");
  printf("  D       测一次距离（mm）+ I2C 总线扫描\r\n");
  printf("  I       查看 IMU（姿态/航向/标定状态）· J C 标定 · J R 航向清零\r\n");
  printf("  Y <度>  定角度原地转弯（正=左转），例：Y 90 / Y -90；只发 Y 查航向\r\n");
  printf("  Y H 0/1 高频航向输出（每 10 ms 一行，看抖动/收敛；调参用）\r\n");
  printf("  ---- 自动避障（依赖 TOF + 速度环）----\r\n");
  printf("  A 1/0   开/关自动避障（前进→遇障停车→后退→转向→继续）\r\n");
  printf("  A S <m/s> / A T <mm>   设巡航速度 / 障碍阈值\r\n");
  printf("  ---- 8 路灰度巡线（依赖速度环）----\r\n");
  printf("  G       读一次 8 路灰度 + 偏差\r\n");
  printf("  G 1/0   开/关巡线；G S <m/s> 基础速度；G K <kp> <kd> 转向参数\r\n");
  printf("  ---- 速度环 S3（闭环，会覆盖 L/R）----\r\n");
  printf("  V <m/s> 两轮按这个速度闭环，例：V 0.5\r\n");
  printf("  U L|R|B <counts/s>  原始目标（调参用），例：U B 3000\r\n");
  printf("  P <kp> <ki> [kd]    设 PID 参数，例：P 0.0002 0.002\r\n");
  printf("  Q       一次打印三环全部参数（对账用）/ Z 退出速度环 / Z C 清堵转标志\r\n");
  printf("  T       遥测开关\r\n");
  printf("  ?       本帮助\r\n");
  printf("--------------\r\n");
}

static void cmd_handle(char *s) {
  float v;
  char c;

  while ((*s == ' ') || (*s == '\t'))
    s++;
  if (*s == '\0')
    return;

  c = *s;
  if ((c >= 'a') && (c <= 'z'))
    c = (char)(c - 'a' + 'A');

  switch (c) {
  case 'N': /* 电机静态诊断：N L/R/0（万用表量 IN2 电平；轮子必须架空！）
             * ⚠️ 2026-10-02 从 'M' 改成 'N'：'M' 让给"调参模式"了。*/
  {
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if ((*p == 'L') || (*p == 'l')) {
      g_duty_l = 1.0f;
      g_duty_r = 0.0f;
      motor_apply();
      printf("OK  诊断: 左轮 IN2 = 100%% 静态\r\n");
    } else if ((*p == 'R') || (*p == 'r')) {
      g_duty_r = 1.0f;
      g_duty_l = 0.0f;
      motor_apply();
      printf("OK  诊断: 右轮 IN2 = 100%% 静态\r\n");
    } else {
      g_duty_l = 0.0f;
      g_duty_r = 0.0f;
      motor_stop();
      printf("OK  诊断结束（已停）\r\n");
    }
    break;
  }

  case 'L':
    speed_enable(0); /* 开环命令 -> 自动退出速度环（否则会被立刻覆盖）*/
    v = clampf((float)atof(s + 1), -CMD_DUTY_MAX, CMD_DUTY_MAX);
    g_duty_l = v;
    motor_apply();
    printf("OK  L=%+.2f  R=%+.2f\r\n", g_duty_l, g_duty_r);
    break;

  case 'R':
    speed_enable(0);
    v = clampf((float)atof(s + 1), -CMD_DUTY_MAX, CMD_DUTY_MAX);
    g_duty_r = v;
    motor_apply();
    printf("OK  L=%+.2f  R=%+.2f\r\n", g_duty_l, g_duty_r);
    break;

  case 'X':
    auto_enable(0);  /* 急停也要关自动避障 */
    track_follow(0); /* 以及巡线 */
    turn_stop();     /* 以及定角度转弯 */
    speed_enable(0); /* 以及退出速度环 */
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    printf("OK  急停 L=0.00 R=0.00\r\n");
    break;

  case 'K': /* 读一次按键 */
  {
    uint16_t raw = hmi_key_raw();
    uint8_t k = hmi_key_from_adc(raw);
    printf("OK  按键 raw=%u (%.3f V) -> KEY=%u %s\r\n", (unsigned)raw, (double)raw * 3.3 / 4096.0,
           (unsigned)k, k ? "<- 按下" : "(无)");
    break;
  }

  case 'C': /* C <r> <g> <b>  设置 WS2812B */
  {
    int r = 0, g = 0, b = 0;
    if (sscanf(s + 1, "%d %d %d", &r, &g, &b) == 3) {
      if (r < 0)
        r = 0;
      if (r > 255)
        r = 255;
      if (g < 0)
        g = 0;
      if (g > 255)
        g = 255;
      if (b < 0)
        b = 0;
      if (b > 255)
        b = 255;
      hmi_led_set((uint8_t)r, (uint8_t)g, (uint8_t)b);
      printf("OK  LED R=%d G=%d B=%d\r\n", r, g, b);
    } else {
      printf("ERR 用法: C <r> <g> <b>   例: C 255 0 0\r\n");
    }
    break;
  }

  case 'S': /* TFT 简单测试 */
    printf("OK  TFT 测试中（红/绿/蓝/白/黑 + 彩条）…\r\n");
    hmi_tft_test();
    printf("OK  TFT 测试完成\r\n");
    break;

  case 'F': /* F 1/0 自动往返 · F T <mm> 终点距离 · F P <kHz> PWM 频率
             *
             * 🔴 字母已经用满（A~Z 全占），所以把"极少用的 PWM 频率"并进 'F'
             *    当子命令 F P，把 'F' 这个好记的字母让给"终点自动掉头"。
             *    PWM 频率原来就是 F 命令，这里保留成 F P，老习惯不受影响。*/
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == 'P') {
      /* ---------- PWM 频率（原 F 命令）----------
       * 🔴 2026-10-05 修：`if (sub == 0)` 嵌在 `if (sub == 'P')` 里 ⇒ **恒假**，
       *    于是"只发 F P"（想查询）落进 else，把 val=0 当频率 ⇒ PWM 被设成 1525 Hz。
       *    现在用 parse_count() 判断"到底有没有数字"：没有 = 查询。*/
      if (parse_count(s + 1) == 0) {
        printf("OK  当前 PWM = %lu Hz (ARR=%u)\r\n",
               (unsigned long)(100000000UL / (unsigned long)(s_pwm_arr + 1U)), (unsigned)s_pwm_arr);
      } else {
        float f = val;
        uint32_t arr;
        if (f < 1.0f)
          f = 1.0f;
        if (f > 30.0f)
          f = 30.0f;
        arr = (uint32_t)(100000000.0f / (f * 1000.0f));
        if (arr > 0U)
          arr -= 1U;
        if (arr < 100U)
          arr = 100U;
        if (arr > 0xFFFEU)
          arr = 0xFFFEU;
        s_pwm_arr = (uint16_t)arr;
        __HAL_TIM_SET_AUTORELOAD(&htim2, s_pwm_arr);
        motor_apply();
        printf("OK  PWM = %lu Hz (ARR=%u)\r\n",
               (unsigned long)(100000000UL / (unsigned long)(s_pwm_arr + 1U)), (unsigned)s_pwm_arr);
      }
    } else {
      finish_cmd(sub, val); /* 1/0/T/? 由 finish.c 处理 */
    }
    break;
  }

  case 'B': /* B <ms>  蜂鸣器响一下
             * 🔴 2026-10-05：改成**非阻塞** —— 原来 `bsp_delay_ms(ms)` 最长把主循环卡 10 秒，
             *    那期间调度器停摆、黑匣子出现大空洞（调参时最怕这个）。
             *    现在只设一个到期时间，由 `task_enc()`（1 ms）负责关掉。*/
  {
    int ms = atoi(s + 1);
    if (ms <= 0)
      ms = 100;
    if (ms > 10000)
      ms = 10000;
    HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, GPIO_PIN_SET); /* 有源蜂鸣器：高 = 响 */
    s_buzz_until = HAL_GetTick() + (uint32_t)ms;
    printf("OK  蜂鸣器 %d ms（非阻塞，主循环照常跑）\r\n", ms);
    break;
  }

  case 'V': /* V <m/s>  闭环：两轮按这个速度走 */
  {
    float mps = (float)atof(s + 1);
    if (mps > 3.0f)
      mps = 3.0f;
    if (mps < -3.0f)
      mps = -3.0f;
    speed_set_mps(mps);
    speed_enable(1);
    printf("OK  速度环 ON：目标 %.3f m/s（%+.0f counts/s = %+.0f rpm）\r\n", (double)mps,
           (double)(mps * SPD_COUNTS_PER_MPS), (double)(mps * SPD_COUNTS_PER_MPS / SPD_COUNTS_PER_RPM));
    break;
  }

  case 'U': /* U L|R|B <counts/s>  原始目标（调参用）*/
  {
    char w = 'B';
    float cps = 0.0f;
    if (parse_sub(s + 1, &cps, 0) != 0) { /* 解析 "L|R|B <counts/s>" */
      const char *p = s + 1;
      while ((*p == ' ') || (*p == '\t'))
        p++;
      w = *p;
      if ((w >= 'a') && (w <= 'z'))
        w = (char)(w - 'a' + 'A');
      if ((w == 'L') || (w == 'R')) { /* 保持 */
      } else {
        w = 'B';
      }
      if (w == 'L')
        speed_set_target(SPD_WHEEL_L, cps);
      else if (w == 'R')
        speed_set_target(SPD_WHEEL_R, cps);
      else
        speed_set_both(cps);
      speed_enable(1);
      printf("OK  %c 目标 %+.0f counts/s（%+.0f rpm / %+.3f m/s）\r\n", w, (double)cps,
             (double)(cps / SPD_COUNTS_PER_RPM), (double)(cps / SPD_COUNTS_PER_MPS));
    } else {
      printf("ERR 用法: U L|R|B <counts/s>   例: U B 3000\r\n");
    }
    break;
  }

  case 'P': /* P <kp> <ki> [kd]  设 PID 参数 */
  {
    float kp = 0.0f, ki = 0.0f, kd = 0.0f;
    float g[3];
    int n = parse_floats(s + 1, g, 3);
    if (n >= 2) {
      kp = g[0];
      ki = g[1];
      kd = (n >= 3) ? g[2] : 0.0f;
      speed_set_gains(kp, ki, kd);
      printf("OK  PID  kp=%.6f  ki=%.6f  kd=%.6f\r\n", (double)kp, (double)ki, (double)kd);
    } else {
      printf("ERR 用法: P <kp> <ki> [kd]   例: P 0.0002 0.002\r\n");
    }
    break;
  }

  case 'Q': /* Q  查看速度环状态 · Q B [0/1] 蓝牙波特率 */
  {
    char qsub = 0;
    float qval = 0.0f;

    qsub = parse_sub(s + 1, &qval, 0);

    /* 🔴 2026-10-04 加：蓝牙 JDY-31 波特率切换。
     *    为什么需要：JDY-31 **出厂默认 9600**（手册第 7 页 AT 指令表），
     *    而本固件 USART1 用 115200（`board.h` 的 `BT_BAUD`）。
     *    手上的模块哪个是哪个说不准 ⇒ 做成**运行时可切**，两个模块都能用、不用重烧。
     *
     *    用法：
     *      Q B      查询当前蓝牙波特率
     *      Q B 0    切成 9600  （模块出厂默认，没改过的那个用这个）
     *      Q B 1    切成 115200（改过的模块 / 新默认）
     *    ⚠️ 切了之后**蓝牙要重连**才生效（PC 那边也要按新波特率开串口）。
     *    ⚠️ 切之前在 WiFi 上发这条命令，否则你切完就联系不上车了。*/
    if (qsub == 'B') {
      uint32_t cur = bsp_bt_baud();
      /* 🔴 2026-10-05 修：`Q B` 原来是"无参 = 切成 9600"（把 qval==0 当成参数），
       *    想查询反而把蓝牙链路切走 ⇒ 现在无参 = 纯查询，要切必须带 0 / 1。*/
      if (parse_count(s + 1) == 0) {
        printf("OK  蓝牙波特率 = %lu  （Q B 0 = 9600 / Q B 1 = 115200）\r\n", (unsigned long)cur);
        printf("    ⚠️ JDY-31 出厂默认 9600；本固件默认 %lu\r\n", (unsigned long)BT_BAUD);
        printf("    ⚠️ 切换后蓝牙要重连才生效\r\n");
        break;
      }
      if ((qval == 0.0f) || (qval == 1.0f)) {
        uint32_t want = (qval == 0.0f) ? 9600U : 115200U;
        bsp_bt_set_baud(want);
        printf("OK  蓝牙波特率 → %lu（⚠️ 需要重连蓝牙；PC 串口也要改成这个）\r\n",
               (unsigned long)bsp_bt_baud());
      } else {
        printf("ERR Q B 只认 0(9600) / 1(115200)；查询请发不带参数的 Q B\r\n");
      }
      break;
    }

    float kp, ki, kd;
    speed_get_gains(&kp, &ki, &kd);
    printf("OK  速度环 %s | kp=%.6f ki=%.6f kd=%.6f | 堵转标志=%u\r\n", speed_enabled() ? "ON" : "OFF",
           (double)kp, (double)ki, (double)kd, (unsigned)speed_stalled());
    printf("    L 目标%+7.0f 实测%+7.0f 输出%+.3f | R 目标%+7.0f 实测%+7.0f 输出%+.3f\r\n",
           (double)speed_target(0), (double)speed_actual(0), (double)speed_output(0), (double)speed_target(1),
           (double)speed_actual(1), (double)speed_output(1));
    printf("    转弯: %s", turn_busy() ? "进行中" : "空闲");
    if (turn_busy())
      printf("（当前误差 %+.1f°）", (double)turn_last_error());
    printf(" | 蓝牙 %lu bps\r\n", (unsigned long)bsp_bt_baud());
    /* 🔴 2026-10-05 加：**一次把三环参数全打出来** —— 网页"一键对账"靠的就是这一段。
     *    以前这些值散在编译期宏里和各条命令的回显里，网页想确认"我设的生效了吗"只能靠猜。*/
    {
      float kp, kd, base, ff, imax, ramp, dmax, smax, slew, t_cps, t_tol, t_pred;
      uint32_t t_to, lost;
      track_get_gains(&kp, &kd);
      base = track_speed();
      track_get_limits(&smax, &slew, &lost);
      printf("    巡线 kp=%.3f kd=%.3f base=%.2f | 限幅=%.3f 斜率=%.2f 丢线停=%lums\r\n",
             (double)kp, (double)kd, (double)base, (double)smax, (double)slew, (unsigned long)lost);
      speed_get_limits(&ff, &imax, &ramp, &dmax);
      printf("    速度环 FF=%.3f 积分限幅=%.3f 斜坡=%.0f 输出上限=%.2f\r\n",
             (double)ff, (double)imax, (double)ramp, (double)dmax);
      turn_get_cfg(&t_cps, &t_tol, &t_to, &t_pred);
      printf("    转向环 CPS=%.0f 容差=%.1f度 超时=%lums 预测=%.3f\r\n",
             (double)t_cps, (double)t_tol, (unsigned long)t_to, (double)t_pred);
      printf("    防撞 %s 阈值=%umm | 避障 %s 巡航=%.2f 阈值=%umm | PWM=%luHz\r\n",
             wall_guard_on() ? "ON" : "OFF", (unsigned)wall_guard_mm(),
             auto_enabled() ? "ON" : "OFF", (double)auto_speed(), (unsigned)auto_threshold(),
             (unsigned long)(100000000UL / (unsigned long)(s_pwm_arr + 1U)));
      printf("    里程 %ld/%ldmm | 堵转 标志=%u 累计=%lu（清标志 Z C）\r\n",
             (long)odom_left_mm(), (long)odom_right_mm(),
             (unsigned)speed_stalled(), (unsigned long)speed_stall_count());
    }
    break;
  }

  case 'Z': /* Z 退出速度环（回开环）· Z C 清堵转标志 */
    /* 🔴 2026-10-05：堵转标志改成"读不清零"，所以要给它一个显式的清法。
     * ⚠️ 这里必须用 parse_sub() 取**字母**子命令 —— 不能像别的分支那样用 parse_count()：
     *    `Z C` 后面跟的是字母不是数字，parse_count() 会返回 0，
     *    结果落进下面"关速度环"的分支（2026-10-05 上车验收时抓到的真 bug）。*/
    if (parse_sub(s + 1, 0, 0) == 'C') {
      speed_stall_clear();
      printf("OK  堵转标志已清除（累计 %lu 次）\r\n", (unsigned long)speed_stall_count());
      break;
    }
    speed_enable(0);
    printf("OK  速度环 OFF（占空比已归零，可用 L/R 直接给）\r\n");
    break;

  case 'W': /* W 0/1 诊断 WS 数据线 / W 2 退出透传 */
  {
    int v = atoi(s + 1);
    if (v == 1) {
      hmi_led_dbg(1);
      printf("OK  WS 数据线 = 释放（开漏；若已焊 5V 上拉应量到 ~5V，否则悬空 ~0V）\r\n");
    } else if (v == 0) {
      hmi_led_dbg(0);
      printf("OK  WS 数据线 = 拉低（应量到 ~0V）\r\n");
    } else if (v == 2) {
      /* 手动退出透传：ESP 卡在透传模式时，AT 指令会被当数据吞掉，
       * 用这个强制回 AT 模式（"+++" 的时序由驱动内部处理）。*/
      esp_exit_passthrough();
      printf("OK  已请求退出透传（约 1 秒后自动重连）\r\n");
    } else if (v == 3 || v == 4) {
      /* 把 ESP 复位脚钉在固定电平，用万用表量"复位线通不通"（见 esp8266.c 注释）*/
      esp_rst_pin_force((v == 3) ? 0 : 1);
    } else if (v == 5) {
      esp_rst_pin_release();
    } else {
      printf("ERR 用法: W 0 = WS 拉低 / W 1 = WS 释放 / W 2 = 退出 ESP 透传\r\n");
      printf("         W 3 = ESP 复位脚钉低 / W 4 = 钉高 / W 5 = 交回驱动\r\n");
    }
    break;
  }

  case 'A': /* A 0/1 | A S <m/s> | A T <mm>   自动避障 */
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == '0' || sub == '1') {
      if (sub == '1') {
        if (!tof_online()) {
          printf("ERR TOF 未就绪，不能开自动避障（先发 D 看距离）\r\n");
          break;
        }
        auto_enable(1);
        printf("OK  自动避障 ON：巡航 %.2f m/s，障碍阈值 %u mm（前进→后退→转向，左右交替）\r\n",
               (double)auto_speed(), (unsigned)auto_threshold());
      } else {
        auto_enable(0);
        printf("OK  自动避障 OFF（已停车）\r\n");
      }
    } else if (sub == 'S') {
      /* 🔴 2026-10-05：无参 = 查询（原来无参会把巡航速度写成 0.05 m/s）*/
      if (parse_count(s + 1) != 0)
        auto_set_speed(val);
      printf("OK  巡航速度 = %.2f m/s\r\n", (double)auto_speed());
    } else if (sub == 'T') {
      if (parse_count(s + 1) != 0)
        auto_set_threshold((uint16_t)val);
      printf("OK  避障状态机的障碍阈值 = %u mm\r\n", (unsigned)auto_threshold());
    } else if (sub == 'C') {
      /* A C：清除防撞停车标志（被防撞停住之后靠它复位）*/
      wall_clear();
    } else if (sub == 'W') {
      /* A W 0/1：防撞保护开关（默认开）。
       * ⚠️ 关掉它车就会一路跑到贴墙 —— 除非明确要测这个，否则别关。
       * 🔴 2026-10-05：无参 = **查询**（原来无参是把防撞**关掉**，这一条最危险）*/
      if (parse_count(s + 1) != 0)
        wall_guard_set((val >= 0.5f) ? 1U : 0U);
      printf("OK  防撞保护 %s（阈值 %u mm）\r\n", wall_guard_on() ? "ON" : "OFF", (unsigned)wall_guard_mm());
    } else if (sub == 'P') {
      /* A P <mm>：防撞阈值（与避障状态机的阈值是两回事）；🔴 无参 = 查询 */
      if (parse_count(s + 1) != 0)
        wall_guard_set_mm((uint16_t)val);
      printf("OK  防撞阈值 = %u mm\r\n", (unsigned)wall_guard_mm());
    } else {
      printf("---- A 命令 ----\r\n");
      printf("  A 1 / A 0   自动避障状态机 开/关（后退+转180°，独立于巡线）\r\n");
      printf("  A S <m/s>   避障巡航速度\r\n");
      printf("  A T <mm>    避障状态机的障碍阈值\r\n");
      printf("  A W 0/1     **防撞保护** 开/关（默认 ON，巡线时兜底停车）\r\n");
      printf("  A P <mm>    防撞阈值（默认 %u mm）\r\n", (unsigned)WALL_GUARD_MM);
      printf("  A C         清除防撞停车标志\r\n");
      printf("---------------\r\n");
    }
    break;
  }

  case 'G': /* 8 路灰度：G=读数 · G 1|0=巡线开关 · G S=速度 · G K=参数 */
  {
    char sub;
    float a = 0.0f, b = 0.0f;
    sub = parse_sub(s + 1, &a, &b);

    /* ⚠️ 空字符串时 sscanf 返回 EOF，所以这里用"没解析到字母"判断 */
    if (sub == 0) { /* 只发 G：读一次 8 路 */
      uint16_t v[TRK_CHANNELS];
      track_read_all(v);
      printf("OK  灰度 X1..X8:");
      for (int i = 0; i < TRK_CHANNELS; i++)
        printf(" %4u", (unsigned)v[i]);
      printf("\r\n");
      printf("    偏差 = %+.3f %s压线通道数 = %u\r\n", (double)track_error(v),
             track_line_lost() ? "【丢线】" : "", (unsigned)track_channel_count());
    } else if (sub == '0' || sub == '1') {
      track_follow((uint8_t)(sub - '0'));
      printf("OK  巡线 %s（基础速度 %.2f m/s）\r\n", track_following() ? "ON" : "OFF", (double)track_speed());
    } else if (sub == 'S') {
      /* 🔴 2026-10-05：无参 = 查询（原来无参会把基础速度写成 0.05 m/s）*/
      if (parse_count(s + 1) != 0)
        track_set_speed(a);
      printf("OK  巡线基础速度 = %.2f m/s\r\n", (double)track_speed());
    } else if (sub == 'K') {
      float kp, kd;
      /* 🔴 2026-10-05：无参 = 查询（原来无参会把 kp/kd **双双清零** —— 历史上真踩过两次）*/
      if (parse_count(s + 1) != 0)
        track_set_gains(a, b);
      track_get_gains(&kp, &kd);
      printf("OK  巡线 kp=%.3f kd=%.3f\r\n", (double)kp, (double)kd);
    } else if (sub == 'W') {
      /* 🔴 上车自动扫参（治"烧录5分钟、写代码10秒"的反馈环）：
       *    固件自己按顺序跑 5 组 kp，每组 4 秒，靠黑匣子 tag 分组，
       *    事后**一次倾倒**就能对比所有组 —— 一轮扫描只发两条命令（G W + O D），
       *    不用"改一次参数、等一次串口"。*/
      track_sweep_start();
    } else {
      printf("ERR 用法: G=读数 / G 1|0=开关 / G S <m/s> / G K <kp> <kd> / G W=上车自动扫参\r\n");
    }
    break;
  }

  case 'E': /* E [R]  调度器体检 / 清零统计 */
  {
    /* E      → 打印各环周期/抖动/耗时 + WiFi 诊断
     * E R    → 清零统计（调参前后对比用）*/
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if ((*p == 'R') || (*p == 'r')) {
      sched_reset();
      break;
    }

    sched_dump();
    printf("---- WiFi 诊断 ----\r\n");
    printf("  %s  IP=%s  err=%s\r\n", esp_online() ? "在线" : "离线", esp_local_ip(), esp_last_error());
    printf("  接收溢出=%lu  busy=%lu  AT 条数=%lu\r\n", (unsigned long)esp_stat_rx_ovf(),
           (unsigned long)esp_stat_busy(), (unsigned long)esp_stat_cmds());
    printf("  最后原始应答: [%s]\r\n", esp_last_rsp());
    /* 🔴 串口发送缓冲丢字节数。>0 说明打印速度快过串口带宽、日志被丢过 ——
     *    诊断"黑匣子倾倒不全"这类问题的关键指标（踩过：307 条只收到 97 条）。*/
    printf("  日志丢字节=%lu\r\n", (unsigned long)bsp_tx_drop());
    printf("-------------------\r\n");
    break;
  }

  case 'D': /* D 测距 · D R 重新初始化 I2C 传感器（IMU/TOF 掉线时救命）*/
  {
    uint16_t mm;
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;

    /* ----------------------------------------------------------------
     * D R：重新初始化 IMU + TOF
     *
     * 🔴 为什么需要它（2026-10-02 实测）：
     *    IMU 会突然从 OK 变成 IMU=ERR(-1)（I2C 无应答）—— 传感器脱线、
     *    接触不良、或者总线被拉死都会这样。而 IMU 是**定角转弯的唯一反馈**，
     *    它一掉线转弯功能直接瘫痪。
     *    原来唯一的恢复办法是**断电重启**，但车已经装好、还接着电池，
     *    每次都要拆/断电非常麻烦。
     *    有了这条命令：不重启、不拆机，发一次就能重新初始化。
     *
     * ⚠️ 顺序必须是 **TOF 先、IMU 后**：
     *    I2C1 外设（PB8/PB9）是在 tof_init() 里配好的，imu.c 只是拿它的句柄用
     *    （见 imu.c 顶部注释 + tof.h 的 board_i2c1()）。
     *    顺序反过来 IMU 会因为没有 I2C 外设而初始化失败。
     * ⚠️ 重新初始化期间传感器有几毫秒不可用，所以**车必须停着**。*/
    if ((*p == 'R') || (*p == 'r')) {
      printf("OK  重新初始化 I2C 传感器（顺序：TOF 先配 I2C，再 IMU）…\r\n");
      tof_init(); /* 第一：配好 I2C1 外设 */
      imu_init(); /* 第二：IMU 用同一条总线 */
      printf("    TOF %s   IMU %s\r\n", tof_online() ? "OK" : "失败", imu_online() ? "OK" : "失败");
      if (!imu_online()) {
        printf("    ⚠️ IMU 还是不行 —— 它掉线会让**定角转弯失效**。检查：\r\n");
        printf("       1) IMU 模块在排母上是否插紧（共 10 个针脚）\r\n");
        printf("       2) 发 E 看调度表、发 I 看错误码\r\n");
        printf("       3) 都不行就断电重插模块\r\n");
      } else {
        printf("    ⚠️ IMU 刚初始化完，航向是无效的 —— 请发 J C 做零偏标定（车保持静止）\r\n");
      }
      break;
    }

    /* ---------- D：单次测距 ---------- */
    if (!tof_online()) {
      printf("ERR TOF 未就绪（初始化失败或掉线）—— 发 D R 重新初始化试试\r\n");
      tof_dump_bus();
      break;
    }
    mm = tof_read_mm();
    if (mm == TOF_MM_INVALID) {
      printf("OK  TOF 无效 (RangeStatus=%u) —— 太远/太近/反光太弱/正在测下一帧\r\n",
             (unsigned)tof_range_status());
    } else {
      printf("OK  TOF %u mm (RangeStatus=%u)\r\n", (unsigned)mm, (unsigned)tof_range_status());
    }
    break;
  }

  case 'I': /* I  查看 IMU：姿态 / 航向 / 标定 / 清零 */
  {
    float ax, ay, az, gx, gy, gz;
    if (!imu_online()) {
      printf("ERR IMU 未就绪（先看开机日志或发 D 扫 I2C 总线）\r\n");
      break;
    }
    imu_accel(&ax, &ay, &az);
    imu_gyro(&gx, &gy, &gz);
    printf("OK  IMU accel 前%+.2f 右%+.2f 上%+.2f m/s² | gyro 前%+.1f 右%+.1f 上%+.1f °/s\r\n", (double)ax,
           (double)ay, (double)az, (double)gx, (double)gy, (double)gz);
    printf("    航向 %+.1f°  偏航率 %+.1f°/s  %s\r\n", (double)imu_heading(), (double)imu_yaw_rate(),
           imu_calibrated() ? "（已标定）" : "（未标定：发 J C 做零偏标定）");
    break;
  }

  case 'O': /* O 1/0/D/S  控制环黑匣子（100 Hz 记录，事后倾倒）
             *
             * 🔴 给"调参抓数"用：控制环跑 100 Hz，而调参模式只能 50 Hz 打、
             *    常规遥测 1 Hz —— 低采样率看控制环会**混叠**，波形是假的。
             *    黑匣子在 RAM 里按 100 Hz 记满 20 秒，事后整批倒出，
             *    既能看到每一个控制周期，又不占串口、不影响控制。*/
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == '1')
      bb_start();
    else if (sub == '0')
      bb_stop();
    else if (sub == 'D' || sub == 'd')
      bb_dump();
    else if (sub == 'S' || sub == 's')
      bb_status();
    /* 🔴 P1 里程（挂在 `O` 下面而不是新建字母 —— 26 个字母已全占满，
     *    而且黑匣子和里程本来就是配套用的：清零 → 推车 → 倒数据）。*/
    else if (sub == 'M' || sub == 'm') {
      odom_reset();
      printf("OK  里程已清零（L=0 R=0）—— 现在推车，推完发 O S 或 O D\r\n");
    } else if (sub == 'P' || sub == 'p') {
      printf("OK  里程 L=%ld mm  R=%ld mm  平均=%ld mm\r\n", (long)odom_left_mm(), (long)odom_right_mm(),
             (long)odom_avg_mm());
      printf("    原始 counts  L=%ld  R=%ld\r\n", (long)odom_left_counts(), (long)odom_right_counts());
      printf("    标称 1 m = %.0f counts（换算 %.4f mm/count）\r\n", (double)SPD_COUNTS_PER_MPS,
             (double)(1000.0f / SPD_COUNTS_PER_MPS));
    } else {
      printf("---- 黑匣子（控制环 100 Hz 记录）----\r\n");
      printf("  O 1     开始记录（清空，可记 20 秒）\r\n");
      printf("  O 0     停止记录\r\n");
      printf("  O D     倾倒数据（每行 B,t_ms,tgt,act,out,err,actR,outR,...）\r\n");
      printf("  O S     看状态\r\n");
      printf("  O M     里程清零（🔴 P1 测距前必须做）\r\n");
      printf("  O P     看当前里程（mm，不用倒数据）\r\n");
      printf("  用途   抓 10 ms 级的真实波形，避免低采样率混叠\r\n");
      printf("--------------------------------------\r\n");
    }
    break;
  }

  case 'M': /* M 0/1 调参模式 · M D 死区自测 · M ? 说明 */
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == '0' || sub == '1') {
      g_tune = (uint8_t)(sub - '0');
      printf("OK  调参模式 %s（%u ms 一条，用 PC 脚本抓更好读）\r\n", g_tune ? "ON" : "OFF",
             (unsigned)TUNE_PERIOD_MS);
    } else if (sub == 'D') {
      /* 死区自测：轮子会被驱动，必须架空（见 §调参撞墙检查表 ②）*/
      start_deadzone_sweep();
    } else if ((sub == 'F') || (sub == 'I') || (sub == 'R')) {
      /* 🔴 2026-10-05 加：速度环那几个"原本是宏"的参数改成运行时可调（省掉重烧）。
       *      M F <前馈>      默认 0.41（死区 0.42 略下方）
       *      M I <积分限幅>  默认 0.85
       *      M R <目标斜坡>  默认 20000 counts/s² */
      float ff, imax, ramp, dmax;
      speed_get_limits(&ff, &imax, &ramp, &dmax);
      if (parse_count(s + 1) != 0) {
        if (sub == 'F') ff = val;
        if (sub == 'I') imax = val;
        if (sub == 'R') ramp = val;
        speed_set_limits(ff, imax, ramp, dmax);
        speed_get_limits(&ff, &imax, &ramp, &dmax);
      }
      printf("OK  速度环 FF=%.3f 积分限幅=%.3f 斜坡=%.0f 输出上限=%.2f\r\n",
             (double)ff, (double)imax, (double)ramp, (double)dmax);
    } else if ((sub == 'L') || (sub == 'S')) {
      /* 循迹环限幅 / 斜率：M L <m/s> · M S <m/s²> */
      float smax, slew;
      uint32_t lost;
      track_get_limits(&smax, &slew, &lost);
      if (parse_count(s + 1) != 0) {
        if (sub == 'L') smax = val;
        if (sub == 'S') slew = val;
        track_set_limits(smax, slew, lost);
        track_get_limits(&smax, &slew, &lost);
      }
      printf("OK  巡线限幅=%.3f m/s 斜率=%.2f m/s2 丢线停=%lums\r\n",
             (double)smax, (double)slew, (unsigned long)lost);
    } else if ((sub == 'C') || (sub == 'T') || (sub == 'O') || (sub == 'P')) {
      /* 转向环：M C <CPS> · M T <容差度> · M O <超时ms> · M P <预测系数> */
      float cps, tol, pred;
      uint32_t to;
      turn_get_cfg(&cps, &tol, &to, &pred);
      if (parse_count(s + 1) != 0) {
        if (sub == 'C') cps = val;
        if (sub == 'T') tol = val;
        if (sub == 'O') to = (uint32_t)val;
        if (sub == 'P') pred = val;
        turn_set_cfg(cps, tol, to, pred);
        turn_get_cfg(&cps, &tol, &to, &pred);
      }
      printf("OK  转向环 CPS=%.0f 容差=%.1f度 超时=%lums 预测=%.3f\r\n",
             (double)cps, (double)tol, (unsigned long)to, (double)pred);
    } else {
      printf("---- 调参模式说明 ----\r\n");
      printf("  M 1 / M 0   调参模式 开/关（每 %u ms 一条）\r\n", (unsigned)TUNE_PERIOD_MS);
      printf("  M D         死区自测（⚠️ 轮子会转，必须先架空！）\r\n");
      printf("  ---- 运行时改参数（不用重烧）----\r\n");
      printf("  M F <ff>    速度环前馈（默认 0.41）\r\n");
      printf("  M I <int>   速度环积分限幅（默认 0.85）\r\n");
      printf("  M R <ramp>  速度环目标斜坡 counts/s2（默认 20000）\r\n");
      printf("  M L <m/s>   巡线转向限幅（默认 0.18；提速前应改成 0.9xbase）\r\n");
      printf("  M S <m/s2>  巡线转向斜率（默认 2.0）\r\n");
      printf("  M C <cps>   转向环轮速（默认 1200）\r\n");
      printf("  M T <deg>   转向环到位容差（默认 2.0）\r\n");
      printf("  M O <ms>    转向环超时（默认 6000）\r\n");
      printf("  M P <k>     转向环预测系数（默认 0.15）\r\n");
      printf("  建议   配合 tools/tune.py 抓数据，自动算超调/上升时间\r\n");
      printf("----------------------\r\n");
    }
    break;
  }

  case 'J': /* J C = 零偏标定 / J R = 航向清零 */
  {
    char sub = 0;
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;
    sub = *p;
    if ((sub == 'C') || (sub == 'c')) {
      printf("IMU: 标定中…请保持小车静止 1 秒\r\n");
      imu_calibrate();
    } else if ((sub == 'R') || (sub == 'r')) {
      imu_reset_heading();
      printf("OK  航向已清零\r\n");
    } else {
      printf("ERR 用法: J C = 零偏标定（车要静止）/ J R = 航向清零\r\n");
    }
    break;
  }

  case 'Y': /* Y <度>  定角度原地转弯（正 = 左转）*/
  {
    const char *p = s + 1;
    float deg;

    while ((*p == ' ') || (*p == '\t'))
      p++;
    /* Y H 0/1：高频航向输出（每 10 ms 一行，用来观察抖动/收敛）*/
    if ((*p == 'H') || (*p == 'h')) {
      char v = *(p + 1);
      g_yaw_fast = ((v == '1') || (v == ' ')) ? 1U : 0U;
      printf("OK  高频航向输出 %s（调度器每 %u ms 一行）\r\n", g_yaw_fast ? "开" : "关",
             (unsigned)YAW_FAST_MS);
      break;
    }
    if (*p == '\0') { /* 只发 Y：查当前航向 */
      printf("OK  航向 %+.1f°  转弯%s\r\n", (double)imu_heading(), turn_busy() ? "进行中" : "空闲");
      break;
    }
    if (!imu_online()) {
      printf("ERR IMU 未就绪\r\n");
      break;
    }
    if (!imu_calibrated()) {
      printf("ERR 先做零偏标定：J C（车必须静止）\r\n");
      break;
    }

    deg = (float)atof(p);
    if (turn_to(deg))
      printf("OK  开始转弯：当前 %+.1f° → 目标 %+.1f°（误差容差 ±2°）\r\n", (double)imu_heading(),
             (double)(imu_heading() + deg));
    else
      printf("ERR 无法启动（IMU 未就绪/未标定）\r\n");
    break;
  }

  case 'T':
    g_telemetry = (uint8_t)(g_telemetry ? 0U : 1U);
    printf("OK  遥测 %s\r\n", g_telemetry ? "开" : "关");
    break;

  case '?':
  case 'H': /* H = 帮助的别名（历史习惯），真正的帮助就是 ? */
    cmd_help();
    break;

  default:
    printf("ERR 不认识的命令: %s\r\n", s);
    break;
  }
}

/* ================================================================ 主循环任务
 * 🔴 每个任务都必须是**非阻塞**的：sched_run() 按周期调用它们，
 *    任何一个卡住都会把整张表的时序拖垮（调度器会记 miss，用 `E` 能看出来）。
 * ------------------------------------------------------------------------- */
static void task_enc(void) {
  /* 🔴 蜂鸣器到期就关（B 命令改成非阻塞之后，由这里兜底）*/
  if (s_buzz_until && ((int32_t)(HAL_GetTick() - s_buzz_until) >= 0)) {
    HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, GPIO_PIN_RESET);
    s_buzz_until = 0;
  }
  enc_poll();
  odom_tick(); /* 🔴 P1：吃自己那份增量、累计里程。
                * ⚠️ 必须紧跟在 enc_poll() 后面 —— 它取走的是本轮刚攒的增量，
                *    隔得越久，中间被覆盖的风险越大。*/
} /* 编码器增量累加 + 里程积分：最频繁，放最前 */
static void task_esp(void) {
  esp_task();
} /* WiFi 维护/重连（非阻塞）*/
/* 🔴 2026-10-05 新增：ToF 单独一个任务（50 ms / 预算 3000 µs）。
 *    一次 poll ≈ 2.6 ms，放在这里记它自己的账，不再污染 10 ms 的 steer 环。*/
static void task_tof(void) {
  tof_poll();
} /* VL53L1X 读数：走 I2C，50 ms 一次（传感器周期 100 ms）*/
static void task_imu(void) {
  imu_read();
} /* BMI270 读取 + 航向积分（100 Hz）*/
static void task_speed(void) {
  speed_tick();
} /* 速度环 PID ×2 */
static void task_auto(void) {
  auto_tick();
} /* 自动避障状态机 */

/* ================================================================ 防撞保护
 * 🔴 2026-10-02 加。**因为巡线测试时车撞墙了** —— 我第一次跑巡线完全没有
 *    管前方有什么，这是我的疏漏。以后任何"让车自己跑"的测试，
 *    默认必须有这一层兜底。
 *
 *  设计原则（故意做得又简单又硬）：
 *    · 位置：放在 `task_steer()` 里、**巡线和转弯之前** ——
 *      横向控制只有一个出口，防撞插在这里就能盖住所有自动行为。
 *    · 判据：TOF 有效读数 < 阈值就动作。读数无效（TOF=--）时**不动作**
 *      （否则测距一抖动就误停车，反而没法调试）。
 *    · 动作：**立刻停车 + 关巡线 + 关转弯**。不自动恢复 ——
 *      撞墙的代价远大于多按一次按钮，宁可停下来等人清标志。
 *
 *  ⚠️ 阈值可运行时改（命令 `A T <mm>`）；想让它晚点介入就调小，
 *     但**不建议关掉** —— 撞一次墙的成本比这高得多。
 */
static uint8_t s_wall_on = 1U; /* 1 = 防撞生效（默认开）*/
static uint16_t s_wall_mm = WALL_GUARD_MM;
static uint8_t s_wall_stop = 0U; /* 1 = 因为快撞上而停车了 */

uint8_t wall_guard_on(void) {
  return s_wall_on;
}
uint16_t wall_guard_mm(void) {
  return s_wall_mm;
}
uint8_t wall_stopped(void) {
  return s_wall_stop;
}
void wall_guard_set(uint8_t on) {
  s_wall_on = on ? 1U : 0U;
  if (!s_wall_on)
    s_wall_stop = 0U;
}
void wall_guard_set_mm(uint16_t mm) {
  s_wall_mm = (mm < 50U) ? 50U : mm;
}
void wall_clear(void) {
  s_wall_stop = 0U;
  printf("OK  防撞标志已清除，可以继续跑\r\n");
}

/* 每个横向控制周期（10 ms）调一次；返回 1 = 已被防撞接管 */
static uint8_t wall_guard_tick(void) {
  uint16_t mm;

  if (!s_wall_on)
    return 0U;

  /* 🔴 自动往返开着时，**终点检测优先**，防撞让位。
   *
   *  为什么（实测踩到的冲突）：
   *    两者阈值都是 250 mm，而防撞在 task_steer 里排得更前，
   *    于是"到头"那一瞬防撞先动手 —— 停车 + 关巡线，
   *    而它的设计是"不自动恢复"，结果 **终点掉头永远没机会执行**，
   *    车就停在墙边变成死锁（实测：TOF 243mm → 防撞停车，没掉头）。
   *
   *  为什么让位是安全的：
   *    终点模块会立刻调 turn_to(180°) 掉头，转弯自带"后退脱困"，
   *    离墙越转越远，比"钉死不动"更合理。
   *  ⚠️ 只在自动往返**开着**时让位；关着时防撞照旧兜底。*/
  if (fin_enabled())
    return 0U;

  if (s_wall_stop) { /* 已停：保持停住，等人清标志 */
    motor_drive(0.0f, 0.0f);
    return 1U;
  }

  if (!tof_online())
    return 0U; /* 没测距就不做保护 */
  mm = tof_read_mm();
  if (mm == TOF_MM_INVALID)
    return 0U; /* 读数无效 -> 不动作，避免误停 */

  if (mm < s_wall_mm) {
    s_wall_stop = 1U;
    track_follow(0); /* 先关巡线，别再往前拱 */
    turn_stop();
    speed_set_both(0.0f);
    speed_enable(0);
    motor_drive(0.0f, 0.0f);
    printf("\r\n[防撞] 停车：前方 %u mm < %u mm（巡线已关）\r\n", (unsigned)mm, (unsigned)s_wall_mm);
    printf("       移开障碍后发 A C 清除标志再继续\r\n");
    return 1U;
  }
  return 0U;
}

/* ---------- 横向控制（转向）：**唯一出口** ----------
 * 巡线和定角转弯都会写"左右轮目标速度"，绝不能让它们同时写 ——
 * 所以合并成一个任务，由 turn_busy() 决定这一拍归谁管。
 * （以前是两个独立任务各写各的，谁后跑谁覆盖，出了问题极难查。）
 *
 * 🔴 防撞放在最前面：它是**最高优先级**，一旦触发就接管，
 *    巡线/转弯这拍都不再动速度。*/
static void task_steer(void) {
  if (wall_guard_tick())
    return; /* 防撞优先（最高优先级）*/

  /* 终点检测 + 自动掉头。它**自己在管速度**，所以一旦它说"我在接管"，
   * 这一拍就不用再跑巡线/转弯了（否则两个模块抢着写左右轮目标）。
   * 顺序放在防撞之后、巡线之前：防撞 > 终点掉头 > 巡线。*/
  if (fin_tick())
    return;

  if (turn_busy())
    turn_tick(); /* 定角转弯优先（它是一次性动作）*/
  else
    track_tick(); /* 否则走巡线闭环 */
}

/* ---------- 高频航向输出（`Y H 1`）----------
 * 每 10 ms 一行短报文，用来观察转弯的抖动 / 惯性续转 / 收敛过程。*/
static void task_yaw_fast(void) {
  if (!g_yaw_fast)
    return;
  printf("H %+6.1f %+6.1f %u\r\n", /* H 航向 偏航率 转弯中? */
         (double)imu_heading(), (double)imu_yaw_rate(), (unsigned)turn_busy());
}

/* ---------- 按键轮询（50 ms）：键值一变就打一行 ---------- */
static void task_key(void) {
  static uint8_t last_key = 0;
  uint16_t raw = hmi_key_raw();
  uint8_t k = hmi_key_from_adc(raw);
  if (k != last_key) {
    printf("[KEY] %u -> %u  (raw=%u, %.3f V)\r\n", (unsigned)last_key, (unsigned)k, (unsigned)raw,
           (double)raw * 3.3 / 4096.0);
    last_key = k;
  }
}

/* ---------- 常规遥测（1 Hz）----------
 * ⚠️ 这一条最长（100+ 字节，115200 下约 9 ms），所以：
 *    · 放任务表**最后**（慢的不许挡住控制环）
 *    · 预算给足（12 ms），超了 `E` 会报出来 */
static void task_telem(void) {
  int32_t dl, dr;
  uint8_t st;

  if (!g_telemetry)
    return;

  dl = enc_take(ENC_C_TELEM, 0);
  dr = enc_take(ENC_C_TELEM, 1);
  st = speed_stalled();
  /* 🔴 2026-10-05 改语义：`L=` / `R=` 从"手动命令值"改成**实际施加的占空比**。
   *    原来闭环（V/U/G/A/F/Y）跑起来时 `g_duty_l/r` 是**陈旧的手动值**，
   *    调参时盯着它判断，看的是错的（实际输出由速度环每 10 ms 直接写 PWM）。
   *    现在：速度环开 ⇒ 打 speed_output()；没开 ⇒ 打手动占空比。*/
  printf("[%6lu ms] VBAT=%.2f V L=%+.2f R=%+.2f | encL=%+6ld encR=%+6ld | KEY=%u | W=%s",
         (unsigned long)bsp_millis(), battery_volts(),
         speed_enabled() ? (double)speed_output(0) : (double)g_duty_l,
         speed_enabled() ? (double)speed_output(1) : (double)g_duty_r,
         (long)dl, (long)dr, (unsigned)hmi_key_poll(), esp_online() ? "ON" : "OFF");
  if (speed_enabled()) {
    printf(" | SPD tgt=%+.0f/%+.0f act=%+.0f/%+.0f d=%+.2f/%+.2f", (double)speed_target(0),
           (double)speed_target(1), (double)speed_actual(0), (double)speed_actual(1), (double)speed_output(0),
           (double)speed_output(1));
  }
  if (st)
    printf(" | 堵转!(累计%lu)", (unsigned long)speed_stall_count());
  if (!imu_online())
    printf(" | IMU=ERR(%d)", (int)imu_last_error());
  else
    printf(" | YAW=%+.0f°", (double)imu_heading());
  if (auto_enabled())
    printf(" | AUTO=%s", auto_state_name());
  if (track_following())
    printf(" | TRK=%+.3f/0x%02X%s", (double)track_last_error(), (unsigned)track_bitmap(),
           track_line_lost() ? "(丢线)" : "");
  if (tof_online()) {
    uint16_t mm = tof_read_mm();
    if (mm == TOF_MM_INVALID)
      printf(" | TOF=--");
    else
      printf(" | TOF=%umm", (unsigned)mm);
  }
  /* 🔴 P1 里程：**必须放最后**。
   *    `tools/pc_web.py` 的 TELEM_RE 是"顺序敏感"的正则（见那里的说明），
   *    加在中间会让后面所有字段匹配不上（TOF 曾经就这么丢过）。
   *    加在末尾 + 正则末尾加一个可选组 ⇒ 老解析器照常工作，新解析器能读到 DIST。*/
  printf(" | DIST=%ld/%ldmm", (long)odom_left_mm(), (long)odom_right_mm());
  printf("\r\n");
}

/* ---------- 调参模式（`M 1` / `M 0`）----------
 * 🔴 为什么需要它：
 *    常规遥测 1 Hz 一条、150 字节。用 1 Hz 的数据调 PID **是不可能的** ——
 *    看不到超调、看不到抖动、看不到上升时间，等于闭着眼调。
 *    1 Hz 的那条是"人看状态"用的，这条是"调参看响应"用的。
 *
 * 报文格式（一行 ~40 字节，20 ms 一条 = 约 16% 带宽，**不会堵串口**）：
 *     调 <ms> T<目标> L<实测><输出> R<实测><输出> E<偏差> Y<航向> C<转弯>
 * 只看 6 个数，够算：超调 / 稳态误差 / 上升时间 / 两轮差。
 *
 * ⚠️ 别往这行里加字段。115200 下 40 字节 ≈ 3.5 ms，50 Hz 已经用了 17% 带宽；
 *    之前 `Y H` 用 10 ms 全速打印，直接把串口堵死、命令都排不进去（踩过）。*/
#define TUNE_PERIOD_MS 20U

static void task_tune(void) {
  if (!g_tune)
    return;
  printf("T %lu %+.0f %+.0f %+.3f %+.0f %+.3f %+.0f %+.1f %u\r\n", (unsigned long)bsp_millis(),
         (double)speed_target(SPD_WHEEL_L), (double)speed_actual(SPD_WHEEL_L),
         (double)speed_output(SPD_WHEEL_L), (double)speed_actual(SPD_WHEEL_R),
         (double)speed_output(SPD_WHEEL_R), (double)track_last_error(), (double)imu_heading(),
         (unsigned)turn_busy());
}

/* ================================================================ 死区自测
 * 🔴 为什么要量它（见 待办-调参撞墙检查表.md ②）：
 *    电机低于某个占空比**根本不转**（实测 0.35~0.40）。不知道这个数就会出现
 *    "小增益怎么给都不动、一大就猛冲" —— 看着像 PID 没调好，其实是死区。
 *    速度环的 SPD_FF_DUTY=0.38 就是照它取的，所以这个数一变（换电池/改机械）
 *    前馈也得跟着改。
 *
 * 做法：**开环**给两轮同一个占空比，从 0.00 每 150 ms 加 0.02，一边加一边看
 *      编码器有没有动。第一次"持续性转动"的占空比就是死区。
 *      · 用开环（不走速度环）：速度环会把死区绕过去，量不出来
 *      · 全程非阻塞（状态机 + 定时），跑的时候主循环照常转
 */
#define DZ_STEP 0.02f /* 每档加多少占空比 */
/* 🔴 每档停留时间：150 ms 太短 —— 电机从"给上电"到"真转起来"可能要 200~300 ms，
 *    停不够就会把"还没起转"误判成"死区比实际更高"。
 *    2026-10-02 第一轮实测（150 ms）得 0.40~0.42，改成 400 ms 复测取准。*/
#define DZ_STEP_MS 400U   /* 每档停留多久（要 > 电机起转时间）*/
#define DZ_MAX 0.60f      /* 扫到多少收工（超过 0.6 还不动就是坏了）*/
#define DZ_MOVE_CPS 60.0f /* 认为"动了"的转速门限 counts/s */

static uint8_t s_dz_on = 0U;
static float s_dz_duty = 0.0f;
static uint32_t s_dz_t = 0U;
static float s_dz_lo = -1.0f; /* 结果：左轮起转占空比（-1 = 未测出）*/
static float s_dz_hi = -1.0f; /* 结果：右轮起转占空比 */

static void start_deadzone_sweep(void) {
  s_dz_on = 1U;
  s_dz_duty = 0.0f;
  s_dz_lo = -1.0f;
  s_dz_hi = -1.0f;
  s_dz_t = bsp_millis();
  speed_enable(0); /* 必须开环，否则速度环会把死区绕过去 */
  g_duty_l = 0.0f;
  g_duty_r = 0.0f;
  motor_stop();

  /* 🔴 先把这个通道攒的**历史增量**取走丢掉。
   *    不丢的话第一档采样会把"开机以来累积的 counts"当成这一档的增量
   *    （踩过：手拨过轮子后启动自测，第一档 0.00 就误判成"已起转"）。*/
  (void)enc_take(ENC_C_DIAG, 0);
  (void)enc_take(ENC_C_DIAG, 1);

  printf("DEADZONE: 开始自测（开环 0.00→%.2f，每档 %u ms）—— 轮子必须架空！\r\n", (double)DZ_MAX,
         (unsigned)DZ_STEP_MS);
}

/* 死区自测推进（挂在调度器上，50 ms 一次；没在跑就立刻返回）*/
static void task_deadzone(void) {
  int32_t dl, dr;
  float vl, vr;

  if (!s_dz_on)
    return;
  if ((uint32_t)(bsp_millis() - s_dz_t) < DZ_STEP_MS)
    return;
  s_dz_t = bsp_millis();

  /* 这一档两轮各转了多少 → 换算成 counts/s */
  dl = enc_take(ENC_C_DIAG, 0);
  dr = enc_take(ENC_C_DIAG, 1);
  vl = (float)dl * (1000.0f / (float)DZ_STEP_MS);
  vr = (float)dr * (1000.0f / (float)DZ_STEP_MS);

  printf("DZ %.2f L%+.0f R%+.0f\r\n", (double)s_dz_duty, (double)vl, (double)vr);

  if ((s_dz_lo < 0.0f) && (fabsf(vl) > DZ_MOVE_CPS))
    s_dz_lo = s_dz_duty;
  if ((s_dz_hi < 0.0f) && (fabsf(vr) > DZ_MOVE_CPS))
    s_dz_hi = s_dz_duty;

  if ((s_dz_lo >= 0.0f) && (s_dz_hi >= 0.0f)) { /* 两轮都找到起转点 */
    printf("DEADZONE: 结果 左轮 %.2f 右轮 %.2f（速度环前馈现在用的是 0.38）\r\n", (double)s_dz_lo,
           (double)s_dz_hi);
    s_dz_on = 0U;
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    return;
  }

  s_dz_duty += DZ_STEP;
  if (s_dz_duty > DZ_MAX) { /* 扫到底了 */
    printf("DEADZONE: 扫到 %.2f 仍没起转 —— 左轮 %s / 右轮 %s（查供电与接线）\r\n", (double)DZ_MAX,
           (s_dz_lo >= 0.0f) ? "OK" : "★没动", (s_dz_hi >= 0.0f) ? "OK" : "★没动");
    s_dz_on = 0U;
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    return;
  }

  g_duty_l = s_dz_duty; /* 开环直接写两轮 */
  g_duty_r = s_dz_duty;
  motor_apply();
}

/* ---------- 黑匣子：挂在**速度环同一个 10 ms 周期**上
 *  🔴 为什么必须另开一个任务（而不是塞进 task_speed）：
 *     它要记的正是"速度环这一拍做了什么"，跟速度环同频但独立计时，
 *     调度器会给它自己的 t_next —— 不会被速度环的耗时影响，
 *     记下来的时间戳才是真实的控制节奏（10 ms 间隔）。
 *  ⚠️ 它只写 RAM，不打印，所以不会占串口、不会拖慢控制环。*/
static void task_bb(void) {
  bb_record();
}

/* 上车自动扫参的"切组计时器"：每 100 ms 看一眼该不该换下一组。
 * 放调度器里而不是 track_tick 里：换组要打日志（慢），别拖累 10 ms 的控制环。*/
static void task_sweep(void) {
  track_sweep_tick();
}

/* ================================================================ 调度任务表
 * 顺序 = 执行顺序：快而关键的在前，慢的在后。
 * 预算（budget_us）依据：各环实测执行时间 × 2 倍余量（实测值见 `E` 命令）。
 *
 * ⚠️ 后面 6 个字段（t_next/n/max_us/sum_us/over/miss）由调度器维护，
 *    这里必须显式写 0 —— 不写的话 C 会用 0 填充但 gcc 会给 9 条
 *    "missing initializer" 告警，看着很吵。
 */
sched_task_t g_tasks[] = {
    /* 名字        函数            周期ms  预算us   t_next n max sum over miss */
    {"enc", task_enc, 1, 200, 0, 0, 0, 0, 0, 0}, /* 1 kHz，最频繁 */
    /* 🔴 esp 的预算 6000 µs 是**故意给大**的，不是写错：
     *    模块卡住时的恢复动作（硬复位 = 拉低 200 ms + 静默 2 s；一轮 AT 试探）
     *    是**整段连续延时**——用户实测"AT 和复位之间必须给足延迟，否则模块不理人"。
     *    所以这个任务最长会阻塞 ~2~6 秒。
     *    ✅ 可以接受，因为：① 只在**联网异常**时才发生，正常联网走不到；
     *                      ② 比原来的"无上限 10.6 秒"已经收窄；
     *                      ③ 期间电机是停的（没人在跑车还去折腾模块）。
     *    ❌ 不可以接受的是：这个数再往上长。`E` 命令里看到 esp 超预算就要警惕。*/
    {"esp", task_esp, 2, 6000, 0, 0, 0, 0, 0, 0},           /* WiFi 维护（异常时可阻塞数秒）*/
    /* 🔴 2026-10-05 实测：Bosch `bmi2_get_sensor_data()` 一次突发读 I2C **就是 ~2.0 ms**
     *    （400 kHz + 多次寄存器访问），100 Hz 下 = 20% CPU。
     *    原来的 1200 µs 预算是拍脑袋写的 ⇒ `E` 里 imu 永远"超预算 100%"，
     *    那是**预算写错**，不是环变慢了。改成 2500 µs：既符合实测，又还能抓住"以后变慢"的回归。*/
    {"imu", task_imu, 10, 2500, 0, 0, 0, 0, 0, 0},          /* 100 Hz，I2C 读+积分（一次突发 ≈2 ms）*/
    {"speed", task_speed, 10, 800, 0, 0, 0, 0, 0, 0},       /* 100 Hz，速度环 ×2 */
    {"bb", task_bb, 10, 200, 0, 0, 0, 0, 0, 0},             /* 100 Hz 黑匣子（只写 RAM，默认关）*/
    {"sweep", task_sweep, 100, 200, 0, 0, 0, 0, 0, 0},      /* 上车自动扫参：切组计时（默认闲）*/
    /* 🔴 2026-10-05：`task_steer` 里 `wall_guard_tick()` 原来每 10 ms 真读一次 ToF
     *    （实测 626 µs/次、10% 超预算）。ToF 加了 50 ms 门控后应回落到 µs 级。
     *    剩下的开销只在"巡线真的在跑"时出现（8 路灰度 ADC ≈ 500 µs，属正常）。*/
    {"steer", task_steer, 10, 1200, 0, 0, 0, 0, 0, 0},      /* 100 Hz，巡线/转弯二选一 */
    /* 🔴 2026-10-05 加：ToF 独立任务。实测一次 poll **avg 2621 µs / max 4937 µs**
     *    （ULD 的 DataReady + 测量读 + 清中断，好几条 I2C 事务），50 ms 一次 ⇒ 约 5% CPU。
     *    预算按**最坏值**给 5000：既符合实测，又还能抓住"以后更慢"的回归。*/
    {"tof", task_tof, 50, 5000, 0, 0, 0, 0, 0, 0},          /* VL53L1X 读数（50 ms / 20 Hz，一次 ≈2.6 ms）*/
    {"auto", task_auto, 20, 400, 0, 0, 0, 0, 0, 0},         /* 避障状态机 */
    {"yawfast", task_yaw_fast, 10, 400, 0, 0, 0, 0, 0, 0},  /* 高频航向（默认关）*/
    {"tune", task_tune, 20, 800, 0, 0, 0, 0, 0, 0},         /* 调参模式（默认关）*/
    {"deadzone", task_deadzone, 50, 400, 0, 0, 0, 0, 0, 0}, /* 死区自测（默认关）*/
    {"key", task_key, 50, 300, 0, 0, 0, 0, 0, 0},           /* 按键轮询 */
    {"telem", task_telem, 1000, 20000, 0, 0, 0, 0, 0, 0},   /* 1 Hz 遥测（最长）*/
};
const int g_task_n = (int)(sizeof(g_tasks) / sizeof(g_tasks[0]));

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
