/**
 * @file    track.c
 * @brief   8 路灰度循迹驱动 + 巡线闭环
 *
 *  巡线结构（串级）：
 *      灰度偏差 → P/D 转向量 ┐
 *                            ├→ 左右轮目标速度 → 速度环(10ms) → PWM
 *      基础速度 ────────────┘
 *  这样"巡线"只管方向，"速度"由速度环保证，两层互不干扰。
 *
 *  丢线处理：8 路全白（没有黑线）时，**保持上一次的转向方向**继续转，试图把线找回来。
 */
#include "track.h"
#include "bsp.h"
#include "encoder.h"
#include "speed.h"
#include <math.h>
#include <stdio.h>   /* printf：调参/诊断要打数据，必须有（隐性声明是 UB）*/

/* 🔴 2026-10-02 从 5 ms 改成 **10 ms**：
 *    5 ms 与速度环的 10 ms 混在一起时，最小公倍数还是 10 ms ——
 *    两者会挤在同一毫秒里互相推迟，周期开始漂移。
 *    统一到 10 ms 基准后两环永远同时刻触发，**抖动为 0**。
 *    200 Hz → 100 Hz 对巡线毫无损失：1 m/s 时 10 ms 走 1 cm，黑线宽 2 cm。*/
#define TRK_PERIOD_MS     10U       /* 巡线控制周期（与速度环对齐）*/
#define TRK_SETTLE_US     60U       /* 通道切换后的稳定等待（教程要求 ≥50 µs）*/
#define TRK_DARK_MIN      250.0f    /* 单通道至少要比"白"高/低这么多才算压线 */

/* 🔴 极性：2026-10-02 实测**本模块是「黑线 = 高电平」**——
 *    X4/X5 压在黑胶带上读到 4030，其余 6 路压在白瓷砖上读到 ~145。
 *    ⚠️ 厂家教程里写的是"1 = 白、0 = 黑"，与本模块实测**相反**，以实测为准。
 *    另外注意本模块 OUT 是**数字量**（读数只有 ~145 / ~4030 两种），
 *    所以只能做"压线/没压线"二值判断 —— 8 路足够巡线，但没有中间灰度可用。
 *    换模块若发现极性相反，把下面这行改成 0。*/
#define TRK_BLACK_IS_HIGH   1

/* 通道权重：X1..X8 → -1.0 ~ +1.0（正 = 车头方向的右边）*/
static const float s_w[TRK_CHANNELS] = {
  -1.000f, -0.714f, -0.429f, -0.143f, 0.143f, 0.429f, 0.714f, 1.000f
};

static uint16_t s_v[TRK_CHANNELS];
/* 🔴 2026-10-02 调参（解决"画龙"）：本模块是**数字量**输出，偏差只能取
 *    0 / ±0.143 / ±0.429 / ±0.714 / ±1.0 这几个台阶值，是**跳变**的。
 *    用大 kp 直接放大台阶 → 车左右摆（实测 X1~X8 依次闪）。
 *    所以：① kp 降下来 ② 加一级偏差低通 ③ kd 从"尖刺"改成"真阻尼"。*/
static float    s_kp = 0.22f;
static float    s_kd = 0.08f;
static float    s_base = 0.25f;      /* 基础速度 m/s */
static float    s_err_f = 0.0f;      /* 低通滤波后的偏差 */
static float    s_steer_prev = 0.0f; /* 上一次的转向量（用于限速）*/
static uint8_t  s_on = 0;
static uint32_t s_t_last = 0;
static float    s_prev_err = 0.0f;
static float    s_last_err = 0.0f;
static int8_t   s_last_dir = 1;
static uint8_t  s_lost = 0;
static uint8_t  s_pressed = 0;
static uint32_t s_lost_ms = 0;

#define TRK_STEER_MAX   0.18f        /* 转向量限幅（m/s）—— 之前 0.35 太猛，一侧直接归零打转 */
#define TRK_STEER_SLEW  2.0f         /* 转向量变化率上限（m/s²）—— 治画龙 */
#define TRK_LOST_STOP   700U         /* 丢线超过这么久还找不回来 → 停车 */

/* 粗略微秒延时（100 MHz 内核；每轮约 4 个周期，多给一些不亏）*/
static void trk_delay_us(uint32_t us)
{
  uint32_t n = us * 30U;
  while (n--) { __NOP(); }
}

/* 由 main.c 提供（PA4 = ADC1_IN4）*/
extern uint16_t board_adc_read(uint32_t channel);

void track_init(void)
{
  GPIO_InitTypeDef g = {0};

  /* AD0/AD1/AD2 = PA5/PA6/PA7 推挽输出 */
  g.Pin   = TRK_AD0_PIN | TRK_AD1_PIN | TRK_AD2_PIN;
  g.Mode  = GPIO_MODE_OUTPUT_PP;
  g.Pull  = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(TRK_GPIO_PORT, &g);

  /* OUT = PA4 模拟输入（ADC 的 GPIO 配置在 main.c 的 adc_init 里做）*/
  HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD0_PIN | TRK_AD1_PIN | TRK_AD2_PIN, GPIO_PIN_RESET);

  s_on = 0;
  s_t_last = bsp_millis();
}

void track_read_all(uint16_t *v)
{
  for (uint8_t ch = 0; ch < TRK_CHANNELS; ch++) {
    HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD0_PIN, (ch & 0x01U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD1_PIN, (ch & 0x02U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD2_PIN, (ch & 0x04U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    trk_delay_us(TRK_SETTLE_US);
    v[ch] = board_adc_read(ADC_CHANNEL_4);       /* PA4 */
  }
}

float track_error(const uint16_t *v)
{
  float sum = 0.0f, wsum = 0.0f;
  uint8_t pressed = 0;

  for (uint8_t i = 0; i < TRK_CHANNELS; i++) {
#if TRK_BLACK_IS_HIGH
    float dark = (float)v[i];                    /* 黑线 -> 数值高 */
#else
    float dark = 4095.0f - (float)v[i];          /* 黑线 -> 数值低 */
#endif
    sum  += dark;
    wsum += dark * s_w[i];
    if (dark > TRK_DARK_MIN) pressed++;
  }

  s_pressed = pressed;
  /* 8 路都没有压线 = 丢线（注意要按 pressed 判，不能按 sum 判：
   * 全白时每路 ~145，sum ≈ 1160 并不小）*/
  if (pressed == 0) { s_lost = 1; return 0.0f; }
  s_lost = 0;
  return wsum / sum;
}

/* ---------------------------------------------------------------- 巡线闭环 */
void track_follow(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (s_on) {
    speed_enable(1);
    speed_set_both(s_base * SPD_COUNTS_PER_MPS);
    s_prev_err = 0.0f;
    s_err_f = 0.0f;
    s_steer_prev = 0.0f;
    s_lost_ms = 0;
    s_t_last = bsp_millis();
  } else {
    speed_set_both(0.0f);
    speed_enable(0);
  }
}

uint8_t track_following(void)   { return s_on; }
void    track_set_speed(float m) { if (m < 0.05f) m = 0.05f;
                                   if (m > 1.20f) m = 1.20f;
                                   s_base = m; }
float   track_speed(void)        { return s_base; }
void    track_set_gains(float kp, float kd) { if (kp < 0) kp = 0; if (kd < 0) kd = 0;
                                              s_kp = kp; s_kd = kd; }
void    track_get_gains(float *kp, float *kd) { if (kp) *kp = s_kp; if (kd) *kd = s_kd; }
float   track_last_error(void)   { return s_last_err; }
uint8_t track_line_lost(void)    { return s_lost; }
uint8_t track_channel_count(void){ return s_pressed; }

uint16_t track_raw(uint8_t ch)   { return (ch < TRK_CHANNELS) ? s_v[ch] : 0; }

uint8_t track_bitmap(void)
{
  uint8_t bm = 0;
  for (uint8_t i = 0; i < TRK_CHANNELS; i++) {
#if TRK_BLACK_IS_HIGH
    if (s_v[i] > 3000U) bm |= (uint8_t)(1U << i);
#else
    if (s_v[i] < 1000U) bm |= (uint8_t)(1U << i);
#endif
  }
  return bm;
}

void track_tick(void)
{
  uint32_t now = bsp_millis();
  float    err, d, steer, base_cps;
  float    lt, rt;

  if (!s_on) return;
  if ((uint32_t)(now - s_t_last) < TRK_PERIOD_MS) return;

  {
    float dt = (float)(now - s_t_last) * 0.001f;
    s_t_last = now;
    if (dt < 0.002f) dt = 0.002f;

    track_read_all(s_v);
    err = track_error(s_v);

    if (s_lost) {
      /* 丢线：先沿上次方向继续转，但**限时**——找不回来就停车，
       * 绝不能像之前那样原地无限打转（会撞东西 / 磨轮子）。*/
      s_lost_ms += (uint32_t)(dt * 1000.0f);
      if (s_lost_ms > TRK_LOST_STOP) {
        speed_set_both(0.0f);
        speed_enable(0);
        s_on = 0;
        printf("TRK: 丢线超过 %u ms，已停车\r\n", (unsigned)TRK_LOST_STOP);
        return;
      }
      err = (float)s_last_dir * 0.8f;
      s_err_f = err;
    } else {
      s_lost_ms = 0;
      if (fabsf(err) > 0.02f) s_last_dir = (err > 0.0f) ? 1 : -1;
      /* 一阶低通（EMA）把数字量的台阶抹平成连续量 */
      s_err_f = 0.55f * s_err_f + 0.45f * err;
      err = s_err_f;
    }

    d = (err - s_prev_err) / dt;
    s_prev_err = err;
    s_last_err = err;

    steer = s_kp * err + s_kd * d;
    if (steer >  TRK_STEER_MAX) steer =  TRK_STEER_MAX;
    if (steer < -TRK_STEER_MAX) steer = -TRK_STEER_MAX;

    /* 🔴 转向限速：每秒钟最多让转向量变化 TRK_STEER_SLEW（≈2 m/s²）。
     *    这一条是治"画龙"的关键 —— 数字量传感器给出的偏差是台阶，
     *    不限速的话车会一看到偏差就打满方向，然后冲过线再打回来。*/
    {
      float dmax = TRK_STEER_SLEW * dt;
      if (steer > s_steer_prev + dmax) steer = s_steer_prev + dmax;
      if (steer < s_steer_prev - dmax) steer = s_steer_prev - dmax;
      s_steer_prev = steer;
    }

    base_cps = s_base * SPD_COUNTS_PER_MPS;
    lt = base_cps + steer * SPD_COUNTS_PER_MPS;
    rt = base_cps - steer * SPD_COUNTS_PER_MPS;

    if (lt < 0.0f) lt = 0.0f;
    if (rt < 0.0f) rt = 0.0f;

    speed_set_target(SPD_WHEEL_L, lt);
    speed_set_target(SPD_WHEEL_R, rt);
  }
}
