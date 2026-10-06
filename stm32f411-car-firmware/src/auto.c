/**
 * @file    auto.c
 * @brief   避障：**五段绕行**，全程用**物理量闭环**（角度靠陀螺、位移靠里程）
 *
 *  🔴🔴 2026-10-06 晚重写（两轮用户点破）：
 *    ① 原来的"180° 掉头状态机"**已删** —— 闭环赛道掉头 = 往回跑、跑不完一圈；
 *       两侧有障碍时还会在两条障碍之间无限来回转（实测：柜子 + 电阻包）。
 *    ② 中间的"横向避让量 + 按时间锁 N 毫秒"也被否掉，用户理由完全正确：
 *       **"不是有角度环和速度环（测行进了多少）吗？这俩套入、算一下不就行了？"**
 *       —— 按时间就是瞎猜（电压一变、同样 800 ms 转出的角度就不一样）。
 *    ③ 用户还点出**路线少了一段**：转回来之后必须**再往前走一段**才算真的绕过障碍
 *       （只转两次 = 贴着障碍掉个头，障碍还在车头前面）。
 *
 *  绕行五段（用户要的："绕过去、继续沿黑线跑"）：
 *      守候 ─障碍(连续3帧)─> ①转出 30° ─到位─> ②直行 250mm ─走够─>
 *           ③转回 30° ─到位─> ④直行 250mm ─走够─> ⑤交回巡线 ─> 守候
 *
 *  · ①~④ 期间本模块独占控制（巡线横向控制被冻结，见 `track.c` 的 freeze 分支），
 *    但**丢线检测不冻结**（踩过坑：连丢线保护一起冻结 ⇒ 绕完离线一路直行回不来）。
 *  · ⑤ 之后完全交回巡线，车自己回到黑线上。
 */
#include "auto.h"
#include "bsp.h"
#include "encoder.h"
#include "speed.h"
#include "tof.h"
#include "turn.h"
#include <stdio.h>
#include <stdlib.h>

/* ---------------------------------------------------------------- 参数（全是物理量）*/
#define AUTO_THR_DEF_MM   400U     /* 障碍阈值（实测有效量程 ≥800 mm，取 400 留余量）*/
#define AUTO_TURN_DEG     30.0f    /* 🔴 ① / ③ 的转角（度）。`turn_to` 约定：**正 = 左转**。
                                    *   往右绕 ⇒ ① 用 −30°、③ 用 +30°（转回原朝向）。*/
#define AUTO_TURN_RIGHT   1U       /* 1 = 往右绕（那天左边是柜子）；0 = 往左绕 */
#define AUTO_DRIVE_MM     250.0f   /* 🔴 ② / ④ 的直行距离（mm）。② 走到障碍旁边；
                                    *   ④ **走过障碍**（用户点破：少了这段就等于没绕过去）。
                                    *   250 mm 对"5 cm 宽的电阻包"余量充足。*/
#define AUTO_CONFIRM_N    3U       /* 连续 N 帧 < 阈值才认"有障碍"（滤 TOF 偶发无效）*/
#define AUTO_PHASE_MAX_MS 6000U    /* 每段的兜底超时（转到/走到就提前结束）*/
#define AUTO_DRIVE_V      0.15f    /* ② / ④ 的直行速度（m/s），可用 `A S` 改*/

/* 毫米 → 编码器计数（与 odom 同口径）*/
#define AUTO_MM_PER_COUNT  (1000.0f / SPD_COUNTS_PER_MPS)

static uint8_t  s_on  = 0U;
static uint8_t  s_st  = 0U;   /* 0=守候 1=转出 2=直行A 3=转回 4=直行B 5=交回 */
static uint16_t s_thr = AUTO_THR_DEF_MM;
static float    s_v   = AUTO_DRIVE_V;
static uint8_t  s_hit = 0U;
static uint32_t s_t0  = 0U;
static float    s_dist_mm = 0.0f;   /* 当前直行段已走距离 */
static int8_t   s_dir = 1;          /* +1 往左绕 / −1 往右绕 */

void auto_init(void)
{
  s_on = 0U; s_st = 0U; s_hit = 0U; s_dist_mm = 0.0f;
  s_dir = (AUTO_TURN_RIGHT != 0U) ? -1 : 1;
}

void auto_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (!s_on) { s_st = 0U; s_hit = 0U; turn_stop(); }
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

/* 兼容旧接口：横向避让量（本版不用了，绕行改成"转向+直行"五段）⇒ 恒 0 */
float    auto_avoid_offset(void) { return 0.0f; }
/* 🔴 巡线环要不要**冻结横向控制**：①~④ 四段要，⑤ 交回巡线。
 *   ⚠️ 丢线检测**绝不冻结**（踩过坑：冻结了 ⇒ 绕完离线一路直行回不来）。*/
uint8_t  auto_avoid_active(void) { return (s_on && (s_st >= 1U) && (s_st <= 4U)) ? 1U : 0U; }

const char *auto_state_name(void)
{
  if (!s_on)      return "关";
  if (s_st == 1U) return "转出";
  if (s_st == 2U) return "直行A";
  if (s_st == 3U) return "转回";
  if (s_st == 4U) return "直行B";
  if (s_st == 5U) return "交回";
  return "守候";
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
        if (s_hit >= AUTO_CONFIRM_N) {
          turn_stop();                                 /* 清掉可能残留的转向 */
          turn_to((float)s_dir * AUTO_TURN_DEG);        /* ① 陀螺闭环转出去 */
          s_st = 1U; s_t0 = now;
        }
      } else {
        s_hit = 0U;
      }
      break;

    case 1U:   /* ① 转出：等 turn 落下 */
      if (!turn_busy() || (uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS) {
        turn_stop();
        speed_enable(1);
        speed_set_both(s_v * SPD_COUNTS_PER_MPS);       /* ② 直行A */
        s_dist_mm = 0.0f;
        s_st = 2U; s_t0 = now;
      }
      break;

    case 2U:   /* ② 直行A：按里程闭环，走够 AUTO_DRIVE_MM */
      s_dist_mm += ((float)((al < 0 ? -al : al) + (ar < 0 ? -ar : ar)) * 0.5f)
                   * AUTO_MM_PER_COUNT;
      if ((s_dist_mm >= AUTO_DRIVE_MM) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        turn_stop();
        turn_to(-(float)s_dir * AUTO_TURN_DEG);         /* ③ 转回原朝向 */
        s_st = 3U; s_t0 = now;
      }
      break;

    case 3U:   /* ③ 转回 */
      if (!turn_busy() || (uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS) {
        turn_stop();
        speed_enable(1);
        speed_set_both(s_v * SPD_COUNTS_PER_MPS);       /* ④ 直行B：走过障碍 */
        s_dist_mm = 0.0f;
        s_st = 4U; s_t0 = now;
      }
      break;

    case 4U:   /* ④ 直行B：走过障碍（用户点破加的这一段）*/
      s_dist_mm += ((float)((al < 0 ? -al : al) + (ar < 0 ? -ar : ar)) * 0.5f)
                   * AUTO_MM_PER_COUNT;
      if ((s_dist_mm >= AUTO_DRIVE_MM) ||
          ((uint32_t)(now - s_t0) >= AUTO_PHASE_MAX_MS)) {
        s_st = 5U; s_t0 = now; s_hit = 0U;              /* ⑤ 交回巡线 */
      }
      break;

    case 5U:   /* ⑤ 交回巡线：稳定 300 ms 后回守候 */
      if ((uint32_t)(now - s_t0) >= 300U) s_st = 0U;
      break;

    default:
      s_st = 0U;
      break;
  }
}
