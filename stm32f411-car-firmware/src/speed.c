/**
 * @file    speed.c
 * @brief   速度环：前馈 + PI（+ 可选 D），10 ms 一个周期
 *
 *  结构：out = 前馈(ff) + Kp·err + 积分 + Kd·(dPV/dt)
 *
 *  ① **前馈**是关键：本车实测死区 0.35~0.40（互补驱动下），如果只靠积分去爬，
 *     起步要等好几秒。所以按目标方向直接给 0.38 的前馈，PID 只负责修正误差。
 *  ② 目标从 0 变非 0 时，**积分项直接预置成前馈值**，进一步加快起步。
 *  ③ 积分限幅 ±0.55（占空比单位），防止长时间饱和后"松不开"。
 *  ④ 堵转保护：目标 >400 counts/s、输出已 >0.85，而实测转速 <120 counts/s
 *     持续 400 ms ⇒ 判定堵转/顶死，立刻把该轮目标清零并置标志。
 */
#include "speed.h"
#include "encoder.h"
#include "bsp.h"
#include <math.h>
#include <string.h>

#define SPD_PERIOD_MS     10U       /* 控制周期 */
#define SPD_FF_DUTY       0.38f     /* 前馈占空比（≈实测死区中点）*/
#define SPD_DUTY_MAX      1.00f
#define SPD_INT_MAX       0.55f     /* 积分限幅（占空比单位）*/
#define SPD_STALL_MS      400       /* 持续多久判堵转 */
#define SPD_STALL_PV      120.0f    /* "转速上不去"的门限 counts/s */
#define SPD_STALL_DUTY    0.85f     /* "已经给到底"的门限 */
#define SPD_STALL_SP      400.0f    /* 目标大于此值才做堵转判断 */

typedef struct {
  float   sp;          /* 目标 counts/s */
  float   pv;          /* 实测 counts/s */
  float   integ;       /* 积分项（占空比单位）*/
  float   prev_pv;
  float   out;         /* 本周期输出占空比 */
  int32_t stall_ms;
} spd_wheel_t;

static spd_wheel_t s_w[2];
static float       s_kp = 0.00020f;    /* 1000 counts/s 误差 -> 0.2 占空比 */
static float       s_ki = 0.00200f;    /* 单位：占空比/(counts/s·s) */
static float       s_kd = 0.0f;        /* 速度环一般不用 D（编码器噪声会被放大）*/
static uint8_t     s_on = 0;
static uint8_t     s_stall = 0;
static uint32_t    s_t_last = 0;

/* 由 main.c 提供：把最终占空比写到电机（含取反、限幅）*/
extern void motor_drive(float duty_l, float duty_r);

void speed_init(void)
{
  memset(s_w, 0, sizeof(s_w));
  s_on = 0;
  s_stall = 0;
  s_t_last = bsp_millis();
}

void speed_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (!s_on) {
    for (int i = 0; i < 2; i++) {
      s_w[i].sp = 0.0f;
      s_w[i].integ = 0.0f;
      s_w[i].out = 0.0f;
      s_w[i].stall_ms = 0;
    }
    motor_drive(0.0f, 0.0f);          /* 退出速度环 -> 立刻停，不要留着上一次的占空比 */
  } else {
    s_t_last = bsp_millis();
    enc_take(ENC_C_SPEED, 0);         /* 丢掉切换瞬间的旧累计值 */
    enc_take(ENC_C_SPEED, 1);
  }
}

uint8_t speed_enabled(void) { return s_on; }

void speed_set_target(int wheel, float cps)
{
  float old;

  if (wheel < 0 || wheel > 1) return;
  if (cps >  SPD_COUNTS_MAX) cps =  SPD_COUNTS_MAX;
  if (cps < -SPD_COUNTS_MAX) cps = -SPD_COUNTS_MAX;

  old = s_w[wheel].sp;
  s_w[wheel].sp = cps;

  /* 由"停"转为"动"：积分预置到前馈值，省掉爬升时间 */
  if ((fabsf(old) < 1.0f) && (fabsf(cps) >= 1.0f)) {
    s_w[wheel].integ = (cps > 0.0f) ? SPD_FF_DUTY : -SPD_FF_DUTY;
    s_w[wheel].stall_ms = 0;
  }
}

void speed_set_both(float cps)
{
  speed_set_target(SPD_WHEEL_L, cps);
  speed_set_target(SPD_WHEEL_R, cps);
}

void speed_set_mps(float mps) { speed_set_both(mps * SPD_COUNTS_PER_MPS); }

void speed_set_gains(float kp, float ki, float kd)
{
  if (kp < 0.0f) kp = 0.0f;
  if (ki < 0.0f) ki = 0.0f;
  if (kd < 0.0f) kd = 0.0f;
  s_kp = kp; s_ki = ki; s_kd = kd;
}

void speed_get_gains(float *kp, float *ki, float *kd)
{
  if (kp) *kp = s_kp;
  if (ki) *ki = s_ki;
  if (kd) *kd = s_kd;
}

static void run_wheel(spd_wheel_t *w, int idx, int32_t delta, float dt)
{
  float pv  = (float)delta / dt;
  float err, out, ff, d;

  w->pv = pv;

  if (fabsf(w->sp) < 1.0f) {          /* 目标为 0：不驱动、清状态 */
    w->integ = 0.0f;
    w->prev_pv = pv;
    w->out = 0.0f;
    w->stall_ms = 0;
    return;
  }

  err = w->sp - pv;
  ff  = (w->sp > 0.0f) ? SPD_FF_DUTY : -SPD_FF_DUTY;

  w->integ += s_ki * err * dt;
  if (w->integ >  SPD_INT_MAX) w->integ =  SPD_INT_MAX;
  if (w->integ < -SPD_INT_MAX) w->integ = -SPD_INT_MAX;

  d = (pv - w->prev_pv) / dt;
  w->prev_pv = pv;

  out = ff + s_kp * err + w->integ - s_kd * d;
  if (out >  SPD_DUTY_MAX) out =  SPD_DUTY_MAX;
  if (out < -SPD_DUTY_MAX) out = -SPD_DUTY_MAX;

  /* 堵转 / 顶死保护 */
  if ((fabsf(w->sp) > SPD_STALL_SP) &&
      (fabsf(out) > SPD_STALL_DUTY) &&
      (fabsf(pv)  < SPD_STALL_PV)) {
    w->stall_ms += (int32_t)(dt * 1000.0f);
    if (w->stall_ms > SPD_STALL_MS) {
      w->sp = 0.0f; w->out = 0.0f; w->integ = 0.0f; w->stall_ms = 0;
      s_stall |= (uint8_t)(1U << idx);
      return;
    }
  } else {
    w->stall_ms = 0;
  }

  w->out = out;
}

void speed_tick(void)
{
  uint32_t now = bsp_millis();
  float    dt;
  int32_t  dl, dr;

  if (!s_on) { s_t_last = now; return; }
  if ((uint32_t)(now - s_t_last) < SPD_PERIOD_MS) return;

  dt = (float)(now - s_t_last) * 0.001f;
  s_t_last = now;
  if (dt < 0.003f) dt = 0.003f;        /* 防除零 / 抖动 */

  dl = enc_take(ENC_C_SPEED, 0);
  dr = enc_take(ENC_C_SPEED, 1);

  run_wheel(&s_w[SPD_WHEEL_L], 0, dl, dt);
  run_wheel(&s_w[SPD_WHEEL_R], 1, dr, dt);

  motor_drive(s_w[SPD_WHEEL_L].out, s_w[SPD_WHEEL_R].out);
}

float speed_target(int wheel) { return (wheel >= 0 && wheel <= 1) ? s_w[wheel].sp  : 0.0f; }
float speed_actual(int wheel) { return (wheel >= 0 && wheel <= 1) ? s_w[wheel].pv  : 0.0f; }
float speed_output(int wheel) { return (wheel >= 0 && wheel <= 1) ? s_w[wheel].out : 0.0f; }

uint8_t speed_stalled(void)
{
  uint8_t v = s_stall;
  s_stall = 0;
  return v;
}
