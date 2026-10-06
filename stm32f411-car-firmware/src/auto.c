/**
 * @file    auto.c
 * @brief   避障：**七段绕行** —— 先制动吃掉前冲，再"撇出去 → 平行走过 → 拐回来"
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
 *  七段（+- 表示这一段的航向）：
 *      守候 ─障碍(连续3帧)─> ①制动(反向出力) ─停住─> ②转出 +45°(往右)
 *        ─到位─> ③斜行A 283mm(−45°) ─走够─> ④转回 45°(回到 0°，与赛道平行)
 *        ─到位─> ⑤直行B 420mm(0°，整车过障) ─走够─> ⑥拐回线 45°(+45°)
 *        ─到位─> ⑦斜行C 283mm(+45°，横移回来) ─走够─> ⑧交回巡线 ─> 守候
 *
 *  · ①~⑦ 期间本模块独占控制（巡线横向控制被冻结，见 `track.c` 的 freeze 分支）；
 *    ① 制动期间连"写目标"都不许别人碰（否则制动被巡线的目标覆盖 —— 见 auto_owns_wheels）。
 *  · ⑧ 之后完全交回巡线，车自己把航向拉回黑线上。
 *  · 参数全部运行时可改：`A D` 转角 · `A E` 斜行段 · `A F` 平行段 · `A X` 方向 · `A S` 速度。
 */
#include "auto.h"
#include "bsp.h"
#include "encoder.h"
#include "speed.h"
#include "tof.h"
#include "turn.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* ---------------------------------------------------------------- 参数（全是物理量）*/
#define AUTO_THR_DEF_MM   400U     /* 障碍阈值（实测有效量程 ≥800 mm，取 400 留余量）*/
#define AUTO_TURN_DEG_DEF 45.0f    /* ②④⑥ 的转角默认值（度，`A D` 可改）。
                                    *   为什么 45°（不是 30°）：横移 = L·sinθ，而"斜行段的前进量"
                                    *   = L·cosθ = 横移/tanθ 必须 ≤30 cm（否则车斜着就顶到障碍）。
                                    *   横移要 200 mm ⇒ tanθ ≥ 200/300 ⇒ **θ ≥ 34°，取 45° 最省事**。
                                    *   `turn_to` 约定：**正 = 左转**；往右绕 ⇒ ② 用 −deg。*/
#define AUTO_TURN_RIGHT   1U       /* **默认**绕行方向（1 = 往右绕，那天左边是柜子）：`A X 1/0` 可改。*/
#define AUTO_DIAG_MM_DEF  283.0f   /* ③⑦ 斜行段长度（mm，`A E` 可改）。
                                    *   283 × sin45° = **200 mm 横移**（够 142.5 的不碰线 + 余量）。*/
#define AUTO_PARA_MM_DEF  420.0f   /* ⑤ 平行段长度（mm，`A F` 可改）—— 这一段是"整车过障"：
                                    *   触发 33 + 障碍厚 3 + 车长 25 = 61 cm，减去 ③ 前进的 20 cm
                                    *   ⇒ 至少 41 cm，取 420 留余量。*/
#define AUTO_DRIVE_V_DEF  0.15f    /* ③⑤⑦ 的**默认**直行速度（m/s）：`A S <m/s>` 可改。*/
#define AUTO_CONFIRM_N    3U       /* 连续 N 帧 < 阈值才认"有障碍"（滤 TOF 偶发无效）*/
#define AUTO_PHASE_MAX_MS 6000U    /* 每段的兜底超时（转到/走到就提前结束）*/
#define AUTO_HANDOFF_MS   300U     /* ⑧ 交回巡线后的静默期：这段时间不再看障碍，
                                    *   免得刚绕完（障碍还在旁边）立刻又触发一次。*/
#define AUTO_BRAKE_MAX_MS 150U     /* ① 制动的**时间上限**（刹到轮子慢下来就提前结束）*/
#define AUTO_BRAKE_DONE_CPS 800.0f /* 两轮都慢到这个转速以下 ⇒ 认为"前冲吃掉了"（≈0.11 m/s）*/
#define AUTO_REDO_MAX     3U       /* 护栏：连续绕行超过这么多次 ⇒ 停车（治"两边都堵无限来回绕"）*/
#define AUTO_REDO_WIN_MS  3000U    /* "上一次绕行结束到现在"小于这么久 ⇒ 算作"连续"*/

/* 毫米 → 编码器计数（与 odom 同口径）*/
#define AUTO_MM_PER_COUNT  (1000.0f / SPD_COUNTS_PER_MPS)

static uint8_t  s_on  = 0U;
static uint8_t  s_st  = 0U;   /* 0=守候 1=制动 2=转出 3=斜行A 4=转回 5=直行B 6=拐回线 7=斜行C 8=交回 */
static uint16_t s_thr = AUTO_THR_DEF_MM;
static float    s_v   = AUTO_DRIVE_V_DEF;    /* `A S <m/s>` */
static float    s_deg = AUTO_TURN_DEG_DEF;   /* `A D <deg>` */
static float    s_diag = AUTO_DIAG_MM_DEF;   /* `A E <mm>` 斜行段 */
static float    s_para = AUTO_PARA_MM_DEF;   /* `A F <mm>` 平行过障段 */
static uint8_t  s_hit = 0U;
static uint32_t s_t0  = 0U;
static float    s_dist_mm = 0.0f;   /* 当前直行段已走距离 */
static int8_t   s_dir = 1;          /* +1 往左绕 / −1 往右绕（`A X 1/0`）*/
static uint8_t  s_turn_seen = 0U;   /* 本段**真的**进过 turn_busy 吗（防"瞬时跳过转向"）*/
static uint8_t  s_redo = 0U;        /* 连续绕行次数 */
static uint8_t  s_redo_max = AUTO_REDO_MAX;   /* 🔴 2026-10-07：护栏次数运行时可调（`A R <n>`，0 = 关）*/
static uint32_t s_end_ms = 0U;      /* 上一次绕行结束的时刻 */
static uint32_t s_warn_ms = 0U;     /* 警告限频用 */

void auto_init(void)
{
  s_on = 0U; s_st = 0U; s_hit = 0U; s_dist_mm = 0.0f;
  s_dir = (AUTO_TURN_RIGHT != 0U) ? -1 : 1;
  s_turn_seen = 0U; s_redo = 0U; s_end_ms = 0U; s_warn_ms = 0U;
}

void auto_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (!s_on) {
    s_st = 0U; s_hit = 0U; s_turn_seen = 0U;
    speed_brake_hold(0);          /* 别把"制动模式"带出去 */
    turn_stop();
  }
}

uint8_t  auto_enabled(void)      { return s_on; }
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
void     auto_set_para_mm(float mm) { if (mm < 50.0f) mm = 50.0f;
                                      if (mm > 2000.0f) mm = 2000.0f;
                                      s_para = mm; }
float    auto_para_mm(void)         { return s_para; }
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
uint8_t  auto_avoid_active(void) { return (s_on && (s_st >= 1U) && (s_st <= 7U)) ? 1U : 0U; }

/* 🔴 ① 制动期间**只有本模块能写轮子目标**：巡线的 freeze 分支每 10 ms 也会写一次
 *   （写的是 auto_drive_mps() = 0），那会把 speed_brake_hold 的反向目标覆盖掉
 *   ⇒ 现象就是"制动看着没作用"。⇒ track.c 里见到这个为 1 就**别碰目标**、直接返回。*/
uint8_t  auto_owns_wheels(void)  { return (s_on && (s_st == 1U)) ? 1U : 0U; }

/* 🔴 **绕行期间的目标速度**（m/s）—— 巡线 freeze 分支只能用它。
 *   为什么：steer(10ms) 与 auto(20ms) 两个任务都会写轮子目标，谁后跑谁生效。
 *   原来 freeze 分支写的是 `s_base`（巡线速度 0.45）⇒ 绕行时车按巡线速度冲出去，
 *   ③⑤⑦ 的横移几何全乱（现场看着就是"转多了 / 冲出去了"）。*/
float    auto_drive_mps(void)
{
  if (!s_on) return 0.0f;
  if ((s_st == 3U) || (s_st == 5U) || (s_st == 7U)) return s_v;   /* 三个直行段 */
  return 0.0f;                                                     /* 守候/制动/转向/交回 */
}

const char *auto_state_name(void)
{
  if (!s_on)      return "关";
  if (s_st == 1U) return "制动";
  if (s_st == 2U) return "转出";
  if (s_st == 3U) return "斜行A";
  if (s_st == 4U) return "转回";
  if (s_st == 5U) return "直行B";
  if (s_st == 6U) return "拐回线";
  if (s_st == 7U) return "斜行C";
  if (s_st == 8U) return "交回";
  return "守候";
}

/* 直行段：按编码器里程闭环（走够 mm 就返回 1）*/
static uint8_t drive_done(int32_t al, int32_t ar, float want_mm)
{
  s_dist_mm += ((float)((al < 0 ? -al : al) + (ar < 0 ? -ar : ar)) * 0.5f)
               * AUTO_MM_PER_COUNT;
  return (s_dist_mm >= want_mm) ? 1U : 0U;
}

void auto_tick(void)
{
  uint32_t now = bsp_millis();
  uint16_t mm;
  int32_t  al, ar;

  if (!s_on) return;

  /* 自己那份编码器增量必须每拍取走（否则积压）*/
  al = enc_take(ENC_C_AUTO, 0);
  ar = enc_take(ENC_C_AUTO, 1);

  switch (s_st) {
    case 0U:   /* 守候：等障碍（多帧确认）*/
      if (((mm = tof_read_mm()) != TOF_MM_INVALID) && (mm < s_thr)) {
        if (s_hit < 255U) s_hit++;
        if (s_hit < AUTO_CONFIRM_N) break;

        /* 护栏：短时间内又绕 ⇒ "绕了也没用"（障碍太宽 / 两边都堵）。
         *   实测：左边柜子 + 右边电阻包时，车会在两条障碍之间无限来回绕。*/
        if ((uint32_t)(now - s_end_ms) < AUTO_REDO_WIN_MS) {
          if (s_redo < 255U) s_redo++;
        } else {
          s_redo = 1U;
        }
        if ((s_redo_max != 0U) && (s_redo > s_redo_max)) {
          printf("AUTO: 连续绕行 %u 次仍被堵 ⇒ 停车（障碍太宽或两边都堵）。要重开就发 A 1\r\n",
                 (unsigned)s_redo);
          auto_enable(0);                     /* 里面会 turn_stop()：停轮 + 关速度环 */
          break;
        }

        turn_stop();                          /* 清掉可能残留的转向 */
        speed_enable(1);                      /* 制动要速度环使能才出力 */
        s_st = 1U; s_t0 = now;
        printf("AUTO: 障碍 %u mm ⇒ ①制动（吃掉前冲）\r\n", (unsigned)mm);
      } else {
        s_hit = 0U;
      }
      break;

    case 1U:   /* ① 制动：反向出力把巡线的 0.45 m/s 前冲吃掉（P4 出线前制动同款）*/
      speed_brake_hold(1);
      {
        uint8_t stopped = (((fabsf(speed_actual(SPD_WHEEL_L)) < AUTO_BRAKE_DONE_CPS) &&
                            (fabsf(speed_actual(SPD_WHEEL_R)) < AUTO_BRAKE_DONE_CPS)) ? 1U : 0U);
        uint8_t t_out   = (((uint32_t)(now - s_t0) >= AUTO_BRAKE_MAX_MS) ? 1U : 0U);
        if (!stopped && !t_out) break;
        speed_brake_hold(0);
        speed_set_both(0.0f);
        printf("AUTO: ①制动完成（%lums）⇒ ②转出 %.0f°（往%s）\r\n",
               (unsigned long)(now - s_t0), (double)s_deg, (s_dir < 0) ? "右" : "左");
        /* `turn_to()` 返回 0 = **条件不满足、一个轮子都不会动**
         *   （IMU 没在线 / 没标定；标定每次烧录都会被清）。
         *   不看返回值就会"当它转完了"直接往前走 —— 那是上一轮撞飞的帮凶。*/
        if (!turn_to((float)s_dir * s_deg)) {
          if ((uint32_t)(now - s_warn_ms) >= 3000U) {
            s_warn_ms = now;
            printf("AUTO: **转向起不来**（IMU 未标定/离线）⇒ 不绕行！"
                   "先发 J C 标定，再 A 1\r\n");
          }
          s_hit = 0U; s_st = 0U;
          break;
        }
        s_turn_seen = 0U;
        s_st = 2U; s_t0 = now;
      }
      break;

    case 2U:   /* ② 转出：等 turn 落下（turn_tick 在 steer 任务里跑）*/
      if (turn_busy()) s_turn_seen = 1U;
      if (((s_turn_seen != 0U) && (turn_busy() == 0U)) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        if (s_turn_seen == 0U) {              /* 转向一直没起来 ⇒ 别硬往前走 */
          turn_stop();
          s_st = 0U; s_hit = 0U;
          printf("AUTO: ②转向没能启动（超时）⇒ 回到守候（检查 J C 标定）\r\n");
          break;
        }
        turn_stop();
        speed_enable(1);
        s_dist_mm = 0.0f;
        s_st = 3U; s_t0 = now;
        printf("AUTO: ③斜行A %.0f mm（%.2f m/s，横移 %.0f mm）\r\n",
               (double)s_diag, (double)s_v, (double)(s_diag * fabsf(sinf(s_deg * 0.0174533f))));
        speed_set_both(s_v * SPD_COUNTS_PER_MPS);
      }
      break;

    case 3U:   /* ③ 斜行A：撇出去（横移 = 斜行 × sinθ）*/
      if (drive_done(al, ar, s_diag) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        printf("AUTO: ③斜行A 完成（走了 %.0f mm）⇒ ④转回 %.0f°\r\n",
               (double)s_dist_mm, (double)s_deg);
        turn_stop();
        if (!turn_to(-(float)s_dir * s_deg)) {   /* ④ 转回，与赛道平行 */
          printf("AUTO: ④转回起不来（IMU 未标定）⇒ 直接交回巡线\r\n");
          s_end_ms = now; s_hit = 0U; s_dist_mm = 0.0f; s_st = 8U; s_t0 = now;
          break;
        }
        s_turn_seen = 0U;
        s_st = 4U; s_t0 = now;
      }
      break;

    case 4U:   /* ④ 转回（车头回正、与赛道平行，此时横向已经挪开）*/
      if (turn_busy()) s_turn_seen = 1U;
      if (((s_turn_seen != 0U) && (turn_busy() == 0U)) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        if (s_turn_seen == 0U) {
          turn_stop();
          s_end_ms = now; s_hit = 0U; s_st = 8U; s_t0 = now;
          printf("AUTO: ④转向没能启动 ⇒ 直接交回巡线\r\n");
          break;
        }
        turn_stop();
        speed_enable(1);
        s_dist_mm = 0.0f;
        s_st = 5U; s_t0 = now;
        printf("AUTO: ⑤直行B %.0f mm（整车过障）\r\n", (double)s_para);
        speed_set_both(s_v * SPD_COUNTS_PER_MPS);
      }
      break;

    case 5U:   /* ⑤ 直行B：平行走过障碍（车尾也要过完）*/
      if (drive_done(al, ar, s_para) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        printf("AUTO: ⑤直行B 完成（走了 %.0f mm）⇒ ⑥拐回线 %.0f°\r\n",
               (double)s_dist_mm, (double)s_deg);
        turn_stop();
        if (!turn_to(-(float)s_dir * s_deg)) {   /* ⑥ 拐回线（朝原来的线转过去）*/
          printf("AUTO: ⑥拐回线起不来（IMU 未标定）⇒ 直接交回巡线\r\n");
          s_end_ms = now; s_hit = 0U; s_dist_mm = 0.0f; s_st = 8U; s_t0 = now;
          break;
        }
        s_turn_seen = 0U;
        s_st = 6U; s_t0 = now;
      }
      break;

    case 6U:   /* ⑥ 拐回线 */
      if (turn_busy()) s_turn_seen = 1U;
      if (((s_turn_seen != 0U) && (turn_busy() == 0U)) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        if (s_turn_seen == 0U) {
          turn_stop();
          s_end_ms = now; s_hit = 0U; s_st = 8U; s_t0 = now;
          printf("AUTO: ⑥转向没能启动 ⇒ 直接交回巡线\r\n");
          break;
        }
        turn_stop();
        speed_enable(1);
        s_dist_mm = 0.0f;
        s_st = 7U; s_t0 = now;
        printf("AUTO: ⑦斜行C %.0f mm（横移回来、回到线上）\r\n", (double)s_diag);
        speed_set_both(s_v * SPD_COUNTS_PER_MPS);
      }
      break;

    case 7U:   /* ⑦ 斜行C：横移回原来的线上 */
      if (drive_done(al, ar, s_diag) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        printf("AUTO: ⑧交回巡线（斜行C 走了 %.0f mm）\r\n", (double)s_dist_mm);
        s_end_ms = now; s_hit = 0U; s_dist_mm = 0.0f; s_st = 8U; s_t0 = now;
      }
      break;

    case 8U:   /* ⑧ 交回巡线：静默 AUTO_HANDOFF_MS 后回守候 */
      if ((uint32_t)(now - s_t0) >= AUTO_HANDOFF_MS) s_st = 0U;
      break;

    default:
      s_st = 0U;
      break;
  }
}
