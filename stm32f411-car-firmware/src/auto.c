/**
 * @file    auto.c
 * @brief   避障：先制动吃掉前冲，再"撇出去 → 平行走过 → 拐回来"
 *
 *  🔴🔴 2026-10-06 晚第四轮（用户："撞飞了 / 30° 不够多 / 还要考虑车身"）：
 *    前一轮的五段（转出30°→直行250→转回30°→直行250→交回）**实测撞飞了**。
 *    把那次的尺寸摊开来算，全是几何必然（不是运气）：
 *      · 横移 = 250 × sin30° = **125 mm**；而不碰的最小中心距 = 车半宽 75 + 障碍半宽 67.5
 *        = 142.5 mm，加余量要 ~200 mm ⇒ **差 7.5 cm，注定刮上**。
 *      · 车"斜着走"时横向占位 = 15·cosθ + 25·sinθ（θ=30° ⇒ 25.5 cm）⇒ 斜行段必须在
 *        **车还没到障碍之前就结束**，所以"用加长斜行段来补横移"这条走不通
 *        （250→400 时前进 34.6 cm > 安全线 30 cm，车斜着就顶上去了）。
 *      · 车长 25 cm ⇒ "整车过障"要往前 **61 cm**（触发 33 + 障碍厚 3 + 车长 25），
 *        原来 21.6 + 25 = 46.6 cm ⇒ **车尾还没过完就交回巡线了**。
 *      · 触发时车还在 **0.45 m/s**，而 ① 之前**没有制动** ⇒ 一边原地转一边往前滑
 *        5~10 cm（P4 早就吃过这条：出线前必须先制动）。
 *
 *    所以改成（用户拍板"甲"）：**θ=45° / 斜行 283 mm（横移 200 mm、前进 200 mm）
 *      → 平行走过 420 mm（整车过障）→ 再拐 45° / 斜行 283 mm 走回线上**，
 *    前面加一段**制动**（反向出力吃前冲，和 P4 出线前制动同款）。
 *
 *  当前流程（+- 表示这一段的航向）：
 *      守候 ─障碍(连续两帧有效)─> ①制动(反向出力) ─停住─> ②转出 +45°(往右)
 *        ─到位─> ③斜行A 283mm(−45°) ─走够─> ④转回 45°(回到 0°，与赛道平行)
 *        ─到位─> ⑤直行B(0°，整车过障) ─走够─> ⑦行进中拐回并搜线
 *        ─见线收角─> 跟线 ─跟稳─> ⑧交回巡线 ─> 守候
 *
 *  · ①~⑦ 期间本模块独占控制（巡线横向控制被冻结，见 `track.c` 的 freeze 分支）；
 *  · ⑧ 之后完全交回巡线，车自己把航向拉回黑线上。
 *  · 参数全部运行时可改：`A D` 转角 · `A E` 斜行段 · `A F` 平行段 · `A X` 方向 · `A S` 速度。
 */
#include "auto.h"
#include "race.h"
#include "app.h"
#include "blackbox.h"
#include "bsp.h"
#include "encoder.h"
#include "imu.h"
#include "track.h"
#include "speed.h"
#include "tof.h"
#include "turn.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* ---------------------------------------------------------------- 参数（全是物理量）*/
#define AUTO_THR_DEF_MM   400U     /* 障碍阈值（实测有效量程 ≥800 mm，取 400 留余量）*/
#define AUTO_TURN_DEG_DEF 45.0f    /* 名义绕行转角（度，`A D` 可改）。
                                    *   为什么 45°（不是 30°）：横移 = L·sinθ，而"斜行段的前进量"
                                    *   = L·cosθ = 横移/tanθ 必须 ≤30 cm（否则车斜着就顶到障碍）。
                                    *   横移要 200 mm ⇒ tanθ ≥ 200/300 ⇒ **θ ≥ 34°，取 45° 最省事**。
                                    *   `turn_to` 约定：**正 = 左转**；往右绕 ⇒ ② 用 −deg。*/
#define AUTO_TURN_RIGHT   1U       /* **默认**绕行方向（1 = 往右绕，那天左边是柜子）：`A X 1/0` 可改。*/
#define AUTO_DIAG_MM_DEF  283.0f   /* ③ 斜行段长度（mm，`A E` 可改）。
                                    *   283 × sin45° = **200 mm 横移**（够 142.5 的不碰线 + 余量）。*/
#define AUTO_PARA_MM_DEF  420.0f   /* A T 处触发时的平行段基准，A F 可调。 */
#define AUTO_DRIVE_V_DEF  0.25f    /* ③⑤⑦ 的默认直行速度（m/s）：`A S <m/s>` 可改。*/
#define AUTO_CONFIRM_N    2U       /* 两个连续有效的新帧低于阈值才制动 */
#define AUTO_CONFIRM_MAX_GAP_MS 100U
#define AUTO_PHASE_MAX_MS 6000U    /* 每段的兜底超时（转到/走到就提前结束）*/
#define AUTO_HANDOFF_QUIET_MS 300U /* 避开障碍刚离开车旁时的重复触发 */
#define AUTO_APPROACH_FRAME_TIMEOUT_MS 120U
#define AUTO_APPROACH_DROPOUT_FRAMES 3U
#define AUTO_APPROACH_DELAY_S 0.140f
#define AUTO_APPROACH_MARGIN_M 0.050f
#define AUTO_APPROACH_DECEL_MPS2 0.80f /* 冲刺档提前降回稳妥档速度，落地用轮速和位移校核 */
#define AUTO_APPROACH_NEAR_MARGIN_MM 650U
#define AUTO_HANDOFF_STEER_MS 300U /* 进入提速后逐渐放开差速限制 */
#define AUTO_HANDOFF_RAMP_DEF_MS 300U
#define AUTO_TEST_HANDOFF_RAMP_MS 60U
#define AUTO_BRAKE_MAX_MS 150U     /* ① 制动的**时间上限**（刹到轮子慢下来就提前结束）*/
#define AUTO_BRAKE_DONE_CPS 800.0f /* 两轮都慢到这个转速以下 ⇒ 认为"前冲吃掉了"（≈0.11 m/s）*/
#define AUTO_REDO_MAX     3U       /* 护栏：连续绕行超过这么多次 ⇒ 停车（治"两边都堵无限来回绕"）*/
#define AUTO_REDO_WIN_MS  3000U    /* "上一次绕行结束到现在"小于这么久 ⇒ 算作"连续"*/

/* 毫米 → 编码器计数（与 odom 同口径）*/
#define AUTO_MM_PER_COUNT  (1000.0f / SPD_COUNTS_PER_MPS)
#define AUTO_DEG_TO_RAD    0.0174532925f
#define AUTO_BODY_LENGTH_MM 250.0f
#define AUTO_RESERVE_DEF_MM  50.0f
#define AUTO_HEADING_KP    0.005f  /* 航向每偏 1°，每轮修正 0.005 m/s */
#define AUTO_HEADING_MAX   0.05f   /* 单轮航向修正上限（m/s）*/
#define AUTO_PASS_DRIVE_MPS 0.45f  /* ③斜行和⑤平行直行的巡航目标 */
#define AUTO_TEST_PARALLEL_MPS 0.50f
#define AUTO_TEST_PARALLEL_RAMP_SCALE 4.0f
#define AUTO_PASS_SLOWDOWN_MM 60.0f /* 段末提前收回 A S，降低入转和入回线的惯性 */
#define AUTO_SPRINT_TURN_SPEED_SCALE 1.25f
#define AUTO_TEST_TURN_SPEED_SCALE 1.45f
#define AUTO_TEST_TURN_RAMP_SCALE 4.0f
#define AUTO_SPRINT_TURN_LIMIT_DEG 60.0f /* 快档仅用于常规转出和转回 */
#define AUTO_REJOIN_CENTER 0x18U   /* X4 / X5 */
#define AUTO_REJOIN_HANDOFF_TICKS 2U
#define AUTO_REJOIN_STABLE_TICKS 3U
#define AUTO_REJOIN_PROBE_RESUME_MS 6000U
#define AUTO_REJOIN_EDGE_TICKS 2U
#define AUTO_REJOIN_LINE_HOLD_MS 60U
#define AUTO_REJOIN_MAX_STEER_RATIO 0.90f
#define AUTO_REJOIN_HEADING_YAW_GAIN 3.0f /* 搜线航向偏差（度）→ 度/秒 */
#define AUTO_REJOIN_APPROACH_YAW_DPS 75.0f /* 见线前更快切向赛道，缩短前向位移 */
#define AUTO_REJOIN_LINE_YAW_GAIN 50.0f   /* 归一化灰度偏差 → 度/秒 */
#define AUTO_REJOIN_CAPTURE_YAW_DPS 40.0f
#define AUTO_REJOIN_CAPTURE_MPS 0.25f  /* 确认见线后限制前进速度 */
#define AUTO_REJOIN_YAW_ERROR_FULL_DPS 90.0f
#define AUTO_REJOIN_CENTER_ERR 0.20f
#define AUTO_REJOIN_STABLE_MM 15.0f
#define AUTO_REJOIN_ACCEL_YAW_DPS 35.0f /* 巡线接手后，收住偏航才开始提速 */

static uint8_t  s_on  = 0U;
static uint8_t  s_st  = 0U;   /* 0=守候 1=制动 2=转出 3=斜行A 4=转回 5=直行B 7=行进回线 8=交回 9=回线跟随 */
static uint16_t s_thr = AUTO_THR_DEF_MM;
static float    s_v   = AUTO_DRIVE_V_DEF;    /* `A S <m/s>` */
static float    s_deg = AUTO_TURN_DEG_DEF;   /* `A D <deg>` */
static float    s_diag = AUTO_DIAG_MM_DEF;   /* `A E <mm>` 斜行段 */
static float    s_para = AUTO_PARA_MM_DEF;   /* A T 对应的平行段基准（A F） */
static float    s_exit_clearance_override;  /* A J：目标越过障碍前缘的距离 */
static float    s_reserve = AUTO_RESERVE_DEF_MM; /* 斜行前方余量（A B） */
static uint8_t  s_hit = 0U;
static uint32_t s_tof_seen;
static uint32_t s_tof_seen_ms;
static uint16_t s_approach_mm = TOF_MM_INVALID;
static uint8_t  s_approach_invalid_frames;
static uint8_t  s_approach_frame_seen;
static uint32_t s_t0  = 0U;
static float    s_dist_mm = 0.0f;   /* 当前直行段已走距离 */
static int8_t   s_dir = 1;          /* +1 往左绕 / −1 往右绕（`A X 1/0`）*/
static float    s_entry_heading;   /* 避障起始航向 */
static float    s_target_heading;  /* 当前转向或直行段的目标航向 */
static float    s_rejoin_limit;    /* 0 时搜索上限沿用斜行段长度 */
static float    s_rejoin_stable_mm;
static uint8_t  s_rejoin_center_ticks;
static float    s_handoff_speed;
static uint32_t s_handoff_ramp_ms = AUTO_HANDOFF_RAMP_DEF_MS;
static uint8_t  s_rejoin_edge_ticks;
static uint32_t s_rejoin_last_line_ms;
static uint8_t  s_rejoin_stable_ticks;
static uint8_t  s_redo = 0U;        /* 连续绕行次数 */
static uint8_t  s_redo_max = AUTO_REDO_MAX;   /* 🔴 2026-10-07：护栏次数运行时可调（`A R <n>`，0 = 关）*/
static uint32_t s_end_ms = 0U;      /* 上一次绕行结束的时刻 */

static struct {
  uint16_t trigger_mm;
  int8_t dir;
  float brake_mm;
  float forward_mm;
  float angle_deg;
  float diagonal_mm;
  float parallel_mm;
  float exit_clearance_mm;
} s_route;

void auto_init(void)
{
  s_on = 0U; s_st = 0U; s_hit = 0U; s_dist_mm = 0.0f;
  s_dir = (AUTO_TURN_RIGHT != 0U) ? -1 : 1;
  s_redo = 0U; s_end_ms = 0U;
}

void auto_enable(uint8_t on)
{
  if (on && !s_on) {
    s_tof_seen = tof_frame_seq();
    s_approach_frame_seen = 0U;
    s_approach_mm = TOF_MM_INVALID;
    s_approach_invalid_frames = 0U;
  }
  s_on = on ? 1U : 0U;
  if (!s_on) {
    s_st = 0U; s_hit = 0U;
    tof_cancel_roi_scan();
    speed_brake_hold(0);          /* 别把"制动模式"带出去 */
    turn_stop();
  }
}

uint8_t  auto_enabled(void)      { return s_on; }
int8_t   auto_stage(void)        { return s_on ? (int8_t)s_st : -1; }
void     auto_set_speed(float mps){ if (mps < 0.05f) mps = 0.05f;
                                    if (mps > 1.20f) mps = 1.20f;
                                    s_v = mps; }
float    auto_speed(void)        { return s_v; }
void     auto_set_threshold(uint16_t mm) { if (mm < 50U) mm = 50U;
                                           if (mm > 3000U) mm = 3000U;
                                           s_thr = mm; }
uint16_t auto_threshold(void)    { return s_thr; }

/* 🔴 绕行几何全部运行时可改（原来全是编译期宏 ⇒ 改一次要重烧一次）。*/
void     auto_set_turn_deg(float d) { if (d < 0.0f) d = -d;      /* 方向由 s_dir 管 */
                                      if (d < 5.0f) d = 5.0f;
                                      if (d > 90.0f) d = 90.0f;
                                      s_deg = d; }
float    auto_turn_deg(void)        { return s_deg; }
void     auto_set_diag_mm(float mm) { if (mm < 50.0f) mm = 50.0f;
                                      if (mm > 2000.0f) mm = 2000.0f;
                                      s_diag = mm; }
float    auto_diag_mm(void)         { return s_diag; }
void     auto_set_rejoin_limit(float mm)
{
  s_rejoin_limit = mm <= 0.0f ? 0.0f : fmaxf(50.0f, fminf(mm, 2000.0f));
}
float    auto_rejoin_limit(void)    { return s_rejoin_limit > 0.0f ? s_rejoin_limit : s_diag; }
float    auto_rejoin_limit_override_mm(void) { return s_rejoin_limit; }
void     auto_set_para_mm(float mm) { if (mm < 50.0f) mm = 50.0f;
                                      if (mm > 2000.0f) mm = 2000.0f;
                                      s_para = mm; }
float    auto_para_mm(void)         { return s_para; }
void     auto_set_exit_clearance_mm(float mm)
{
  s_exit_clearance_override = mm <= 0.0f ? 0.0f : fmaxf(50.0f, fminf(mm, 2000.0f));
}
float    auto_exit_clearance_override_mm(void) { return s_exit_clearance_override; }
void     auto_set_handoff_ramp_ms(uint32_t ms) { s_handoff_ramp_ms = ms; }
uint32_t auto_handoff_ramp_ms(void) { return s_handoff_ramp_ms; }
void     auto_set_reserve_mm(float mm) { s_reserve = fmaxf(20.0f, fminf(mm, 300.0f)); }
float    auto_reserve_mm(void)      { return s_reserve; }
void     auto_set_dir(uint8_t right){ s_dir = right ? -1 : 1; }
/* 🔴 2026-10-07：连续绕行护栏次数运行时可调（`A R <n>`；0 = 关护栏 = 无限绕）。
 *   默认 3（实测"左边柜子 + 右边电阻包"时会无限来回绕，所以必须有这道护栏）。*/
void     auto_set_redo_max(uint8_t n){ if (n > 20U) n = 20U; s_redo_max = n; }
uint8_t  auto_redo_max(void)        { return s_redo_max; }
uint8_t  auto_dir_right(void)       { return (s_dir < 0) ? 1U : 0U; }

/* 兼容旧接口：横向避让量（本版不用了，绕行是"转向+直行"七段）⇒ 恒 0 */
float    auto_avoid_offset(void) { return 0.0f; }

/* 🔴 巡线环要不要**冻结横向控制**：①~⑦ 要，⑧ 交回巡线。
 *   ⚠️ 丢线检测**绝不冻结**（踩过坑：冻结了 ⇒ 绕完离线一路直行回不来）。*/
uint8_t  auto_avoid_active(void) { return s_on && s_st >= 1U && s_st <= 7U; }

static uint32_t handoff_ramp_ms(void)
{
  return track_sprint_test() && s_handoff_ramp_ms > AUTO_TEST_HANDOFF_RAMP_MS ?
         AUTO_TEST_HANDOFF_RAMP_MS : s_handoff_ramp_ms;
}

float auto_track_speed(float base_mps, uint32_t now)
{
  if (!s_on || (s_st != 9U && s_st != 8U)) return base_mps;
  float start = fminf(base_mps, s_handoff_speed);
  if (s_st == 9U) return start;
  float fraction = fminf(1.0f, (float)(now - s_t0) / (float)handoff_ramp_ms());
  return start + (base_mps - start) * fraction;
}

float auto_approach_speed_limit(float sprint_mps, float entry_mps, uint32_t now, const char **reason)
{
  *reason = "避障未开启或正在回线";
  if (!s_on || (s_st != 0U && s_st != 8U)) return entry_mps;
  /* 实体 KEY2 只在两帧确认障碍后制动，回线交接仍用基准速度。 */
  if (track_sprint_test()) return s_st == 0U ? sprint_mps : entry_mps;
  *reason = "ToF 无新帧";
  if (!s_approach_frame_seen || now - s_tof_seen_ms >= AUTO_APPROACH_FRAME_TIMEOUT_MS) return entry_mps;
  if (s_approach_mm == TOF_MM_INVALID) return sprint_mps;
  *reason = "近距后连续丢测";
  if (s_approach_invalid_frames >= AUTO_APPROACH_DROPOUT_FRAMES) return entry_mps;

  *reason = "前方测距触发";
  float measured_mps = (speed_actual(SPD_WHEEL_L) + speed_actual(SPD_WHEEL_R)) *
                       (0.5f / SPD_COUNTS_PER_MPS);
  float usable_m = ((float)s_approach_mm - (float)s_thr) * 0.001f -
                   fmaxf(measured_mps, 0.0f) * AUTO_APPROACH_DELAY_S - AUTO_APPROACH_MARGIN_M;
  float limit_mps = sqrtf(entry_mps * entry_mps + 2.0f * AUTO_APPROACH_DECEL_MPS2 *
                          fmaxf(usable_m, 0.0f));
  return fminf(sprint_mps, limit_mps);
}

float auto_track_steer(float steer, float base_mps, uint32_t now)
{
  if (!s_on || (s_st != 9U && s_st != 8U)) return steer;

  float speed = auto_track_speed(base_mps, now);
  float fade = s_st == 9U ? 1.0f :
               fmaxf(0.0f, 1.0f - (float)(now - s_t0) / (float)AUTO_HANDOFF_STEER_MS);
  /* 转向由灰度巡线负责，这里只限制差速以保持两轮前进。 */
  float limit = speed * (1.0f - 0.10f * fade);
  return fmaxf(-limit, fminf(limit, steer));
}

const char *auto_state_name(void)
{
  if (!s_on)      return "关";
  if (s_st == 1U) return "制动";
  if (s_st == 2U) return "转出";
  if (s_st == 3U) return "斜行A";
  if (s_st == 4U) return "转回";
  if (s_st == 5U) return "直行B";
  if (s_st == 7U) return "搜索回线";
  if (s_st == 8U) return "交回";
  if (s_st == 9U) return "巡线接管";
  return "守候";
}

static void abort_avoidance(race_stop_reason_t stop, const char *reason)
{
  race_note_stop(stop);
  if (s_st == 3U) bb_record_avoidance(BB_AVOID_DIAG_ACTUAL_MM, (int16_t)lroundf(s_dist_mm));
  if (s_st == 5U) bb_record_avoidance(BB_AVOID_PARALLEL_ACTUAL_MM, (int16_t)lroundf(s_dist_mm));
  track_follow(0U);
  auto_enable(0U);
  printf("AUTO: %s，已停车\r\n", reason);
}

static void start_turn(uint8_t stage, float heading, uint32_t now)
{
  turn_stop();
  float delta_deg = heading - imu_heading();
  float cruise_scale = track_sprint_speed() > 0.0f && fabsf(delta_deg) <= AUTO_SPRINT_TURN_LIMIT_DEG ?
                       (track_sprint_test() ? AUTO_TEST_TURN_SPEED_SCALE : AUTO_SPRINT_TURN_SPEED_SCALE) : 1.0f;
  float ramp_scale = track_sprint_test() && cruise_scale > 1.0f ? AUTO_TEST_TURN_RAMP_SCALE : 1.0f;
  if (!turn_to_with_profile(delta_deg, cruise_scale, ramp_scale)) {
    abort_avoidance(RACE_STOP_AVOID_TURN, "转向无法启动（检查 IMU 标定）");
    return;
  }
  s_target_heading = heading;
  s_st = stage;
  s_t0 = now;
}

static uint8_t fast_parallel_drive(void)
{
  return s_st == 5U && track_sprint_test();
}

static float pass_drive_speed(void)
{
  return fmaxf(s_v, fast_parallel_drive() ? AUTO_TEST_PARALLEL_MPS : AUTO_PASS_DRIVE_MPS);
}

static void drive_heading(float remaining_mm)
{
  float fraction = fminf(1.0f, fmaxf(0.0f, remaining_mm / AUTO_PASS_SLOWDOWN_MM));
  float base_mps = s_v + (pass_drive_speed() - s_v) * fraction;
  float max_correction = fminf(AUTO_HEADING_MAX, base_mps * 0.35f);
  float correction = (s_target_heading - imu_heading()) * AUTO_HEADING_KP;
  correction = fmaxf(-max_correction, fminf(max_correction, correction));
  float left = (base_mps - correction) * SPD_COUNTS_PER_MPS;
  float right = (base_mps + correction) * SPD_COUNTS_PER_MPS;
  if (fast_parallel_drive()) {
    speed_set_targets_with_ramp(left, right, AUTO_TEST_PARALLEL_RAMP_SCALE);
  } else {
    speed_set_target(SPD_WHEEL_L, left);
    speed_set_target(SPD_WHEEL_R, right);
  }
}

static uint8_t turn_ready(uint32_t now)
{
  if (turn_busy() && (uint32_t)(now - s_t0) < AUTO_PHASE_MAX_MS) return 0U;
  if (!turn_reached()) {
    abort_avoidance(RACE_STOP_AVOID_TURN, "转向未到位或已超时");
    return 0U;
  }
  return 1U;
}

static uint8_t start_drive(uint32_t now)
{
  if (!turn_ready(now)) return 0U;
  speed_enable(1U);
  s_st++;
  s_t0 = now;
  s_dist_mm = 0.0f;
  return 1U;
}

/* 沿入障航向的有符号位移。原地转向两轮相抵，制动回退会扣除。 */
static float forward_mm(int32_t al, int32_t ar)
{
  float distance = ((float)al + (float)ar) * 0.5f * AUTO_MM_PER_COUNT;
  return distance * cosf((imu_heading() - s_entry_heading) * AUTO_DEG_TO_RAD);
}

static void plan_route(void)
{
  const float nominal_angle = s_deg * AUTO_DEG_TO_RAD;
  const float lateral = s_diag * sinf(nominal_angle);
  const float nominal_forward = fmaxf(0.0f, s_diag * cosf(nominal_angle));
  const float remaining = (float)s_route.trigger_mm - fmaxf(0.0f, s_route.brake_mm);
  bb_record_avoidance(BB_AVOID_BRAKE_MM, (int16_t)lroundf(s_route.brake_mm));
  printf("AUTO: 制动起点 %u mm，净前移 %.0f mm，估计余距 %.0f mm\r\n",
         (unsigned)s_route.trigger_mm, (double)s_route.brake_mm, (double)remaining);
  /* 余量只限制前移。空间不足时保留侧移，斜行方向最多转到 90°。 */
  const float planned_forward = fminf(nominal_forward, fmaxf(0.0f, remaining - s_reserve));
  s_route.angle_deg = atan2f(lateral, planned_forward) / AUTO_DEG_TO_RAD;
  s_route.diagonal_mm = hypotf(lateral, planned_forward);
  s_route.exit_clearance_mm = s_exit_clearance_override > 0.0f ? s_exit_clearance_override
    : fmaxf(AUTO_BODY_LENGTH_MM, s_para + nominal_forward - (float)s_thr);
  s_route.forward_mm = s_route.brake_mm;
  bb_record_avoidance(BB_AVOID_ANGLE_TENTHS, (int16_t)lroundf(s_route.angle_deg * 10.0f));
  bb_record_avoidance(BB_AVOID_DIAG_PLAN_MM, (int16_t)lroundf(s_route.diagonal_mm));
}

static float travel_mm(int32_t al, int32_t ar)
{
  return (fabsf((float)al) + fabsf((float)ar)) * 0.5f * AUTO_MM_PER_COUNT;
}

/* 用编码器判断段长，并按 IMU 航向持续修正左右轮。 */
static uint8_t drive_done(int32_t al, int32_t ar, float want_mm, uint32_t now)
{
  s_dist_mm += travel_mm(al, ar);
  if (s_dist_mm >= want_mm) return 1U;
  if ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS) {
    abort_avoidance(RACE_STOP_AVOID_DISTANCE, "绕行直行段超时，未达到目标里程");
    return 0U;
  }
  drive_heading(want_mm - s_dist_mm);
  return 0U;
}

static uint8_t rejoin_bitmap(void)
{
  /* 横带可能让中间探头全亮，不能据此确认纵向巡线。 */
  return track_channel_count() >= 7U ? 0U : track_bitmap();
}

static uint8_t rejoin_centered(uint8_t bits)
{
  return (bits & AUTO_REJOIN_CENTER) && fabsf(track_last_error()) <= AUTO_REJOIN_CENTER_ERR;
}

static uint8_t rejoin_center_confirmed(uint8_t bits)
{
  if (!rejoin_centered(bits)) {
    s_rejoin_center_ticks = 0U;
  } else if (s_rejoin_center_ticks < AUTO_REJOIN_HANDOFF_TICKS) {
    s_rejoin_center_ticks++;
  }
  return s_rejoin_center_ticks >= AUTO_REJOIN_HANDOFF_TICKS;
}

/* 收线时降低平均轮速，尽量保留按 A S 算出的差速，两轮继续前转。 */
static void drive_rejoin(float ratio, float base_mps)
{
  ratio *= s_v / base_mps;
  ratio = fmaxf(-AUTO_REJOIN_MAX_STEER_RATIO, fminf(AUTO_REJOIN_MAX_STEER_RATIO, ratio));
  float base_cps = fminf(base_mps * SPD_COUNTS_PER_MPS, SPD_COUNTS_MAX / (1.0f + fabsf(ratio)));
  float steer_cps = base_cps * ratio;
  speed_set_target(SPD_WHEEL_L, base_cps + steer_cps);
  speed_set_target(SPD_WHEEL_R, base_cps - steer_cps);
}

static void search_line(uint32_t now, float moved_mm)
{
  uint8_t moving = speed_enabled();
  float yaw_rate = imu_yaw_rate();
  uint8_t bits = rejoin_bitmap();
  if (moving) s_dist_mm += moved_mm;
  if (s_rejoin_edge_ticks >= AUTO_REJOIN_EDGE_TICKS) {
    if ((uint32_t)(now - s_rejoin_last_line_ms) > AUTO_REJOIN_LINE_HOLD_MS) s_rejoin_edge_ticks = 0U;
  } else if (!bits) {
    s_rejoin_edge_ticks = 0U;
  }
  if (bits) {
    s_rejoin_last_line_ms = now;
    if (s_rejoin_edge_ticks < AUTO_REJOIN_EDGE_TICKS && ++s_rejoin_edge_ticks == AUTO_REJOIN_EDGE_TICKS) {
      printf("AUTO: 见线，按灰度收角（%.0f mm，偏航率 %+.0f°/s），限速 %.2f m/s\r\n",
             (double)s_dist_mm, (double)yaw_rate, (double)fminf(s_v, AUTO_REJOIN_CAPTURE_MPS));
    }
  }

  uint8_t capturing = s_rejoin_edge_ticks >= AUTO_REJOIN_EDGE_TICKS;
  float base_mps = capturing ? fminf(s_v, AUTO_REJOIN_CAPTURE_MPS) : s_v;
  uint8_t centered = rejoin_centered(bits);
  if (rejoin_center_confirmed(bits)) {
    if (!track_following()) {
      abort_avoidance(RACE_STOP_AVOID_LINE_OFF, "回线时巡线未开启");
      return;
    }
    s_handoff_speed = base_mps;
    track_resume_after_avoidance(0.0f);
    if (!moving) speed_enable(1U);
    s_st = 9U;
    s_t0 = now;
    s_rejoin_stable_mm = 0.0f;
    s_rejoin_stable_ticks = 0U;
    printf("AUTO: 找到回线（%.0f mm）⇒ 巡线已接管转向\r\n", (double)s_dist_mm);
    return;
  }
  if (!centered && (s_dist_mm >= auto_rejoin_limit() || (uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
    abort_avoidance(RACE_STOP_AVOID_SEARCH, "已达回线搜索距离或时间上限，未确认黑线");
    return;
  }
  /* 尚未前进且中间已经见线时，留一拍确认再交回巡线。 */
  if (!moving && centered) return;
  if (!moving) speed_enable(1U);
  float target_yaw;
  /* 短暂看不见线时先收住转动；确认丢线后才恢复原搜线航向。 */
  if (capturing) {
    target_yaw = bits ? -AUTO_REJOIN_LINE_YAW_GAIN * track_last_error() : 0.0f;
    target_yaw = fmaxf(-AUTO_REJOIN_CAPTURE_YAW_DPS, fminf(AUTO_REJOIN_CAPTURE_YAW_DPS, target_yaw));
  } else {
    /* 接近黑线前就控制偏航率，给轮速差调转方向留出时间。 */
    target_yaw = AUTO_REJOIN_HEADING_YAW_GAIN * (s_target_heading - imu_heading());
    target_yaw = fmaxf(-AUTO_REJOIN_APPROACH_YAW_DPS, fminf(AUTO_REJOIN_APPROACH_YAW_DPS, target_yaw));
  }
  /* 左轮快会让车右转，偏航率为负。 */
  drive_rejoin((yaw_rate - target_yaw) / AUTO_REJOIN_YAW_ERROR_FULL_DPS, base_mps);
}

static void follow_rejoin_line(uint32_t now, float moved_mm)
{
  uint8_t bits = rejoin_bitmap();
  if (track_recovery_active()) {
    s_rejoin_stable_mm = 0.0f;
    s_rejoin_stable_ticks = 0U;
  } else if (rejoin_centered(bits)) {
    s_rejoin_stable_mm += moved_mm;
    if (s_rejoin_stable_ticks < AUTO_REJOIN_STABLE_TICKS) s_rejoin_stable_ticks++;
  } else {
    /* 短暂偏出中心扣减进度，弧线上连续有线就还能积累。 */
    s_rejoin_stable_mm = fmaxf(0.0f, s_rejoin_stable_mm - moved_mm);
    if (s_rejoin_stable_ticks > 0U) s_rejoin_stable_ticks--;
  }
  if (s_rejoin_stable_ticks < AUTO_REJOIN_STABLE_TICKS || s_rejoin_stable_mm < AUTO_REJOIN_STABLE_MM) return;
  if (!imu_online() || !imu_calibrated() || fabsf(imu_yaw_rate()) > AUTO_REJOIN_ACCEL_YAW_DPS) return;

  printf("AUTO: ⑧回线已稳定，开始恢复巡线速度（%lu ms）\r\n", (unsigned long)handoff_ramp_ms());
  s_end_ms = now; s_hit = 0U; s_st = 8U; s_t0 = now;
}

static void detect_obstacle(uint32_t now)
{
  uint16_t mm;
  uint32_t seq = tof_frame_seq();
  if ((uint32_t)(now - s_tof_seen_ms) >= AUTO_CONFIRM_MAX_GAP_MS) s_hit = 0U;
  if (seq == s_tof_seen) return;
  if ((uint32_t)(seq - s_tof_seen) != 1U) {
    s_hit = 0U;
    s_approach_invalid_frames = 0U;
  }
  s_tof_seen = seq;
  s_tof_seen_ms = now;
  mm = tof_read_mm();
  s_approach_frame_seen = 1U;
  if (mm != TOF_MM_INVALID) {
    s_approach_mm = mm;
    s_approach_invalid_frames = 0U;
  } else if (s_approach_invalid_frames < AUTO_APPROACH_DROPOUT_FRAMES) {
    ++s_approach_invalid_frames;
    /* 近处有障碍后连续丢测，继续限制冲刺，直到收到新的有效距离。 */
    if (s_approach_invalid_frames == AUTO_APPROACH_DROPOUT_FRAMES &&
        s_approach_mm > (uint32_t)s_thr + AUTO_APPROACH_NEAR_MARGIN_MM) {
      s_approach_mm = TOF_MM_INVALID;
    }
  }
  if (mm != TOF_MM_INVALID && mm < s_thr) {
    if (++s_hit < AUTO_CONFIRM_N) return;

    /* 护栏：短时间内又绕 ⇒ "绕了也没用"（障碍太宽 / 两边都堵）。
     *   实测：左边柜子 + 右边电阻包时，车会在两条障碍之间无限来回绕。*/
    if ((uint32_t)(now - s_end_ms) < AUTO_REDO_WIN_MS) {
      if (s_redo < 255U) s_redo++;
    } else {
      s_redo = 1U;
    }
    if ((s_redo_max != 0U) && (s_redo > s_redo_max)) {
      race_note_stop(RACE_STOP_AVOID_REPEAT);
      printf("AUTO: 连续绕行 %u 次仍被堵 ⇒ 停车（障碍太宽或两边都堵）。要重开就发 A 1\r\n",
             (unsigned)s_redo);
      auto_enable(0);                     /* 里面会 turn_stop()：停轮 + 关速度环 */
      return;
    }

    turn_stop();                          /* 清掉可能残留的转向 */
    speed_brake(0U);                       /* 清掉可能残留的 P4 阻尼 */
    speed_brake_hold(0U);
    speed_enable(1);                      /* 制动要速度环使能才出力 */
    s_route.trigger_mm = mm;
    s_route.dir = s_dir;
    s_route.brake_mm = 0.0f;
    s_entry_heading = imu_heading();
    bb_record_avoidance(BB_AVOID_TRIGGER_MM, (int16_t)mm);
    s_approach_frame_seen = 0U;
    s_approach_mm = TOF_MM_INVALID;
    s_approach_invalid_frames = 0U;
    s_st = 1U; s_t0 = now;
    if (track_sprint_test()) speed_brake_hold(1U);
    if (!wall_guard_on()) tof_start_roi_scan();
    printf("AUTO: 障碍 %u mm ⇒ ①制动（吃掉前冲）\r\n", (unsigned)mm);
  } else {
    s_hit = 0U;
  }
}

void auto_tick(void)
{
  uint32_t now = bsp_millis();
  int32_t  al, ar;

  if (!s_on || track_recovery_braking()) return;
  if ((s_st == 8U || s_st == 9U) && !track_following()) {
    auto_enable(0U);
    return;
  }
  if (auto_avoid_active() && (!imu_online() || !imu_calibrated())) {
    abort_avoidance(RACE_STOP_AVOID_IMU, "IMU 不可用");
    return;
  }

  /* 自己那份编码器增量必须每拍取走（否则积压）*/
  al = enc_take(ENC_C_AUTO, 0);
  ar = enc_take(ENC_C_AUTO, 1);

  switch (s_st) {
    case 8U: { /* 恢复速度期间，300 ms 静默结束后照常探障。 */
      uint32_t elapsed = (uint32_t)(now - s_t0);
      if (elapsed < AUTO_HANDOFF_QUIET_MS) {
        s_tof_seen = tof_frame_seq();
        break;
      }
      if (elapsed >= handoff_ramp_ms()) s_st = 0U;
      /* fall through */
    }
    case 0U:
      detect_obstacle(now);
      break;

    case 1U:   /* ① 制动并记录从触发起的前移 */
      s_route.brake_mm += forward_mm(al, ar);
      speed_brake_hold(1);
      {
        uint8_t stopped = (((fabsf(speed_actual(SPD_WHEEL_L)) < AUTO_BRAKE_DONE_CPS) &&
                            (fabsf(speed_actual(SPD_WHEEL_R)) < AUTO_BRAKE_DONE_CPS)) ? 1U : 0U);
        uint8_t t_out   = (((uint32_t)(now - s_t0) >= AUTO_BRAKE_MAX_MS) ? 1U : 0U);
        if (!stopped && !t_out) break;
        speed_brake_hold(0);
        speed_set_both(0.0f);
        plan_route();
        printf("AUTO: ①制动完成（%lums）⇒ ②转出 %.1f°（往%s）\r\n",
               (unsigned long)(now - s_t0), (double)s_route.angle_deg, (s_route.dir < 0) ? "右" : "左");
        start_turn(2U, s_entry_heading + (float)s_route.dir * s_route.angle_deg, now);
      }
      break;

    case 2U:   /* ② 转出 */
      s_route.forward_mm += forward_mm(al, ar);
      if (start_drive(now)) {
        drive_heading(s_route.diagonal_mm);
        printf("AUTO: ③斜行A %.0f mm（巡航目标 %.2f m/s）\r\n", (double)s_route.diagonal_mm,
               (double)pass_drive_speed());
      }
      break;

    case 3U:   /* ③ 斜行A */
      s_route.forward_mm += forward_mm(al, ar);
      if (drive_done(al, ar, s_route.diagonal_mm, now)) {
        bb_record_avoidance(BB_AVOID_DIAG_ACTUAL_MM, (int16_t)lroundf(s_dist_mm));
        printf("AUTO: ③斜行A 完成（走了 %.0f mm）⇒ ④转回\r\n", (double)s_dist_mm);
        start_turn(4U, s_entry_heading, now);
      }
      break;

    case 4U:   /* ④ 转回，与入障航向平行 */
      s_route.forward_mm += forward_mm(al, ar);
      if (start_drive(now)) {
        s_route.parallel_mm = fmaxf(0.0f, (float)s_route.trigger_mm + s_route.exit_clearance_mm
                                      - s_route.forward_mm);
        drive_heading(s_route.parallel_mm);
        bb_record_avoidance(BB_AVOID_PARALLEL_PLAN_MM, (int16_t)lroundf(s_route.parallel_mm));
        printf("AUTO: ⑤直行B %.0f mm（已前移 %.0f mm，过障余量 %.0f mm，巡航目标 %.2f m/s）\r\n",
               (double)s_route.parallel_mm, (double)s_route.forward_mm,
               (double)s_route.exit_clearance_mm, (double)pass_drive_speed());
      }
      break;

    case 5U:   /* ⑤ 平行直行 */
      if (drive_done(al, ar, s_route.parallel_mm, now)) {
        bb_record_avoidance(BB_AVOID_PARALLEL_ACTUAL_MM, (int16_t)lroundf(s_dist_mm));
        printf("AUTO: ⑤直行B 完成（走了 %.0f mm）⇒ ⑦行进中拐回并搜线（上限 %.0f mm）\r\n",
               (double)s_dist_mm, (double)auto_rejoin_limit());
        /* 转出时可能为避障增大角度，回线只用较小的名义角接近黑线。 */
        s_target_heading = s_entry_heading - (float)s_route.dir * fminf(s_deg, s_route.angle_deg);
        s_st = 7U;
        s_t0 = now;
        s_dist_mm = 0.0f;
        s_rejoin_edge_ticks = 0U;
        s_rejoin_last_line_ms = 0U;
        s_rejoin_center_ticks = 0U;
        search_line(now, 0.0f);
      }
      break;

    case 7U:   /* ⑦ 边走边拐，按灰度收角并确认回线 */
      search_line(now, travel_mm(al, ar));
      break;

    case 9U:   /* 灰度跟线并收车头 */
      follow_rejoin_line(now, travel_mm(al, ar));
      if (s_st != 9U) break;
      /* Keep the low-speed handoff active. Resume probing after the grace
       * period while on the line, and let any active recovery finish first. */
      if ((uint32_t)(now - s_t0) >= AUTO_REJOIN_PROBE_RESUME_MS &&
          !track_recovery_active() && track_bitmap() != 0U) {
        detect_obstacle(now);
      } else {
        s_tof_seen = tof_frame_seq();
        s_hit = 0U;
      }
      break;

    default:
      s_st = 0U;
      break;
  }
}
