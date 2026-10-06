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
#include "blackbox.h"   /* 上车自动扫参：用黑匣子的 tag 分组 */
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
/* 🔴 2026-10-02 上车自动扫参实测收敛值（不是拍脑袋）：
 *    扫了 3 轮（每轮 5 组、每组 4 秒、100 Hz 记录、按 tag 分组对比）：
 *      kp 粗扫 0.10~0.22  →  0.13 最优（RMS 0.0786，比原 0.22 好 3 倍）
 *      细扫 + kd          →  kd=0.03 把峰值从 0.800 压到 0.110（差 7 倍）
 *      速度扫描           →  0.25 m/s 是"坏速度"（丢线 4/35），
 *                            0.18 与 0.20 完全一致（RMS 0.0320、峰值 0.032、振荡 0）
 *    对比原参数（kp=0.22 kd=0.08 速度 0.25）：
 *      偏差 RMS 0.25 → 0.032（好 8 倍）、丢线 9 次 → 0 次
 *    ⚠️ 扫参时车越跑越靠赛道末端，数据质量会下降 —— 每轮都要让车回到起点。*/
static float    s_kp = 0.13f;
static float    s_kd = 0.03f;
static float    s_base = 0.20f;      /* 基础速度 m/s（上车扫参最优区间 0.18~0.20）*/
static float    s_err_f = 0.0f;      /* 低通滤波后的偏差 */
static float    s_steer_prev = 0.0f; /* 上一次的转向量（用于限速）*/
static uint8_t  s_on = 0;
static uint32_t s_t_last = 0;
static float    s_prev_err = 0.0f;
static float    s_last_err = 0.0f;
static int8_t   s_last_dir = 1;
static uint8_t  s_lost = 0;
static uint8_t  s_pressed = 0;

/* ---------------------------------------------------------------- 跑完一圈：数黑色横带
 *  闭环赛道上，一圈会遇到 4 条"黑横带"（8 路全黑）：
 *      起始线（起跑时就在它上面，**不算**）、十字 A、十字 B、回到起始线 = 终点。
 *  ⇒ **只数"从白变黑"的边沿**，数到第 3 条就停车（十字 A → 十字 B → 终点线）。
 *
 *  ⚠️ 为什么不用里程：
 *      · 脱线找回要后退 + 转向，轮子里程 ≠ 赛道位置；
 *      · 避障要绕路，同样会让里程对不上；
 *      · 里程判据还依赖"一圈多长"，换赛道就要重新标 —— 事件计数与位置无关。
 *  ⚠️ 边沿计数 + 迟滞：一条带子只算一次（不然压在上面 100 Hz 会数成几十次）。
 *     真黑带读数 ≈ 4030、"压线"门槛 395 ⇒ 迟滞用 7/4 路，抗单路抖动。*/
#define TRK_CROSS_ON   7U      /* 压 ≥7 路 = 黑横带（P2 判据，留一路容错）*/
#define TRK_CROSS_OFF  4U      /* 掉到 ≤4 路才算"离开带子"（迟滞）*/
#define TRK_CROSS_DEBOUNCE 5U  /* 连续几拍 ≥ON 才认（5 拍 = 50 ms 去抖，用户定）*/
#define TRK_CROSS_STOP 3       /* 数到第 3 条黑横带 ⇒ 到终点，停车 */
static int8_t   s_cross;       /* 已数过几条黑横带 */
static uint8_t  s_black_prev;  /* 上一拍是否已在黑带上（边沿检测用）*/
static uint8_t  s_black_cnt;   /* 连续 ≥ON 的拍数（去抖用）*/
static uint8_t  s_seen_white;  /* 是否见过"白"（离开过黑带）—— 起跑压在起始线上时的保护 */
static uint32_t s_lost_ms = 0;

/* 🔴 2026-10-04：从编译期宏改成"默认值 + 运行时变量"（`M L`/`M S` 可改、`Q` 可读）。*/
#define TRK_STEER_MAX_DEF   0.18f    /* 转向量限幅（m/s）—— 之前 0.35 太猛，一侧直接归零打转 */
#define TRK_STEER_SLEW_DEF  2.0f     /* 转向量变化率上限（m/s²）—— 治画龙 */
#define TRK_LOST_STOP_DEF   1500U    /* 丢线超过这么久还找不回来 → 停车
                                      * 🔴 2026-10-06：700 → 1500。
                                      *    实测（木地板、椭圆 R≈16.5、0.2 m/s）：
                                      *    转弯上丢线时 700 ms 不够找回来，车在 4.4 m 的弯上
                                      *    被判"丢线超时"停车（日志 2.8/3.4 m 两次丢线后失手）。
                                      *    直道上 700 ms 够用，所以这个时限是"为直道调的"。
                                      *    代价：真脱轨时多跑 ~0.3 m 才停。*/

/* 🔴 2026-10-04 起，这三个是**运行时变量**（`M L` / `M S` 可改、`Q` 可读）*/
static float    s_steer_max = TRK_STEER_MAX_DEF;
static float    s_slew      = TRK_STEER_SLEW_DEF;
static uint32_t s_lost_stop = TRK_LOST_STOP_DEF;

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
    /* 🔴 跑圈结束时重新起跑 ⇒ 计数清零（见 s_cross）。
     *    ⚠️ 故意**不用里程**判"跑完一圈"：脱线找回要后退/转向、避障要绕路，
     *       轮子转过的距离 ≠ 赛道上的位置 ⇒ 里程判据会被这两件事毁掉，
     *       而且它依赖"一圈多长"，换赛道就废。数"黑色横带"次数则与位置无关。*/
    s_cross = 0;
    s_black_prev = 0;
    s_black_cnt  = 0;
    s_seen_white = 0;      /* 起跑时可能正压在起始线上 ⇒ 先见过白才开始计数 */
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

/* 🔴 2026-10-04 加：转向限幅 / 斜率 / 丢线停车阈值 —— 运行时可变（原来都是宏）*/
void track_set_limits(float steer_max, float slew, uint32_t lost_stop_ms)
{
  if (steer_max < 0.02f) steer_max = 0.02f;
  if (steer_max > 1.00f) steer_max = 1.00f;
  if (slew      < 0.10f) slew      = 0.10f;
  if (slew      > 50.0f) slew      = 50.0f;
  if (lost_stop_ms < 100U)  lost_stop_ms = 100U;
  if (lost_stop_ms > 5000U) lost_stop_ms = 5000U;
  s_steer_max = steer_max; s_slew = slew; s_lost_stop = lost_stop_ms;
}
void track_get_limits(float *steer_max, float *slew, uint32_t *lost_stop_ms)
{
  if (steer_max)    *steer_max    = s_steer_max;
  if (slew)         *slew         = s_slew;
  if (lost_stop_ms) *lost_stop_ms = s_lost_stop;
}
float   track_last_error(void)   { return s_last_err; }
/* 上一次算出的转向量（m/s）。给黑匣子/调参用 —— 自动调参要看
 * "偏差怎么变、转向量怎么跟"，只记偏差是不够的。*/
float   track_last_steer(void)   { return s_steer_prev; }
uint8_t track_line_lost(void)    { return s_lost; }
uint8_t track_channel_count(void){ return s_pressed; }

uint16_t track_raw(uint8_t ch)   { return (ch < TRK_CHANNELS) ? s_v[ch] : 0; }

/* ================================================================ 上车自动扫参
 * 🔴 2026-10-02 加。为什么需要它（用户点破的效率问题）：
 *
 *  原来的调参流程是"改一个参数 → 发命令 → 跑 → 倒数据 → 再改 → 再跑"，
 *  每一轮都要等串口/等 ESP 重连，**反馈环太长**（用户原话：
 *  "现在烧录 5 分钟、写代码 10 秒钟，你没发现吗"）。
 *
 *  ⇒ 把扫描搬到**车上一次跑完**：固件自己按顺序跑几组参数，
 *    每组跑 SWEEP_SEC 秒，靠黑匣子的 `tag` 字段分组，
 *    事后**一次倾倒**就能对比所有组 —— 一轮扫描只发两条命令。
 *
 *  用法：`G W` 开始扫（车会连续跑 5×4=20 秒），扫完自动停并倾倒。
 *  ⚠️ 扫描期间车会一直跑，**务必确保赛道够长、两端有空间**。
 */
#define SWEEP_N      5U
#define SWEEP_SEC    4U

/* 第 2 轮：在 kp=0.13 附近细分，并开始给 kd（治振荡）。
 *  tag 编码 = 组号×1000 + kp×100，所以 kp 必须 ≤9.99 且保留两位。*/
/* 第 3 轮：确认最优 (0.13/0.03) 并试提速 / 加大 kd */
/* 第 4 轮：验证 0.25 m/s 是否可复现，并继续往上探
 * （第 3 轮里 0.25 那组 RMS 0.026、丢线 0、振荡 0 —— 好得需要复测确认）*/
static const float s_sweep_kp[SWEEP_N] = { 0.13f, 0.13f, 0.13f, 0.13f, 0.13f };
static const float s_sweep_kd[SWEEP_N] = { 0.03f, 0.03f, 0.03f, 0.03f, 0.03f };
static const float s_sweep_sp[SWEEP_N] = { 0.25f, 0.25f, 0.30f, 0.18f, 0.20f };

static uint8_t  s_sweep_on;
static uint8_t  s_sweep_i;
static uint32_t s_sweep_t0;

void track_sweep_start(void);
void track_sweep_tick(void);
uint8_t  track_sweep_busy(void);

void track_sweep_start(void)
{
  s_sweep_on = 1U;
  s_sweep_i  = 0U;
  s_sweep_t0 = bsp_millis();

  bb_start();                                   /* 黑匣子清空重记 */
  s_kp = s_sweep_kp[0];
  s_kd = s_sweep_kd[0];
  s_base = s_sweep_sp[0];
  bb_set_tag((int16_t)(0 * 1000 + (int)(s_sweep_kp[0] * 100.0f)));
  printf("\r\nSWEEP: 开始扫 %u 组，每组 %u 秒（共 %u 秒）\r\n",
         (unsigned)SWEEP_N, (unsigned)SWEEP_SEC, (unsigned)(SWEEP_N * SWEEP_SEC));
  track_follow(1);                              /* 开跑 */
  printf("SWEEP: 第 1 组 kp=%.2f kd=%.2f v=%.2f\r\n", (double)s_kp, (double)s_kd, (double)s_base);
}

void track_sweep_tick(void)
{
  if (!s_sweep_on) return;
  if ((bsp_millis() - s_sweep_t0) < (SWEEP_SEC * 1000U)) return;

  s_sweep_t0 = bsp_millis();
  s_sweep_i++;

  if (s_sweep_i >= SWEEP_N) {                   /* 扫完 */
    s_sweep_on = 0U;
    track_follow(0);
    speed_set_both(0.0f);
    speed_enable(0);
    bb_stop();
    printf("SWEEP: 扫描结束（%u 组）—— 发 O D 倒数据\r\n", (unsigned)SWEEP_N);
    return;
  }

  s_kp = s_sweep_kp[s_sweep_i];
  s_kd = s_sweep_kd[s_sweep_i];
  s_base = s_sweep_sp[s_sweep_i];
  bb_set_tag((int16_t)((int)s_sweep_i * 1000 + (int)(s_kp * 100.0f)));
  printf("SWEEP: 第 %u 组 kp=%.2f kd=%.2f v=%.2f\r\n",
         (unsigned)(s_sweep_i + 1U), (double)s_kp, (double)s_kd, (double)s_base);
}

uint8_t track_sweep_busy(void) { return s_sweep_on; }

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
      if (s_lost_ms > s_lost_stop) {
        speed_set_both(0.0f);
        speed_enable(0);
        s_on = 0;
        printf("TRK: 丢线超过 %u ms，已停车\r\n", (unsigned)s_lost_stop);
        return;
      }
      err = (float)s_last_dir * 0.8f;
      /* ⚠️ 这里 err 是"人为构造的搜索方向"，不是测量值。
       *    下面算 steer 时会乘 kp，再被 TRK_STEER_MAX(0.18) 限幅，
       *    所以实际等价于"丢线就往上次偏离的方向打满舵去找"。
       *    （原注释里写的 0.55 是滤波系数，这里并不参与，别被误导。）*/
      s_err_f = err;
    } else {
      s_lost_ms = 0;
      if (fabsf(err) > 0.02f) s_last_dir = (err > 0.0f) ? 1 : -1;
      /* 一阶低通（EMA）把数字量的台阶抹平成连续量 */
      s_err_f = 0.55f * s_err_f + 0.45f * err;
      err = s_err_f;

      /* 🔴 跑完一圈的判据：数"黑色横带"的**上升沿**（从白变黑才开始数）。
       *    起跑时车就在起始线上 ⇒ 那一条永远不会产生上升沿 ⇒ 自动被忽略。
       *    数到第 3 条（十字 A → 十字 B → 回到起始线）就停车。
       *    ⚠️ **20 ms 去抖**：必须连续 2 拍（2×10 ms）都 ≥TRK_CROSS_ON 才认。
       *       真带子有 9~18 拍，不怕这点延迟；单拍毛刺（地板缝/光照/抖动）被挡掉。*/
      {
        uint8_t n = track_channel_count();
        if (n >= TRK_CROSS_ON) {
          if (s_black_cnt < 255U) s_black_cnt++;
          /* ⚠️ 去抖与边沿必须分开写（我第一版把它们挤在一起，结果**永远数不到**）：
           *    第一版写法是"先 s_black_prev=1，再判 !s_black_prev" ⇒ 第 1 拍就把上升沿
           *    吃掉了，第 2 拍 cnt 够了但 prev 已是 1 ⇒ 条件永不成立。
           *    现在：`s_black_prev` 只在**去抖确认之后**才置 1，边沿判的是"上一条带子"。*/
          if (s_seen_white && !s_black_prev) {
            if (s_black_cnt >= TRK_CROSS_DEBOUNCE) {      /* 连续 2 拍 ≥7 ⇒ 确认是新的一条 */
              s_black_prev = 1U;                          /* 这条带子已计过，等它离开再复位 */
              s_cross++;
              printf("TRK: 第 %d 条黑横带（%u 路，偏差 %+.3f）\r\n",
                     (int)s_cross, (unsigned)n, (double)track_error(s_v));
              if (s_cross >= TRK_CROSS_STOP) {
                track_follow(0);                          /* 关巡线 + 停轮（里面清计数）*/
                printf("TRK: 回到起始线 → 已跑完一圈，停车\r\n");
                return;
              }
            }
          }
        } else if (n <= TRK_CROSS_OFF) {
          s_black_cnt  = 0U;                /* 离开带子，准备数下一条 */
          s_black_prev = 0U;
          s_seen_white = 1U;                /* ★ 见过白了，从现在起才开始计数 */
        }
        /* 中间 5~6 路：迟滞区，什么都不做 */
      }
    }

    /* 🔴 微分项：**丢线时必须置 0**。
     *    丢线时 err 是被人为设成 ±0.44（"沿上次方向找"），那不是测量值；
     *    对它求微分会得到巨大尖峰（d ≈ 44/s），再乘 kd 就是一个离谱的猛打方向，
     *    把车甩得更远 —— 第一次丢线尤其明显（err 从正常值一步跳到 ±0.44）。
     *    没有误差信息的时候就不该有微分，这是原则。*/
    if (s_lost) {
      d = 0.0f;
    } else {
      d = (err - s_prev_err) / dt;
    }
    s_prev_err = err;
    s_last_err = err;

    steer = s_kp * err + s_kd * d;
    if (steer >  s_steer_max) steer =  s_steer_max;
    if (steer < -s_steer_max) steer = -s_steer_max;

    /* 🔴 转向限速：每秒钟最多让转向量变化 TRK_STEER_SLEW（≈2 m/s²）。
     *    这一条是治"画龙"的关键 —— 数字量传感器给出的偏差是台阶，
     *    不限速的话车会一看到偏差就打满方向，然后冲过线再打回来。*/
    {
      float dmax = s_slew * dt;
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
