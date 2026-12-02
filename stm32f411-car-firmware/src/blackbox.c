/**
 * @file    blackbox.c
 * @brief   控制环黑匣子 —— 在**每个控制周期**记一条，事后整批倒出来
 *
 * ================================================================ 为什么需要它
 *
 *  2026-10-02 用户点破的关键问题：
 *    · 速度环/转弯环每 **10 ms** 算一次（100 Hz）
 *    · 但之前抓数据用的 `M 1` 调参模式是 **20 ms** 一条（50 Hz）
 *    · 常规遥测更是 **1000 ms** 一条（1 Hz）
 *
 *  ⇒ 用 20 ms 的采样去看 10 ms 的控制环 = **欠采样一半**。
 *    实测"上升时间 20~40 ms"只有 1~2 个样本点 —— 那不叫测量，那叫抽样。
 *    控制环真实的抖动/振荡如果周期只有几十毫秒，会被完全混叠掉，
 *    看到的"波形"是假的。**这就是"调了半天超调、实际还是抖"的原因。**
 *
 *  想在串口上实时打 100 Hz × 40 字节 ≈ 每秒 4000 字节 = **47% 带宽**（危险，
 *  以前用 10 ms 全速打印把自己堵死过），所以正确做法是：
 *
 *    **板上 RAM 记录 → 事后批量倾倒**
 *      · 记的时候不打印 ⇒ 不占串口、不影响控制环
 *      · 倒的时候一次几十 KB，115200 下也就一两秒
 *
 * ================================================================ 用法
 *    O 1     开始记录（清空重来）
 *    O 0     停止记录
 *    O D     把记录倒出来（CSV 风格，每行 5 个数，PC 侧好解析）
 *    O S     看状态（记了多少条、有没有满）
 *
 * ⚠️ 记的是**左轮**。两轮对称、且左轮是判断抖动的主视角；
 *    要同时记两轮就每条多 2 个数，篇幅翻倍 —— 需要时再说。
 */
#include "blackbox.h"
#include "board.h"
#include "auto.h"
#include "bsp.h"
#include "speed.h"      /* speed_target/speed_actual/speed_output + SPD_WHEEL_L */
#include "imu.h"        /* imu_heading / imu_yaw_rate（转弯模式要记）*/
#include "turn.h"       /* turn_busy() */
#include "track.h"      /* track_raw / track_last_error（巡线模式要记）*/
#include "odom.h"       /* 🔴 P1：里程（odom_left_mm / odom_right_mm）*/
#include <stdio.h>

/* 2000 条 × 10 ms = 20 秒。每条 44 字节，含 8 路 ADC 高 8 位和 2 字节对齐填充。 */
#define BB_CAP   2000U
#define BB_EVENT_CAP 640U   /* 20 s 内约 500 帧 ToF，另留空间记录状态变化 */

typedef struct {
  uint32_t t_ms;    /* 采样时刻（bsp_millis）*/
  int16_t  tgt;     /* 目标 counts/s（转弯时 = 0，用不到）*/
  int16_t  act;     /* 实测 counts/s（左轮）*/
  int16_t  out;     /* 输出占空比 ×1000（0.412 -> 412）*/
  int16_t  err;     /* 误差 = 目标 − 实测 */
  int16_t  act_r;   /* 右轮实测 */
  int16_t  out_r;   /* 右轮输出 ×1000 */
  /* 🔴 2026-10-02 扩展：**转弯模式**。
   *    转向环每 10 ms 算一次，而它最关键的指标是**超调**（过程量）——
   *    只看"停稳后的终点误差"会把整个过冲/回摆过程漏掉（用户点破过）。
   *    这里把航向与偏航率一起记进黑匣子，就能按 100 Hz 看完整的转弯曲线。*/
  int16_t  heading; /* 航向角 ×10（+873 = +87.3°）*/
  int16_t  yawrate; /* 偏航率 ×10 */
  int16_t  turn;    /* 1 = 转弯进行中 */
  /* 🔴 2026-10-02 扩展：**巡线模式**。
   *    自动调参要看"偏差怎么变、转向量怎么跟"，所以把滤波后的偏差、
   *    原始偏差、转向量、压线位图都记进来（位图单独放一个字段，事后能看压了哪几路）。*/
  int16_t  trk_err;   /* 滤波后的偏差 ×1000（+125 = +0.125）*/
  int16_t  trk_steer; /* 转向量 ×1000（m/s）*/
  int16_t  trk_bits;  /* 8 路压线位图（bit0 = X1）*/
  /* 🔴 标号：给"上车自动扫参"用（见 bb_set_tag）。
   *    一次记录里会跑好几组参数，靠这个字段分组 —— 否则事后分不清
   *    "这段数据是哪组参数跑的"。tag = 组号×1000 + kp×100。*/
  int16_t  tag;
  /* 🔴 2026-10-04 扩展：**P1 里程**。
   *    为什么放黑匣子里：P1 验收是"手推 1 m，误差 < 3%"。
   *    推的过程中人没法一边推一边读遥测 —— 黑匣子记下来，推完倒一次就拿到
   *    **每一刻的累计里程**（不只是终点值：还能看出中途有没有回退/卡顿）。
   *
   *    单位 **mm**：1 m = 1000，int16 能到 ±32.7 m，单次测量绰绰有余。
   *    ⚠️ 这是"从 O M 清零起"的累计值，不是增量 —— 所以最后一行的值就是总里程。*/
  int16_t  odom_l_cm;   /* 🔴 2026-10-04 改单位：mm → cm。
                         *    原因：int16 按 mm 存到 ±32.8 m 就静默绕回；
                         *    换成 cm 后量程 ±327 m，列数与结构体大小都不变。*/
  int16_t  odom_r_cm;
  uint8_t  track_adc[TRK_CHANNELS];  /* X1…X8 的 ADC 高 8 位 */
} bb_sample_t;

typedef struct {
  uint32_t t_ms;
  int16_t value;
  uint8_t type;
  uint8_t status;
} bb_event_t;

static bb_sample_t s_buf[BB_CAP];
static bb_event_t s_events[BB_EVENT_CAP];
static uint16_t s_event_n;
static uint8_t s_event_full;
/* A whole race can outlast the sample and event buffers. */
static struct {
  uint32_t t_ms, elapsed_ms;
  int8_t stage;
  const char *reason;
} s_race_stop;
static uint8_t s_manual;
static int8_t s_last_auto_stage;
static uint16_t    s_n;
static uint8_t     s_on;
static uint8_t     s_full;
static int16_t     s_tag;      /* 当前标号（哪组参数在跑）*/

void bb_set_tag(int16_t tag) { s_tag = tag; }
int16_t bb_tag(void)         { return s_tag; }
uint8_t bb_recording(void)   { return s_on; }

void bb_start(void)
{
  s_n    = 0U;
  s_full = 0U;
  s_event_n = 0U;
  s_event_full = 0U;
  s_manual = 0U;
  s_last_auto_stage = -2; /* 首个控制样本记录当前避障阶段 */
  s_on   = 1U;
  printf("BB: 开始记录（%u 条 @10 ms ≈ %.1f 秒）\r\n",
         (unsigned)BB_CAP, (double)BB_CAP * 0.01);
}

void bb_start_manual(void)
{
  bb_start();
  s_manual = 1U;
}

void bb_start_turn(void)
{
  if (!s_manual) bb_start();
}

static void record_event(uint8_t type, int16_t value, uint8_t status)
{
  if (!s_on) return;
  if (s_event_n >= BB_EVENT_CAP) {
    s_event_full = 1U;
    return;
  }
  s_events[s_event_n++] = (bb_event_t){bsp_millis(), value, type, status};
}

void bb_record_tof(int16_t distance_mm, uint8_t status)
{
  record_event('F', distance_mm, status);
}

void bb_record_tof_roi(uint8_t region, int16_t distance_mm, uint8_t status)
{
  record_event((uint8_t)('0' + region), distance_mm, status);
}

void bb_record_wall(uint16_t distance_mm)
{
  record_event('W', (int16_t)distance_mm, 0U);
}

void bb_clear_race_stop(void)
{
  s_race_stop.reason = NULL;
}

void bb_record_race_stop(uint32_t now, uint32_t elapsed_ms, int8_t stage, const char *reason)
{
  s_race_stop.t_ms = now;
  s_race_stop.elapsed_ms = elapsed_ms;
  s_race_stop.stage = stage;
  s_race_stop.reason = reason;
}

void bb_record_avoidance(bb_avoid_measure_t kind, int16_t value)
{
  record_event('A', value, (uint8_t)kind);
}

void bb_stop(void)
{
  s_on = 0U;
  printf("BB: 停止，共 %u 条（%.2f 秒）%s\r\n",
         (unsigned)s_n, (double)s_n * 0.01, s_full ? "  ⚠️ 缓冲已满，已停止记录" : "");
}

void bb_record(void)
{
  if (s_on == 0U) return;

  /* 满了就停在最后一条（不覆盖），保留完整的上升沿 —— 覆盖会把最关键的
   * "从静止到起步"那一段冲掉，反而没用 */
  if (s_n >= BB_CAP) {
    s_on   = 0U;
    s_full = 1U;
    return;
  }

  bb_sample_t *b = &s_buf[s_n];
  b->t_ms    = bsp_millis();
  b->tgt     = (int16_t)speed_target(SPD_WHEEL_L);
  b->act     = (int16_t)speed_actual(SPD_WHEEL_L);
  b->out     = (int16_t)(speed_output(SPD_WHEEL_L) * 1000.0f);
  b->err     = (int16_t)(b->tgt - b->act);
  b->act_r   = (int16_t)speed_actual(SPD_WHEEL_R);
  b->out_r   = (int16_t)(speed_output(SPD_WHEEL_R) * 1000.0f);
  /* 转弯模式：航向与偏航率（×10 保留一位小数）*/
  b->heading = (int16_t)(imu_heading()  * 10.0f);
  b->yawrate = (int16_t)(imu_yaw_rate() * 10.0f);
  b->turn    = (int16_t)(turn_busy() ? 1 : 0);
  /* 巡线模式：偏差 / 转向量 / 压线位图（自动调参用）*/
  b->trk_err   = (int16_t)(track_last_error() * 1000.0f);
  b->trk_steer = (int16_t)(track_last_steer() * 1000.0f);
  b->trk_bits  = (int16_t)track_bitmap();
  track_adc_snapshot(b->track_adc);
  b->tag       = s_tag;
  /* P1 里程：累计值（从 O M 清零起），最后一行的值就是总里程 */
  b->odom_l_cm = (int16_t)(odom_left_mm() / 10);   /* mm → cm，见结构体里的说明 */
  b->odom_r_cm = (int16_t)(odom_right_mm() / 10);

  s_n++;

  int8_t stage = auto_stage();
  if (stage != s_last_auto_stage) {
    record_event('S', stage, 0U);
    s_last_auto_stage = stage;
  }
}

void bb_status(void)
{
  printf("BB: %s  已记 %u / %u 条（%.2f 秒）%s\r\n",
         s_on ? "记录中" : "已停止", (unsigned)s_n, (unsigned)BB_CAP,
         (double)s_n * 0.01, s_full ? "  ⚠️ 已满" : "");
}

static void wait_for_tx_room(void)
{
  /* Wi-Fi 串口发送缓冲为 2 KB，逐行限流，避免倾倒丢字符。 */
  while (bsp_tx6_pending() > 512U) {}
}

void bb_dump(void)
{
  uint16_t i;

  if (s_n == 0U && s_event_n == 0U && s_race_stop.reason == NULL) {
    printf("BB: 没有数据（先发 O 1 开始记录）\r\n");
    return;
  }

  printf("BB: 共 %u 条\r\n", (unsigned)s_n);
  printf("BB: 格式 B,t_ms,tgt,act,out,err,actR,outR,hdg10,yaw10,turn,trkErr,trkSteer,trkBits,tag,odomL_cm,odomR_cm,x1,x2,x3,x4,x5,x6,x7,x8（ADC / 16）\r\n");
  for (i = 0U; i < s_n; i++) {
    bb_sample_t *b = &s_buf[i];

    wait_for_tx_room();

    printf("B,%lu,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%u,%u,%u,%u,%u,%u,%u\r\n",
           (unsigned long)b->t_ms, (int)b->tgt, (int)b->act, (int)b->out,
           (int)b->err, (int)b->act_r, (int)b->out_r,
           (int)b->heading, (int)b->yawrate, (int)b->turn,
           (int)b->trk_err, (int)b->trk_steer, (int)b->trk_bits, (int)b->tag,
           (int)b->odom_l_cm, (int)b->odom_r_cm,
           (unsigned)b->track_adc[0], (unsigned)b->track_adc[1],
           (unsigned)b->track_adc[2], (unsigned)b->track_adc[3],
           (unsigned)b->track_adc[4], (unsigned)b->track_adc[5],
           (unsigned)b->track_adc[6], (unsigned)b->track_adc[7]);
  }
  printf("BB: 事件 %u 条%s\r\n", (unsigned)s_event_n + (s_race_stop.reason != NULL),
         s_event_full ? "（缓冲已满，后续事件未记录）" : "");
  for (i = 0U; i < s_event_n; i++) {
    const bb_event_t *e = &s_events[i];
    wait_for_tx_room();
    if (e->type == 'F') {
      printf("BF,%lu,%d,%u\r\n", (unsigned long)e->t_ms, (int)e->value, (unsigned)e->status);
    } else if (e->type >= '1' && e->type <= '3') {
      printf("BR,%lu,%u,%d,%u\r\n", (unsigned long)e->t_ms, (unsigned)(e->type - '0'),
             (int)e->value, (unsigned)e->status);
    } else if (e->type == 'A') {
      printf("BA,%lu,%u,%d\r\n", (unsigned long)e->t_ms, (unsigned)e->status, (int)e->value);
    } else {
      printf("B%c,%lu,%d\r\n", (int)e->type, (unsigned long)e->t_ms, (int)e->value);
    }
  }
  if (s_race_stop.reason != NULL) {
    wait_for_tx_room();
    printf("BSTOP,%lu,%lu,%d,%s\r\n", (unsigned long)s_race_stop.t_ms,
           (unsigned long)s_race_stop.elapsed_ms, (int)s_race_stop.stage, s_race_stop.reason);
  }
  printf("BB: 倾倒完毕（丢弃字节 %lu，应为 0）\r\n", (unsigned long)bsp_tx_drop());
  if (!s_on) s_manual = 0U;
}
