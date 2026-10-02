/**
 * @file    speed.c
 * @brief   速度环：前馈 + PI（+ 可选 D），10 ms 一个周期
 *
 *  结构：out = 前馈(ff) + Kp·err + 积分 + Kd·(dPV/dt)
 *
 *  ① **前馈**是关键：电机有死区（低于某个占空比根本不转），只靠积分去爬要等很久。
 *     所以按目标方向直接给一个"略低于死区门槛"的前馈，PID 只负责修正误差。
 *     📌 死区实测值与前馈取值的推导见下面 SPD_FF_DUTY 的注释。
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
/* 🔴 前馈占空比 = 电机的"死区门槛"，靠它直接跳过死区，省掉积分慢慢爬的时间。
 *    这个值**必须跟着实测走**（换电池、改机械、磨合之后都会变）。
 *
 *    2026-10-02 实测（`M D` 死区自测，两轮独立验证一致）：
 *      每档 150 ms -> 左 0.42 / 右 0.42
 *      每档 400 ms -> 左 0.42 / 右 0.42
 *      且 0.36~0.40 之间只有 +2 counts/s 噪声、到 0.42 直接跳到 +438
 *      ⇒ 死区是**陡门槛 0.42**，不是缓变。
 *    （交接单里记的 0.35~0.40 是 9-30 的旧值，已作废；当时电池 11.8 V，今天 12.7 V。）
 *
 *    取值原则：略**低于**死区门槛一点（0.41），
 *      · 取 0.42 正好等于门槛：电机一给就转，容易起步窜一下
 *      · 取 0.41：差一点点，积分补上那一丝就转，起步平顺
 *      · 取 0.38（旧值）：落在死区**里面**，前馈完全不起作用，全靠积分爬 —— 起步明显迟钝
 *    ⚠️ 重新测死区后，这个值要跟着改（`M D` 测完照抄过来）。*/
#define SPD_FF_DUTY       0.41f
#define SPD_DUTY_MAX      1.00f
#define SPD_INT_MAX       0.85f     /* 积分限幅（占空比单位）*/
#define SPD_STALL_MS      400       /* 持续多久判堵转 */
#define SPD_STALL_PV      120.0f    /* "转速上不去"的门限 counts/s */
#define SPD_STALL_DUTY    0.85f     /* "已经给到底"的门限 */
#define SPD_STALL_SP      400.0f    /* 目标大于此值才做堵转判断 */

/* ---------------------------------------------------------------- 目标斜坡
 * 🔴 2026-10-02 加，用来消掉"阶跃超调"（实测 100 Hz 黑匣子波形里 +45%）。
 *
 *  症状（黑匣子实测，目标 +2139）：
 *      上升时间仅 30 ms，但峰值冲到 3099（+45%），要 300 ms 才收回来。
 *  原因：速度环拿到的是**阶跃**（0 → 2139 一步到位）。
 *      前馈 0.41 + P 项 0.26 = 0.67，再加积分立刻顶到 1.0 打满，
 *      等轮子追上时已经冲过头了 —— 这是"输入信号本身太陡"，不是 PID 没调好。
 *
 *  对策：**在速度环内部把目标做成斜坡**（工业伺服的标配做法）。
 *      外部给的还是阶跃，但内部 s_sp_ramp 按 SPD_RAMP_CPS_PER_S 慢慢爬过去。
 *      这样误差始终很小、输出不会打满、超调自然消失。
 *
 *  副作用（要记住）：
 *    · 起步变"温和"了 —— 但比赛时巡线环本来就是渐加速的，所以这才是**真实工况**。
 *    · `Q`/调参报文里报的"目标"仍是**最终目标**（不是斜坡中间值），看着更直观。
 *    · 要改快慢就改 SPD_RAMP_CPS_PER_S：值越大越接近原来的阶跃行为。
 */
#define SPD_RAMP_CPS_PER_S  20000.0f    /* 斜坡速度 counts/s²（0.5 m/s² 量级）*/

typedef struct {
  float   sp;          /* 最终目标 counts/s（外部设的，不回改）*/
  float   sp_ramp;     /* 斜坡后的实际目标（控制器用这个）*/
  float   pv;          /* 实测 counts/s */
  float   integ;       /* 积分项（占空比单位）*/
  float   prev_pv;
  float   out;         /* 本周期输出占空比 */
  int32_t stall_ms;
} spd_wheel_t;

static spd_wheel_t s_w[2];
static float       s_kp = 0.00012f;    /* 1000 counts/s 误差 -> 0.12 占空比 */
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

  /* 由"停"转为"动"：积分预置到前馈值，省掉爬升时间。
   * ⚠️ 斜坡也要从 0 重新爬（下面 run_wheel 会做），这里只处理积分。*/
  if ((fabsf(old) < 1.0f) && (fabsf(cps) >= 1.0f)) {
    s_w[wheel].integ    = (cps > 0.0f) ? SPD_FF_DUTY : -SPD_FF_DUTY;
    s_w[wheel].sp_ramp  = 0.0f;     /* 斜坡重新起步 */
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
  float step;

  (void)idx;
  w->pv = pv;

  if (fabsf(w->sp) < 1.0f) {          /* 目标为 0：不驱动、清状态 */
    w->integ = 0.0f;
    w->sp_ramp = 0.0f;
    w->prev_pv = pv;
    w->out = 0.0f;
    w->stall_ms = 0;
    return;
  }

  /* ---------- 目标斜坡（见 SPD_RAMP_CPS_PER_S 的说明）
   * 把"阶跃"变成"斜坡"，误差就不会一步变得很大 ⇒ 输出不打满 ⇒ 不超调。*/
  step = SPD_RAMP_CPS_PER_S * dt;
  if (w->sp_ramp < w->sp) {
    w->sp_ramp += step;
    if (w->sp_ramp > w->sp) w->sp_ramp = w->sp;
  } else if (w->sp_ramp > w->sp) {
    w->sp_ramp -= step;
    if (w->sp_ramp < w->sp) w->sp_ramp = w->sp;
  }

  /* 控制器用**斜坡后的目标**算误差；ff 的方向也跟着它走，
   * 否则"目标已给但斜坡还在 0"时前馈会朝一个还没到的方向硬推。*/
  err = w->sp_ramp - pv;
  ff  = (w->sp_ramp > 0.0f) ? SPD_FF_DUTY :
        ((w->sp_ramp < 0.0f) ? -SPD_FF_DUTY : 0.0f);

  /* 🔴 抗积分饱和（conditional integration）—— 2026-10-02 补，这是超调的真凶。
   *
   *  症状：起步时输出打满 1.000 约 80 ms（实测波形），期间积分仍按 Ki·err 猛涨
   *        （0.002 × 3565 = 7.13/s，80 ms 就涨 0.57），轮子追上目标时积分已严重过量，
   *        输出掉不下来 ⇒ 冲到 5750（目标 3565）才回落，超调 61%。
   *
   *  判据：只有当"加上本次积分后仍不会撞限幅"、或者"积分方向能把输出拉回线性区"时，
   *        才允许积分累加。否则冻结积分 —— 饱和期间积分本来也起不了作用。
   *
   *  ⚠️ 这是**根因修复**，不是调参：之前把 Kp 从 0.0002 降到 0.00012 反而更糟
   *     （误差降得慢 → 积分涨得更久 → 超调更大）。没有抗饱和，怎么调 Kp 都不对。*/
  {
    float out_now = ff + s_kp * err + w->integ - s_kd * ((pv - w->prev_pv) / dt);
    float out_new = out_now + s_ki * err * dt;
    uint8_t sat_high = (out_now >=  SPD_DUTY_MAX) ? 1U : 0U;
    uint8_t sat_low  = (out_now <= -SPD_DUTY_MAX) ? 1U : 0U;

    if ((!sat_high && !sat_low) ||                              /* 没饱和：正常累加 */
        (sat_high && (out_new < out_now)) ||                    /* 饱和在上限但积分在往回拉：允许 */
        (sat_low  && (out_new > out_now))) {                    /* 饱和在下限但积分在往回拉：允许 */
      w->integ += s_ki * err * dt;
    }
    if (w->integ >  SPD_INT_MAX) w->integ =  SPD_INT_MAX;
    if (w->integ < -SPD_INT_MAX) w->integ = -SPD_INT_MAX;
  }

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
