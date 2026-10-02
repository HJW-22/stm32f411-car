/**
 * @file    auto.c
 * @brief   自动避障巡航状态机
 *
 *  前进：速度环给 +v
 *  遇到障碍（TOF < 阈值）：停车 → 后退 350 ms → 原地转 700 ms（左右交替）→ 回前进
 *
 *  ⚠️ 距离无效（TOF_MM_INVALID：太远/反光弱/正在测下一帧）时**不当作障碍**，
 *     否则会在空旷处莫名停车。
 */
#include "auto.h"
#include "bsp.h"
#include "encoder.h"
#include "speed.h"
#include "tof.h"
#include <stdio.h>

#define AUTO_BACKUP_MS      350U      /* 后退时长 */
#define AUTO_TURN_CPS       3200.0f   /* 转向时两轮的 counts/s（差速）*/
/* 🔴 转向改成"按编码器里程"而不是按时间：按时间 700 ms 实测会转过头（约 280°）。
 *    原地 180° 时每个轮子走过的弧长 = π × (轮距/2) ≈ π × 65 mm = 204 mm，
 *    折合 204 / 204.2 × 1456 ≈ 1455 counts。取 1500 稍多一点。*/
#define AUTO_TURN_COUNTS    1500.0f
#define AUTO_TURN_TIMEOUT   2500U     /* 兜底超时（编码器异常时不至于一直转）*/

typedef enum { A_IDLE = 0, A_FWD, A_BACK, A_TURN } a_state_t;

static a_state_t s_st  = A_IDLE;
static uint32_t  s_t0  = 0;
static float     s_v   = 0.30f;      /* m/s */
static uint16_t  s_thr = 250;        /* mm */
static uint8_t   s_on  = 0;
static int8_t    s_dir = 1;          /* +1 左转 / -1 右转，每次交替 */
static float     s_turn_acc = 0.0f;  /* 转向已走过的 counts（两轮平均）*/

void auto_init(void)
{
  s_st = A_IDLE;
  s_on = 0;
  s_t0 = bsp_millis();
}

void auto_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (s_on) {
    speed_enable(1);                          /* 自动模式必须闭环 */
    speed_set_both(s_v * SPD_COUNTS_PER_MPS);
    s_st = A_FWD;
    s_t0 = bsp_millis();
  } else {
    s_st = A_IDLE;
    speed_set_both(0.0f);                     /* 目标清零（速度环会把占空比收掉）*/
    speed_enable(0);                          /* 再退出闭环，保证占空比归零 */
  }
}

uint8_t  auto_enabled(void)      { return s_on; }
void     auto_set_speed(float mps){ if (mps < 0.05f) mps = 0.05f;
                                    if (mps > 1.20f) mps = 1.20f;
                                    s_v = mps;
                                    if (s_on && s_st == A_FWD)
                                      speed_set_both(s_v * SPD_COUNTS_PER_MPS); }
float    auto_speed(void)        { return s_v; }
void     auto_set_threshold(uint16_t mm) { if (mm < 50U) mm = 50U;
                                           if (mm > 3000U) mm = 3000U;
                                           s_thr = mm; }
uint16_t auto_threshold(void)    { return s_thr; }

const char *auto_state_name(void)
{
  switch (s_st) {
    case A_FWD:  return "前进";
    case A_BACK: return "后退";
    case A_TURN: return "转向";
    default:     return "停";
  }
}

void auto_tick(void)
{
  uint32_t now = bsp_millis();
  uint16_t mm;
  int32_t  al, ar;

  if (!s_on) return;

  /* 每次都把自动避障自己的那份编码器增量取走（否则会积压）*/
  al = enc_take(ENC_C_AUTO, 0);
  ar = enc_take(ENC_C_AUTO, 1);

  switch (s_st) {
    case A_FWD:
      mm = tof_read_mm();
      /* 只在"读数有效且确实很近"时才认为有障碍 */
      if ((mm != TOF_MM_INVALID) && (mm < s_thr)) {
        speed_set_both(0.0f);                 /* 停 */
        s_st = A_BACK;
        s_t0 = now;
      }
      break;

    case A_BACK:
      if ((uint32_t)(now - s_t0) >= AUTO_BACKUP_MS) {
        s_dir = (int8_t)(-s_dir);             /* 左右交替 */
        speed_set_target(SPD_WHEEL_L, (s_dir > 0) ? -AUTO_TURN_CPS : AUTO_TURN_CPS);
        speed_set_target(SPD_WHEEL_R, (s_dir > 0) ?  AUTO_TURN_CPS : -AUTO_TURN_CPS);
        s_turn_acc = 0.0f;
        s_st = A_TURN;
        s_t0 = now;
      } else if ((uint32_t)(now - s_t0) < 60U) {
        speed_set_both(-0.6f * s_v * SPD_COUNTS_PER_MPS);   /* 后退（只有开头设一次）*/
      }
      break;

    case A_TURN:
      /* 按里程判定：两轮各走了 AUTO_TURN_COUNTS 就认为转够了 180° */
      s_turn_acc += 0.5f * (float)((al < 0 ? -al : al) + (ar < 0 ? -ar : ar));
      if ((s_turn_acc >= AUTO_TURN_COUNTS) ||
          ((uint32_t)(now - s_t0) >= AUTO_TURN_TIMEOUT)) {
        speed_set_both(s_v * SPD_COUNTS_PER_MPS);
        s_st = A_FWD;
      }
      break;

    default:
      break;
  }
}
