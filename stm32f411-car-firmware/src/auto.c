/**
 * @file    auto.c
 * @brief   避障（"绕过去、继续沿黑线跑"）—— **横向避让**，不接管整车
 *
 *  🔴🔴 2026-10-06 晚重写（用户决定）：**删掉原来的"180° 掉头状态机"**。
 *    为什么删（用户点破）：
 *      · 原设计是"看到障碍 ⇒ 停 ⇒ 后退 ⇒ 原地转 180° ⇒ 再前进"，
 *        理由是"背对障碍、前面没路了"；
 *      · 但**本赛道是闭环** ⇒ 转 180° = **掉头往回跑**，永远跑不完一圈；
 *      · 而且实测在"柜子 + 电阻包"两侧都有障碍的环境里，它会在两条障碍之间
 *        **无限来回转**（左转到柜子→后退→右转到电阻包→后退→…）。用户原话：
 *        "左侧是柜子，它转到柜子就回退，然后又转到电阻包回退，重复了"。
 *
 *  ✅ 新设计（用户明确要的："绕过去继续沿黑线跑"）：
 *     **避障不接管车，只给巡线加一个"横向偏移"**：
 *        左轮 = 基础 + 转向 + 避让
 *        右轮 = 基础 − 转向 − 避让      （避让量由本模块提供）
 *    · 巡线**一直在跑** ⇒ 不会脱线，也就绕过了 P4/黑缝那一堆坑；
 *    · 方向不变 ⇒ 始终沿赛道继续，**不掉头**；
 *    · 障碍消失 ⇒ 避让量渐进回 0 ⇒ 车自己回到黑线上。
 *
 *  状态机（三态，比原来简单得多）：
 *      IDLE ──TOF<阈值(连续N帧)──> AVOID ──TOF>阈值(连续N帧)──> RELEASE ──> IDLE
 *      · AVOID  ：避让量按斜率升到满（往"上次成功的方向"，第一次默认左）
 *      · RELEASE：避让量按斜率回 0（不突变，避免画龙）
 *      · 超时保护：避让超过 AUTO_AVOID_MAX_MS 还是有障碍 ⇒ 停车（不再瞎蹭）
 */
#include "auto.h"
#include "bsp.h"
#include "encoder.h"
#include "speed.h"
#include "tof.h"
#include <stdio.h>

/* ---------------------------------------------------------------- 参数 */
#define AUTO_AVOID_DEF_MM   400U     /* 避障阈值：实测有效量程 ≥80 cm（室内灯下），
                                      * 取 400 mm 留余量（0.2 m/s 时 = 2.0 s 反应时间）。*/
#define AUTO_AVOID_MPS      0.13f    /* 🔴 避让量幅度（m/s）—— **要够大**：
                                      *   上一版给 0.10 ~ 等于限幅的 74%，车 0.6 m 内只横移 6 cm，
                                      *   绕不开 5 cm 的目标（实测："直接给电阻包撞飞了"）。
                                      *   现在 0.13 ≈ 限幅（0.9×base，0.15 档 = 0.135）⇒ 打满舵。*/
#define AUTO_LOCK_MS        400U     /* 🔴 **绕行锁定时间**：进入避让后，转向量**保持打满**
                                      *   400 ms 且**不看 TOF**（否则一帧 `--` 就收舵，
                                      *   车又贴回线上、直接撞上去 —— 上一版就是这么失败的）。*/
#define AUTO_AVOID_SLEW     1.20f    /* 避让量变化斜率（m/s²）：0→0.13 用 ~0.11 s（快，但不算突变）。*/
#define AUTO_CONFIRM_N      3U       /* 多帧确认：连续 3 帧 < 阈值才算"有障碍"（滤 TOF 的偶发无效）。*/
#define AUTO_AVOID_MAX_MS   3000U    /* 硬超时：连做 3 秒都没过去 ⇒ 停车（防无限蹭）。*/

static uint8_t  s_on  = 0U;      /* 避障总开关（`A 1` / `A 0`）*/
static uint8_t  s_st  = 0U;      /* 0=IDLE 1=AVOID 2=RELEASE */
static uint16_t s_thr = AUTO_AVOID_DEF_MM;
static float    s_v   = 0.30f;   /* 巡航速度（本模块不再自己开车，只为兼容 `A S` 保存）*/
static float    s_off = 0.0f;    /* 当前避让量（m/s，带符号：正 = 往左让）*/
static int8_t   s_dir = 1;       /* 避让方向：+1 左 / −1 右（记住"上次成功的"）*/
static uint8_t  s_hit = 0U;      /* 连续"看到障碍"帧数 */
static uint8_t  s_clr = 0U;      /* 连续"没障碍"帧数 */
static uint32_t s_t0  = 0U;      /* 进入 AVOID 的时刻（锁定窗口用）*/
static uint32_t s_t1  = 0U;      /* 本轮避让的起点（硬超时用，不被 RELEASE 重置）*/
static uint32_t s_last = 0U;     /* 上一拍的时刻（算 dt 用斜率）*/

void auto_init(void)
{
  s_on = 0U; s_st = 0U; s_off = 0.0f; s_dir = 1; s_hit = 0U; s_clr = 0U;
}

void auto_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (!s_on) {
    s_st = 0U; s_off = 0.0f; s_hit = 0U; s_clr = 0U;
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

/* 给巡线环读的"避让量"（m/s，带符号）。没开避障 ⇒ 恒 0 ⇒ 巡线行为完全不变。*/
float    auto_avoid_offset(void) { return s_on ? s_off : 0.0f; }

const char *auto_state_name(void)
{
  if (!s_on)       return "关";
  if (s_st == 1U)  return "避让";
  if (s_st == 2U)  return "回线";
  return "守候";
}

void auto_tick(void)
{
  uint32_t now = bsp_millis();
  uint16_t mm;
  float    step;

  if (!s_on) { s_off = 0.0f; return; }

  /* 编码器增量在本模块不再需要（不接管车了），但必须**取走**否则会积压。
   * ⚠️ 原来这是给"按里程转 180°"用的 —— 那套已删。*/
  (void)enc_take(ENC_C_AUTO, 0);
  (void)enc_take(ENC_C_AUTO, 1);

  mm  = tof_read_mm();
  {
    uint32_t d = (uint32_t)(now - s_last);
    float    dt;
    if (s_last == 0U || d > 200U) d = 20U;      /* 第一拍/异常间隔 ⇒ 按 20 ms 算 */
    s_last = now;
    dt = (float)d * 0.001f;
    step = AUTO_AVOID_SLEW * dt;                /* 每拍最多变这么多（渐变，不突变）*/
    if (step <= 0.0f) step = 0.001f;
  }

  switch (s_st) {
    case 0U:   /* IDLE：守候，等障碍出现（多帧确认）*/
      s_off = 0.0f;
      if ((mm != TOF_MM_INVALID) && (mm < s_thr)) {
        if (s_hit < 255U) s_hit++;
        if (s_hit >= AUTO_CONFIRM_N) {
          /* 🔴 进入避让：**转向量打满、锁 400 ms、期间不看 TOF**（见 AUTO_LOCK_MS 的说明）。
           *   方向先固定"往右"（今天实测左边是柜子）—— 以后可用 `A D` 改。*/
          s_st  = 1U;
          s_t0  = now;
          s_t1  = now;        /* 硬超时从"进入避让"算起（不能被 RELEASE 重置）*/
          s_clr = 0U;
        }
      } else {
        s_hit = 0U;
      }
      break;

    case 1U:   /* AVOID：打满舵 + 保持（锁定窗口），不看 TOF */
      if (s_off < AUTO_AVOID_MPS) {
        s_off += step;
        if (s_off > AUTO_AVOID_MPS) s_off = AUTO_AVOID_MPS;
      }
      if ((uint32_t)(now - s_t0) >= AUTO_LOCK_MS) {
        s_st  = 2U;          /* 锁定结束 ⇒ 进 RELEASE：收舵、让巡线把车拉回线 */
        s_clr = 0U;
        s_t0  = now;
      }
      /* 硬超时：连做 3 秒还没过去 ⇒ 停车（不再瞎蹭）*/
      if ((uint32_t)(now - s_t1) >= AUTO_AVOID_MAX_MS) {
        speed_set_both(0.0f);
        s_off = 0.0f;
        s_st  = 0U;
        s_hit = 0U;
        printf("AUTO: 避让 %u ms 仍未通过 ⇒ 停车\r\n", (unsigned)AUTO_AVOID_MAX_MS);
      }
      break;

    case 2U:   /* RELEASE：避让量渐变回 0（不打突舵）；若又看到障碍则再避一次 */
      if (s_off > step)       s_off -= step;
      else if (s_off < -step) s_off += step;
      else { s_off = 0.0f; s_st = 0U; s_hit = 0U; }
      if ((mm != TOF_MM_INVALID) && (mm < s_thr)) {
        if (s_hit < 255U) s_hit++;
        if (s_hit >= AUTO_CONFIRM_N) { s_st = 1U; s_t0 = now; s_clr = 0U; }
      } else {
        s_hit = 0U;
      }
      break;

    default:
      s_st = 0U;
      break;
  }
}
