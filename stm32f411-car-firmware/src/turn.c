/**
 * @file    turn.c
 * @brief   定角度原地转弯
 *
 *  控制律：角度误差 err = 目标航向 − 当前航向
 *          err > 0（要往左转）→ 左轮后退、右轮前进
 *          转速按 |err| 缩放（远处快、近处慢），到位前留 35% 速度避免冲过
 *  到位判据：|err| ≤ 2° ；超时 6 s 强制结束（防止陀螺漂移时卡死）
 */
#include "turn.h"
#include "bsp.h"
#include "imu.h"
#include "speed.h"
#include "blackbox.h"   /* 转向开始时按需自动开录 */
#include <math.h>
#include <stdio.h>

/* 🔴 2026-10-02 实测：2600 counts/s 时原地转速约 **335 °/s**，太快了 ——
 *    电机停转后车身靠惯性还会续转近 100°（不是陀螺漂移，零偏只有 0.15 dps）。
 *    降到 1200 counts/s ≈ 155 °/s，到位误差和惯性都会明显变小。*/
/* 🔴 2026-10-04：从编译期宏改成"默认值 + 运行时变量"
   （`M C` / `M T` / `M O` / `M P` 可改、`Q` 可读）—— 原来网页**根本调不了**转向环。*/
#define TURN_CPS_DEF        1200.0f /* 原地转的轮速（counts/s）≈ 0.17 m/s，约 155°/s */
#define TURN_CPS_MAX        6000.0f
#define TURN_TOL_DEG_DEF    2.0f    /* 到位容差 */
#define TURN_TIMEOUT_MS_DEF 6000U   /* 超时保护 */

static uint8_t  s_busy   = 0;
static float    s_target = 0.0f;
static uint32_t s_t0     = 0;
static float    s_err    = 0.0f;
static float    s_start  = 0.0f;
static float    s_cps        = TURN_CPS_DEF;         /* 🔴 运行时可变 */
static float    s_cruise_scale = 1.0f;              /* 只作用于当前转弯的高速段 */
static float    s_ramp_scale = 1.0f;                /* 只作用于当前转弯的同向加速 */
static float    s_tol_deg    = TURN_TOL_DEG_DEF;     /* 🔴 运行时可变 */
static uint32_t s_timeout_ms = TURN_TIMEOUT_MS_DEF;  /* 🔴 运行时可变 */
static float    s_pred_k     = TURN_PRED_K_DEF;      /* 🔴 运行时可变 */

static uint8_t s_reached;

void turn_init(void)
{
  s_busy = 0;
  s_reached = 0U;
  s_err = 0.0f;
}

uint8_t turn_busy(void) { return s_busy; }
uint8_t turn_reached(void) { return s_reached; }

uint8_t turn_to(float delta_deg)
{
  return turn_to_with_profile(delta_deg, 1.0f, 1.0f);
}

uint8_t turn_to_with_profile(float delta_deg, float cruise_scale, float ramp_scale)
{
  if (!imu_online())        return 0;
  if (!imu_calibrated())    return 0;      /* 必须先 J C 标定，否则积分不可信 */
  if (delta_deg >  360.0f)  delta_deg =  360.0f;
  if (delta_deg < -360.0f)  delta_deg = -360.0f;

  s_start  = imu_heading();
  s_target = s_start + delta_deg;
  s_cruise_scale = fmaxf(1.0f, cruise_scale);
  s_ramp_scale = ramp_scale;
  s_busy   = 1;
  s_reached = 0U;
  s_t0     = bsp_millis();
  speed_enable(1);

  /* 🔴 自动开黑匣子记这一段转弯。
   *    转向环每 10 ms 算一次，而它最关键的是**超调**（过程量）——
   *    只看"停稳后的终点误差"会把整个过冲/回摆过程漏掉（用户点破过）。
   *    黑匣子按 100 Hz 记航向/偏航率/输出，事后 O D 倒出来就能看到完整曲线。
   *    记录上限 20 秒，一次转弯远远用不完。*/
  bb_start_turn();

  return 1;
}

void turn_stop(void)
{
  s_busy = 0;
  s_reached = 0U;
  speed_set_both(0.0f);
  speed_enable(0);
}

void turn_tick(void)
{
  float err, cps, scale, pred;

  if (!s_busy) return;

  err = s_target - imu_heading();
  s_err = err;

  /* 结束时保留到位结果，让避障能区分超时和成功。 */
  s_reached = fabsf(err) <= s_tol_deg;
  if (s_reached || ((uint32_t)(bsp_millis() - s_t0) > s_timeout_ms)) {
    speed_set_both(0.0f);
    speed_enable(0);
    s_busy = 0;
    printf("TURN: %s 起始 %.1f° → 现在 %.1f°（目标 %.1f°，误差 %.1f°）\r\n",
           s_reached ? "完成" : "超时停车", (double)s_start, (double)imu_heading(), (double)s_target, (double)err);
    return;
  }

  /* 🔴 预测 + 阻尼：用偏航率提前"收油"，把到位后的惯性续转压掉。
   *    实测（未加这条）：转到 90.0° 停手后车身还会靠惯性续转约 15°。
   *    做法：拿"预测误差" pred = err − 偏航率×0.15 来定转速 ——
   *    转得快时 pred 变小 → 提前减速；pred 变号说明要冲过头 → 直接反向制动。*/
  pred = err - imu_yaw_rate() * s_pred_k;
  if (pred >  60.0f) pred =  60.0f;
  if (pred < -60.0f) pred = -60.0f;

  scale = fabsf(pred) / 20.0f;
  if (scale > 1.0f)  scale = 1.0f;
  if (scale < 0.30f) scale = 0.30f;
  cps = s_cps * scale;
  /* 预测误差小于 10° 时沿用原收角速度；较大误差才逐渐加入快档增量。 */
  if (s_cruise_scale > 1.0f && scale > 0.5f)
    cps = fminf(TURN_CPS_MAX, cps + s_cps * (s_cruise_scale - 1.0f) * (2.0f * scale - 1.0f));

  /* 提前收角或预测过冲时，恢复原轮速斜坡。 */
  if (s_ramp_scale > 1.0f && scale > 0.5f &&
      ((pred > 0.0f && s_target > s_start) || (pred < 0.0f && s_target < s_start))) {
    float right = pred > 0.0f ? cps : -cps;
    speed_set_targets_with_ramp(-right, right, s_ramp_scale);
  } else if (pred > 0.0f) {               /* 还要往左转：左轮后退、右轮前进 */
    speed_set_target(SPD_WHEEL_L, -cps);
    speed_set_target(SPD_WHEEL_R,  cps);
  } else {                                /* 往右转（含"预测过冲"时的反向制动）*/
    speed_set_target(SPD_WHEEL_L,  cps);
    speed_set_target(SPD_WHEEL_R, -cps);
  }
}

float turn_last_error(void) { return s_err; }

/* 🔴 2026-10-04 加：转向环参数运行时可变（原来只有宏，网页无从上手）*/
void turn_set_cfg(float cps, float tol_deg, uint32_t timeout_ms, float pred_k)
{
  if (cps < 200.0f)    cps = 200.0f;
  if (cps > TURN_CPS_MAX) cps = TURN_CPS_MAX;
  if (tol_deg < 0.3f)  tol_deg = 0.3f;
  if (tol_deg > 20.0f) tol_deg = 20.0f;
  if (timeout_ms < 500U)   timeout_ms = 500U;
  if (timeout_ms > 30000U) timeout_ms = 30000U;
  if (pred_k < 0.0f)   pred_k = 0.0f;
  if (pred_k > 0.6f)   pred_k = 0.6f;
  s_cps = cps; s_tol_deg = tol_deg; s_timeout_ms = timeout_ms; s_pred_k = pred_k;
}
void turn_get_cfg(float *cps, float *tol_deg, uint32_t *timeout_ms, float *pred_k)
{
  if (cps)        *cps        = s_cps;
  if (tol_deg)    *tol_deg    = s_tol_deg;
  if (timeout_ms) *timeout_ms = s_timeout_ms;
  if (pred_k)     *pred_k     = s_pred_k;
}
