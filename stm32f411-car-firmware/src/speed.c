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
#include "race.h"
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
/* 🔴 2026-10-04：这几个原来是**编译期宏**（改一次就得重烧一次）。
   现在改成"默认值宏 + 运行时变量"：`M F` / `M I` / `M R` 可改、`Q` 可读，
   默认值与原来**逐字相同** ⇒ 不改任何控制行为。 */
#define SPD_FF_DUTY_DEF    0.41f
#define SPD_DUTY_MAX_DEF   1.00f
#define SPD_INT_MAX_DEF    0.85f    /* 积分**幅度**限幅（占空比单位）*/

/* 积分**变化率**限幅（占空比/秒）。
 *
 * 📌 2026-10-02 实测记录（留档，别重复走这条路）：
 *    加 0.60 的限幅后超调**反而从 30.9% 升到 49.6%**（同一天、同一车速、同一段瓷砖）。
 *    原因猜测：限幅同时也拖慢了"超调后积分往回退"的速度，得不偿失。
 *
 * 🔴 更重要的教训：**同一套参数，两次跑能差 15 个百分点**
 *      （+30.9% vs +44.9%，用户和 agent 各跑一次）。
 *      说明这个"超调百分比"被**物理因素主导**（瓷砖缝、轮子打滑、起始位置），
 *      不是纯控制指标。⇒ **不要为了 5~10% 的差别反复调参，那是噪声不是信号。**
 *
 * 所以这里把限幅放到"基本不生效"的大值，保留代码结构以便以后真需要时再收：
 * 至于起步超调本身 —— 属于"空载 + 轻车 + 电机偏大"的物理特性，
 * 落地有负载时会明显减轻；靠调参消不干净。*/
#define SPD_INT_RATE_DEF  99.0f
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
#define SPD_RAMP_DEF        20000.0f    /* 斜坡速度 counts/s² */
#define SPD_MANUAL_RAMP_SCALE 3.0f      /* 串口双轮遥控的响应速度 */

typedef struct {
  float   sp;          /* 最终目标 counts/s（外部设的，不回改）*/
  float   sp_ramp;     /* 斜坡后的实际目标（控制器用这个）*/
  float   pv;          /* 实测 counts/s */
  float   integ;       /* 积分项（占空比单位）*/
  float   prev_pv;
  float   out;         /* 本周期输出占空比 */
  int32_t stall_ms;
  float ramp_scale;
} spd_wheel_t;

static spd_wheel_t s_w[2];
static float       s_kp = 0.00012f;    /* 1000 counts/s 误差 -> 0.12 占空比 */
/* Ki 决定"稳态能攒到多少积分"（由负载需求决定）。
 * ⚠️ 不要用调它来治超调：2026-10-02 实测 0.002 -> 0.001 反而让超调从 31% 升到 45%，
 *    因为真正起作用的是**积分累积的速度**（见 SPD_INT_RATE_MAX）。*/
static float       s_ki = 0.00200f;    /* 单位：占空比/(counts/s·s) */
static float       s_kd = 0.0f;        /* 速度环一般不用 D（编码器噪声会被放大）*/
/* 🔴 2026-10-04 起可运行时调（默认值 = 原来的宏值，见上面的 *_DEF）*/
static float       s_ff_duty   = SPD_FF_DUTY_DEF;
/* 🔴 2026-10-06：**动态制动**（`speed_brake()`）—— 目标写 0 时不是"断电滑行"，
 *   而是用 P 项**反向出力**把动能吃掉（用户实测："目标 0、占空比 0，轮子还在 4800 counts/s 转"）。
 *   默认关，只有 P4 的制动阶段会打开。*/
#define SPD_BRAKE_KP     0.00040f   /* 占空比 per (counts/s)：4800 counts/s ⇒ 反向 1.0 */
#define SPD_BRAKE_MAX    0.60f      /* 反向出力上限 */
#define SPD_BRAKE_DEAD   60.0f      /* 低于这个转速不出力（避免静止时抖）*/
#define SPD_BRAKE_MIN_CPS 1100.0f   /* 反向目标的**最小幅度**（counts/s ≈ 0.154 m/s）
                                     *   —— 保证反向力矩足够跨过电机死区（死区 ~0.1 m/s）。*/
#define SPD_BRAKE_DUTY_MAX 0.50f    /* 🔴 制动**反向占空比上限**（默认打满会到 0.86）。
                                     *   为什么限制：反接制动的电流冲击很大（实测电池 11.3 V
                                     *   瞬间掉到 10.58 V = 电流尖峰的指纹），长期满舵反接会
                                     *   啃齿轮、烧碳刷。0.50 已经足够把 0.65 m/s 快速吃掉
                                     *   （车轮惯性小，不需要满舵反接）。*/
static uint8_t     s_brake_on = 0U;
static uint8_t     s_manual_on = 0U;
static float       s_duty_max  = SPD_DUTY_MAX_DEF;
static float       s_int_max   = SPD_INT_MAX_DEF;
static float       s_int_rate  = SPD_INT_RATE_DEF;
static float       s_ramp_cps  = SPD_RAMP_DEF;
static uint32_t    s_stall_cnt = 0;    /* 堵转累计次数（不再"读一次就清零"）*/
static uint8_t     s_on = 0;
static uint8_t     s_stall = 0;
static uint32_t    s_t_last = 0;

/* 由 main.c 提供：把最终占空比写到电机（含取反、限幅）*/
extern void motor_drive(float duty_l, float duty_r);

void speed_init(void)
{
  memset(s_w, 0, sizeof(s_w));
  s_on = 0;
  s_manual_on = 0U;
  s_stall = 0;
  s_stall_cnt = 0;
  s_t_last = bsp_millis();
}

void speed_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (!s_on) {
    s_manual_on = 0U;
    for (int i = 0; i < 2; i++) {
      s_w[i].sp = 0.0f;
      s_w[i].integ = 0.0f;
      s_w[i].out = 0.0f;
      s_w[i].stall_ms = 0;
      s_w[i].ramp_scale = 1.0f;
      /* 🔴 2026-10-04 第二轮补：**实测值也要清**。
       *    原来只清 sp/integ/out，pv 留着上一次的实测 —— 于是 `Q` 会打出
       *    "速度环 OFF | L 目标 +0 实测 +3600 输出+0.000"这种自相矛盾的行
       *    （PWM 明明是 0，实测却显示 3600 cps）。
       *    这是**纯显示问题**（不影响控制），但会让人误判"车在自己跑"，
       *    所以按"断电就该归零"的直觉清掉。*/
      s_w[i].pv = 0.0f;
      s_w[i].prev_pv = 0.0f;
      s_w[i].sp_ramp = 0.0f;
    }
    motor_drive(0.0f, 0.0f);          /* 退出速度环 -> 立刻停，不要留着上一次的占空比 */
  } else {
    s_t_last = bsp_millis();
    enc_take(ENC_C_SPEED, 0);         /* 丢掉切换瞬间的旧累计值 */
    enc_take(ENC_C_SPEED, 1);
  }
}

uint8_t speed_enabled(void) { return s_on; }

static void set_target(int wheel, float cps, uint8_t preload, float ramp_scale)
{
  float old;

  if (wheel < 0 || wheel > 1) return;
  if (cps >  SPD_COUNTS_MAX) cps =  SPD_COUNTS_MAX;
  if (cps < -SPD_COUNTS_MAX) cps = -SPD_COUNTS_MAX;

  old = s_w[wheel].sp;
  s_w[wheel].sp = cps;
  s_w[wheel].ramp_scale = ramp_scale;

  /* 由"停"转为"动"：积分预置到前馈值，省掉爬升时间。
   * ⚠️ 斜坡也要从 0 重新爬（下面 run_wheel 会做），这里只处理积分。*/
  if ((fabsf(old) < 1.0f) && (fabsf(cps) >= 1.0f)) {
    s_w[wheel].integ    = preload ? ((cps > 0.0f) ? s_ff_duty : -s_ff_duty) : 0.0f;
    s_w[wheel].sp_ramp  = 0.0f;     /* 斜坡重新起步 */
    s_w[wheel].stall_ms = 0;
  }
}

void speed_set_target(int wheel, float cps)
{
  s_manual_on = 0U;
  set_target(wheel, cps, 1U, 1.0f);
}

void speed_set_manual_mps(float left, float right)
{
  if (!s_manual_on) {
    speed_enable(0);
    speed_brake(0);
    speed_enable(1);
    s_manual_on = 1U;
  }
  /* 串口遥控用较快的轮速斜坡，起步积分仍从零开始。 */
  set_target(SPD_WHEEL_L, left * SPD_COUNTS_PER_MPS, 0U, SPD_MANUAL_RAMP_SCALE);
  set_target(SPD_WHEEL_R, right * SPD_COUNTS_PER_MPS, 0U, SPD_MANUAL_RAMP_SCALE);
}

uint8_t speed_manual_active(void) { return s_manual_on; }

void speed_set_both(float cps)
{
  speed_set_target(SPD_WHEEL_L, cps);
  speed_set_target(SPD_WHEEL_R, cps);
}

void speed_set_targets_with_ramp(float left_cps, float right_cps, float scale)
{
  s_manual_on = 0U;
  set_target(SPD_WHEEL_L, left_cps, 1U, scale);
  set_target(SPD_WHEEL_R, right_cps, 1U, scale);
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

  if (fabsf(w->sp) < 1.0f) {          /* 目标为 0 */
    /* 🔴🔴 2026-10-06 用户点破"还是刹不住" —— 因为**这里原本根本不是刹车**。
     *   原行为：目标写 0 ⇒ out=0、积分清零 ⇒ 电机**断电、自由滑行**
     *   （实测遥测：`tgt=+0/+0  act=+4800/+4400  d=+0.00/+0.00`
     *    —— 目标是 0、占空比是 0，可轮子还在 4800 counts/s 转 ⇒ 车是"溜"出去的）。
     *   ⇒ 现在：**刹车模式**开着时，用 P 项**主动反向出力**把动能吃掉：
     *        out = −Kp_brake × 实测转速
     *      实测还在正转 ⇒ 给负占空比（反向力矩）⇒ 真刹车。
     *      只在 |实测| > 死区时出力，避免静止时抖。*/
    if (s_brake_on != 0U) {
      float bo = 0.0f;
      if (fabsf(pv) > SPD_BRAKE_DEAD) {
        bo = -SPD_BRAKE_KP * pv;
        if (bo >  SPD_BRAKE_MAX) bo =  SPD_BRAKE_MAX;
        if (bo < -SPD_BRAKE_MAX) bo = -SPD_BRAKE_MAX;
      }
      w->integ    = 0.0f;
      w->sp_ramp  = 0.0f;
      w->prev_pv  = pv;
      w->out      = bo;
      w->stall_ms = 0;
      return;
    }
    w->integ = 0.0f;
    w->sp_ramp = 0.0f;
    w->prev_pv = pv;
    w->out = 0.0f;
    w->stall_ms = 0;
    return;
  }

  /* ---------- 目标斜坡（见 SPD_RAMP_CPS_PER_S 的说明）
   * 把"阶跃"变成"斜坡"，误差就不会一步变得很大 ⇒ 输出不打满 ⇒ 不超调。*/
  step = s_ramp_cps * dt * w->ramp_scale;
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
  ff  = (w->sp_ramp > 0.0f) ? s_ff_duty :
        ((w->sp_ramp < 0.0f) ? -s_ff_duty : 0.0f);

  /* 🔴 抗积分饱和 + 积分变化率限幅 —— 2026-10-02，超调的真正治法。
   *
   *  症状演进（用 100 Hz 黑匣子逐周期定位）：
   *    ① 最初：输出打满 1.000 约 80 ms，积分继续猛涨 ⇒ 峰值 5750（目标 3565），超调 61%
   *    ② 加"饱和时冻结积分"后：超调降到 45%，但**仍在**
   *    ③ 加"目标斜坡"后：输出不再打满（起步 0.868），超调降到 31%
   *    ④ 把 Ki 减半（0.002→0.001）：**反而升到 45%** —— 说明主导因素不是 Ki 大小
   *
   *  拟合波形（③ 那次）发现的关键事实：
   *    起步第一个周期输出就是 0.868，而前馈只有 0.41 ⇒ **积分已经涨了约 0.2**。
   *    也就是说积分在误差还很大的头几十毫秒里"冲"上去了一大截，
   *    之后轮子追上目标，这部分积分却退不出来（只能靠负误差慢慢放），于是冲过头。
   *
   *  ⇒ 真正的解法是**限制积分累积的速度**，而不是改 Ki 的最终幅度：
   *     Ki 决定"稳态能攒到多少"（由负载需求决定，不能乱动），
   *     而变化率限幅决定"瞬态能冲多快"（这才是超调的来源）。
   *
   *  两个约束叠加：
   *    · 饱和时冻结（conditional integration）—— 输出撞限幅时积分没有意义
   *    · 变化率限幅 SPD_INT_RATE_MAX —— 每周期积分增量不超过 ±rate·dt
   *
   *  ⚠️ 别再用"调 Ki/Kp"去治这个超调：③→④ 的对比已经证明方向错了。
   *     要更快收敛就调大 SPD_INT_RATE_MAX，要更保守就调小。*/
  {
    float out_now = ff + s_kp * err + w->integ - s_kd * ((pv - w->prev_pv) / dt);
    float out_new = out_now + s_ki * err * dt;
    uint8_t sat_high = (out_now >=  s_duty_max) ? 1U : 0U;
    uint8_t sat_low  = (out_now <= -s_duty_max) ? 1U : 0U;
    float   d_ki     = s_ki * err * dt;                 /* 本周期想加的积分量 */
    float   rate_cap = s_int_rate * dt;                 /* 本周期允许加的上限 */

    if (d_ki >  rate_cap) d_ki =  rate_cap;
    if (d_ki < -rate_cap) d_ki = -rate_cap;

    if ((!sat_high && !sat_low) ||                              /* 没饱和：正常累加 */
        (sat_high && (out_new < out_now)) ||                    /* 饱和在上限但积分在往回拉：允许 */
        (sat_low  && (out_new > out_now))) {                    /* 饱和在下限但积分在往回拉：允许 */
      w->integ += d_ki;
    }
    if (w->integ >  s_int_max) w->integ =  s_int_max;
    if (w->integ < -s_int_max) w->integ = -s_int_max;
  }

  d = (pv - w->prev_pv) / dt;
  w->prev_pv = pv;

  out = ff + s_kp * err + w->integ - s_kd * d;
  if (out >  s_duty_max) out =  s_duty_max;
  if (out < -s_duty_max) out = -s_duty_max;
  /* 🔴 保护②：制动期间**限制反向占空比**（默认 0.86 太狠 —— 电流尖峰、啃齿轮）。
   *   车轮惯性很小，0.50 的反向力矩足够快速吃动能。*/
  if ((s_brake_on != 0U) && (fabsf(out) > SPD_BRAKE_DUTY_MAX)) {
    out = (out > 0.0f) ? SPD_BRAKE_DUTY_MAX : -SPD_BRAKE_DUTY_MAX;
  }

  /* 堵转 / 顶死保护 */
  if ((fabsf(w->sp) > SPD_STALL_SP) &&
      (fabsf(out) > SPD_STALL_DUTY) &&
      (fabsf(pv)  < SPD_STALL_PV)) {
    w->stall_ms += (int32_t)(dt * 1000.0f);
    if (w->stall_ms > SPD_STALL_MS) {
      if (race_local()) race_note_stop(RACE_STOP_STALL);
      w->sp = 0.0f; w->out = 0.0f; w->integ = 0.0f; w->stall_ms = 0;
      s_stall |= (uint8_t)(1U << idx);
      s_stall_cnt++;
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

/* 🔴 2026-10-04 改语义：**读不再清零**。
   原来"读后自动清"会让 1 Hz 遥测把堵转事件吃掉（`Q` 也会吃）——
   调参时看到"没堵转"，可能只是被读走了，不是真没发生。
   现在：读只看；要清得显式发 `Z C`；另有累计计数 `speed_stall_count()`。 */
uint8_t  speed_stalled(void)      { return s_stall; }
void     speed_stall_clear(void)  { s_stall = 0; }
uint32_t speed_stall_count(void)  { return s_stall_cnt; }

/* 🔴 2026-10-06：**动态制动开关**（真刹车，不是断电溜车）。
 *   用户实测证据：目标写 0 时 `tgt=+0/+0 act=+4800/+4400 d=+0.00/+0.00`
 *   —— 目标 0、占空比 0，可轮子还在 4800 counts/s 转 ⇒ 那是"滑行"，不是"刹车"。
 *   ⇒ 打开后 run_wheel 会用 `out = −Kp×实测转速` 反向出力，把动能吃掉。
 *   用法：`speed_enable(1); speed_set_both(0); speed_brake(1); …等 N ms…; speed_brake(0);`
 *   ⚠️ 用完必须关，否则"正常停车"会变成"猛地一顶"。*/
void    speed_brake(uint8_t on) { s_brake_on = on ? 1U : 0U; }
uint8_t speed_braking(void)     { return s_brake_on; }

/* 🔴🔴 2026-10-06 用户点破"70 ms 根本没起作用" ⇒ 真正的刹法：
 *   不要"轻轻反向点一下"（上一版的错：−0.0004×转速 ⇒ 4700 counts/s 只给 0.19 占空比），
 *   而是**让速度环反向去追一个反向目标**（等于挂倒挡顶住）：
 *      · 目标 = −sgn(实测转速) × max(|实测|, 最小反向速度)
 *      · 实测 +4700 ⇒ 目标 −4700 ⇒ 误差 −9400 ⇒ Kp(0.00012) 就给 −1.0 占空比（打满反向）
 *      · 转速降下来 ⇒ 误差自己变小 ⇒ 输出自己松掉（不会一直倒着冲）
 *   ⚠️ 用完必须 `speed_brake_hold(0)`，并把目标恢复（调用方负责）。*/
void speed_brake_hold(uint8_t on)
{
  if (on) {
    uint8_t i;
    for (i = 0; i < 2U; i++) {
      float pv = s_w[i].pv;
      float mag = fabsf(pv);
      /* 🔴 保护①：**轮子已经反向转了就别再反接**（否则等于堵转、啃齿轮）。
       *   只对"还在正转"的轮子施加反向力矩；已经停下/反了的，目标给 0 放开。*/
      if (mag < SPD_BRAKE_MIN_CPS) {
        s_w[i].sp      = 0.0f;
        s_w[i].sp_ramp = 0.0f;
        s_w[i].integ   = 0.0f;
        continue;
      }
      s_w[i].sp = (pv > 0.0f) ? -mag : mag;
      /* 🔴 关键：**把斜坡状态一起设过去**，否则目标斜坡（20000 counts/s²）
       *   要以每拍 200 counts/s 的速度爬 9200 ⇒ **460 ms 才反向**，
       *   这 460 ms 里速度环还在往前推 ⇒ 现象就是"完全没刹车"（用户实测）。
       *   急刹不能有爬升 ⇒ 直接把 sp_ramp 设成目标值。*/
      s_w[i].sp_ramp = s_w[i].sp;
      s_w[i].integ   = 0.0f;
    }
  }
  s_brake_on = on ? 1U : 0U;
}

/* 🔴 2026-10-04 加：前馈 / 积分幅度限幅 / 积分变化率 / 目标斜坡 / 输出上限
   —— 运行时可变（原来全是宏，改一次要重烧一次）。默认值与宏值逐字相同。*/
void speed_set_limits(float ff_duty, float int_max, float ramp_cps, float duty_max)
{
  if (ff_duty  < 0.0f)   ff_duty  = 0.0f;
  if (ff_duty  > 1.0f)   ff_duty  = 1.0f;
  if (int_max  < 0.0f)   int_max  = 0.0f;
  if (int_max  > 1.0f)   int_max  = 1.0f;
  if (ramp_cps < 100.0f) ramp_cps = 100.0f;
  if (duty_max < 0.10f)  duty_max = 0.10f;
  if (duty_max > 1.0f)   duty_max = 1.0f;
  s_ff_duty = ff_duty; s_int_max = int_max; s_ramp_cps = ramp_cps; s_duty_max = duty_max;
}

void speed_get_limits(float *ff_duty, float *int_max, float *ramp_cps, float *duty_max)
{
  if (ff_duty)  *ff_duty  = s_ff_duty;
  if (int_max)  *int_max  = s_int_max;
  if (ramp_cps) *ramp_cps = s_ramp_cps;
  if (duty_max) *duty_max = s_duty_max;
}
