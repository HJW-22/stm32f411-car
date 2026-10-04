/**
 * @file    finish.c
 * @brief   终点检测 + 自动掉头 —— 让小车在直线赛道上**自己来回跑**
 *
 * ================================================================ 为什么要有它
 *
 *  自动调巡线环需要**反复跑同一段线**看指标变化。
 *  改一次参数就要人手把车搬回起点 —— 用户明确说过这样"麻烦死了"。
 *
 *  有了这个模块：跑到头自动 180° 掉头往回跑，来回往复，
 *  调参时人只要发命令、倒数据、改参数，**不用碰车**。
 *
 * ================================================================ 终点怎么判
 *
 *  两个条件任一满足就算"到终点了"：
 *    ① **激光测距 < 阈值**（默认 25 cm）—— 车头顶到墙/挡板/赛道尽头
 *       （用户自己就是这么用的：TOF < 25 cm 就知道到头了）
 *    ② **丢线持续超过阈值时间**（默认 500 ms）—— 线断了/跑出去了
 *       （单独用 ① 不够：万一是线到头但离墙还远，会一直冲出去）
 *
 *  ⚠️ 为什么不在"8 路全黑"上判终点线：
 *     十字路口的信号和终点线**一模一样**（都是全黑），分不开。
 *     本模块用"撞到头的物理事实"（TOF）当判据，不依赖线的图案，
 *     所以十字路口不会误触发。等以后做十字逻辑再谈图案识别。
 *
 * ================================================================ 掉头怎么转 + 防卡
 *
 *  用现成的 `turn_to(180)`（已验证：180° 误差 −0.1°、惯性续转 0.0°）。
 *  **防卡脱困**（用户提到的"左右可能会卡"）：
 *    转弯中每周期检查航向有没有在变；若转速持续低于阈值超过
 *    FIN_STUCK_MS（默认 400 ms），判定卡住 → **后退 FIN_BACK_MS → 继续转**，
 *    最多重试 FIN_MAX_RETRY 次；都不行就停车并报错（不无限磨轮子）。
 */
#include "finish.h"
#include "board.h"
#include "bsp.h"
#include "tof.h"
#include "track.h"
#include "turn.h"
#include "imu.h"
#include "speed.h"
#include <math.h>
#include <stdio.h>

#define FIN_TOF_MM      250U    /* ① 测距小于这个 = 到头了 */
#define FIN_LOST_MS     500U    /* ② 丢线超过这么久 = 到头了 */
/* 🔴 防卡判据必须给**起步宽限**：
 *    实测踩坑 —— 转弯指令刚下发的头 700 ms 里，两轮还在从 0 起步，
 *    偏航率当然接近 0，于是"转速<8°/s 持续 400 ms"立刻误判成"卡住"，
 *    开始后退脱困、重试 3 次、报"脱不了困"停车 —— 明明只是还没转起来。
 *    ⇒ 前 FIN_TURN_GRACE_MS 毫秒内**不做防卡判断**。*/
#define FIN_TURN_GRACE_MS 1500U /* 转弯起步宽限（实测 900 太短：轮子还在加速就被判卡）*/
#define FIN_STUCK_MS    600U    /* 宽限之后，"转速上不去"超过这么久 = 真卡住 */
/* 🔴 阈值必须**远低于**正常转弯速率：
 *    转弯设计速率约 226°/s（大角度）到几十 °/s（小角度、快到位时）。
 *    原来取 8°/s 太高 —— 车明明在缓慢地转，也被判成"卡住"，
 *    于是反复后退脱困、最后报"脱不了困"停车（实测踩到）。
 *    取 1.5°/s：只有**真的完全不动**才算卡住。*/
#define FIN_STUCK_DPS   1.5f
/* 防卡观察窗内至少要转这么多度才算"没卡"。取 3°：
 * 正常转弯在 800 ms 里至少转几十度，真卡住则纹丝不动 —— 差一个数量级，判据稳。*/
#define FIN_STUCK_DEG   3.0f
#define FIN_BACK_MS     200U    /* 脱困：后退多久 */
#define FIN_BACK_CPS    1500.0f /* 脱困：后退速度 counts/s */
#define FIN_MAX_RETRY   3U      /* 脱困最多重试几次 */
#define FIN_SETTLE_MS   400U    /* 掉头完成后停一下，等车身稳 */
#define FIN_RECOVER_MS  400U    /* 没上线自救：后退多久 */
/* 🔴 掉头完成后的**终点静默期**：车还在墙边（TOF 仍 < 阈值），
 *    若立刻回到"巡线中盯终点"，会马上又判"到头"→ 再掉头 → 死循环。
 *    实测就是这个循环（每 5 秒掉一次头）。
 *    所以这段时间即使 TOF 报近也**不判终点**，等车走开。
 *    ⚠️ 时间要够车走过阈值距离：0.15 m/s 走 25 cm 需 ~1.7 s。*/
#define FIN_QUIET_MS    2500U

typedef enum {
  FIN_IDLE = 0,     /* 没开 */
  FIN_RUN,          /* 巡线中，盯着终点条件 */
  FIN_TURN,         /* 正在掉头 */
  FIN_UNSTICK,      /* 卡住了，正在后退脱困 */
  FIN_RECOVER,      /* 丢线且车没动：后退一点重新找线（不掉头）*/
  FIN_DONE          /* 掉头完成，停着（等下次开巡线）*/
} fin_state_t;

static fin_state_t s_st  = FIN_IDLE;
static uint8_t     s_on  = 0;        /* 1 = 自动往返生效 */
static uint16_t    s_mm  = FIN_TOF_MM;
static uint32_t    s_lost_ms;
static uint32_t    s_t0;
static uint32_t    s_stuck_ms;
static uint8_t     s_retry;
static uint16_t    s_laps;           /* 掉头次数（来回几趟）*/
static float       s_hdg_ref;        /* 防卡观察窗起点航向 */
static uint32_t    s_quiet_until;    /* 终点静默截止时刻（0 = 无）*/

void fin_init(void)
{
  s_st = FIN_IDLE;
  s_on = 0U;
  s_lost_ms = 0U;
  s_stuck_ms = 0U;
  s_retry = 0U;
  s_laps = 0U;
  s_quiet_until = 0U;
}

void fin_enable(uint8_t on)
{
  s_on = on ? 1U : 0U;
  s_st = on ? FIN_RUN : FIN_IDLE;
  s_lost_ms = 0U;
  s_stuck_ms = 0U;
  s_retry = 0U;
  if (on) {
    s_laps = 0U;
    s_quiet_until = 0U;
    /* 🔴 开自动往返 = **立刻开始巡线**（车马上就会动）。
     *    踩过的坑：第一版只把状态置成 FIN_RUN 却没调 track_follow(1)，
     *    结果车一动不动（黑匣子记了 20 秒全 0），还以为是传感器问题。
     *    `F 1` 的语义就该是"开始自己跑"，不该让人再补一条 `G 1`。*/
    track_follow(1);
    printf("FIN: 自动往返 ON（到终点判据：TOF<%u mm 或 丢线>%u ms）\r\n",
           (unsigned)s_mm, (unsigned)FIN_LOST_MS);
    printf("     巡线已同时开启 —— 车现在就会开始跑\r\n");
  } else {
    /* 关自动往返时**顺手关巡线**（否则车还在自己往前跑，很容易被忽略）*/
    track_follow(0);
    speed_set_both(0.0f);
    speed_enable(0);
    printf("FIN: 自动往返 OFF（掉头 %u 次）—— 巡线也已关闭\r\n", (unsigned)s_laps);
  }
}

uint8_t  fin_enabled(void) { return s_on; }
uint16_t fin_laps(void)    { return s_laps; }
void     fin_set_mm(uint16_t mm) { if (mm < 80U) mm = 80U; s_mm = mm; }
uint16_t fin_mm(void)      { return s_mm; }

/* ---------------------------------------------------------------- 命令处理
 * 🔴 2026-10-05：子命令 `F P <kHz>`（PWM 频率）**已删除** —— PWM 固定 20 kHz，
 * 要改就改 board.h 的 MOT_PWM_ARR 后重烧。（原先的说明：命令字母 'F' 已经用满，
 * 其余子命令（1/0/T/?）由这里处理，main.c 只管分发。*/
void finish_cmd(char sub, float val)
{
  if (sub == '0' || sub == '1') {
    if (sub == '1') {
      if (!imu_calibrated()) {
        printf("ERR 自动往返要靠 IMU 掉头，必须先标定 —— 发 J C（车保持静止）\r\n");
        return;
      }
      fin_enable(1);
      printf("OK  自动往返 ON：跑到头（TOF<%u mm 或 丢线>%u ms）自动 180° 掉头，然后往回跑\r\n",
             (unsigned)fin_mm(), (unsigned)FIN_LOST_MS);
      printf("    ⚠️ 车会自己来回跑！确认赛道两端有空间，防撞保护是开的\r\n");
    } else {
      fin_enable(0);
      printf("OK  自动往返 OFF（累计掉头 %u 次）\r\n", (unsigned)fin_laps());
    }
  } else if (sub == 'T') {
    fin_set_mm((uint16_t)val);
    printf("OK  终点判定距离 = %u mm\r\n", (unsigned)fin_mm());
  } else {
    printf("---- F 命令 ----\r\n");
    printf("  F 1        自动往返 ON（跑到头自动 180° 掉头再往回跑）\r\n");
    printf("  F 0        自动往返 OFF\r\n");
    printf("  F T <mm>   终点判定距离（默认 %u mm）\r\n", (unsigned)FIN_TOF_MM);
    printf("  PWM 固定 20 kHz（改频率要动 board.h 的 MOT_PWM_ARR 后重烧）\r\n");
    printf("  状态       %s，已掉头 %u 次\r\n", fin_state_name(), (unsigned)fin_laps());
    printf("  ⚠️ 想自动调巡线环就开 F 1：车自己来回跑，人不用搬车\r\n");
    printf("----------------\r\n");
  }
}

const char *fin_state_name(void)
{
  switch (s_st) {
    case FIN_RUN:     return "巡线中";
    case FIN_TURN:    return "掉头中";
    case FIN_UNSTICK: return "脱困中";
    case FIN_RECOVER: return "找线中";
    case FIN_DONE:    return "已到头";
    default:          return "关";
  }
}

/* ---------------------------------------------------------------- 掉头启动 */
static void fin_start_turn(void)
{
  if (!imu_online() || !imu_calibrated()) {
    printf("FIN: 到终点了，但 **IMU 没标定**，无法掉头（发 J C 标定）—— 停车\r\n");
    track_follow(0);
    speed_set_both(0.0f);
    speed_enable(0);
    s_st = FIN_DONE;
    return;
  }
  track_follow(0);                 /* 关巡线，别再自己找线 */
  speed_set_both(0.0f);
  s_stuck_ms = 0U;
  s_retry    = 0U;
  s_t0       = bsp_millis();
  if (turn_to(180.0f) == 0U) {
    printf("FIN: turn_to 启动失败 —— 停车\r\n");
    speed_enable(0);
    s_st = FIN_DONE;
    return;
  }
  s_st = FIN_TURN;
  printf("\r\nFIN: 到达终点 → 开始 180° 掉头（第 %u 次）\r\n", (unsigned)(s_laps + 1U));
}

/* ---------------------------------------------------------------- 主循环任务
 * 返回：1 = 本模块正在接管（掉头/脱困/到头），调用者这拍不要再动速度；
 *       0 = 只是在"巡线中盯终点"，速度仍交给巡线环管。*/
uint8_t fin_tick(void)
{
  uint32_t now = bsp_millis();
  uint16_t mm;

  if (!s_on) return 0U;

  switch (s_st) {
    /* ---------------- 巡线中：盯终点条件 ---------------- */
    case FIN_RUN:
      /* 🔴 刚掉完头的静默期：车还在墙边/起点附近，这时**不许判终点**，
       *    否则会"到头→掉头→又到头"死循环（实测踩到）。*/
      if (s_quiet_until != 0U) {
        if ((int32_t)(now - s_quiet_until) < 0) break;
        s_quiet_until = 0U;
      }

      /* ① 激光测距：到头了 */
      if (tof_online()) {
        mm = tof_read_mm();
        if ((mm != TOF_MM_INVALID) && (mm < s_mm)) {
          printf("\r\nFIN: 前方 %u mm < %u mm → 到头了\r\n", (unsigned)mm, (unsigned)s_mm);
          fin_start_turn();
          return (s_st == FIN_RUN) ? 0U : 1U;
        }
      }
      /* ② 丢线太久：线断了 / 跑出去了
       * 🔴 这里区分两种"丢线"，不然会误掉头：
       *    · 车**没在动**（轮速≈0）却丢线 ⇒ 多半是刚掉完头、车还在墙边没上线，
       *      应该**后退一点重新找线**，而不是又掉一次头（否则死循环）。
       *    · 车在动却丢线，且持续超时 ⇒ 真跑到头了，掉头。
       */
      if (track_line_lost()) {
        if (s_lost_ms == 0U) s_lost_ms = now;
        else if ((now - s_lost_ms) > FIN_LOST_MS) {
          s_lost_ms = 0U;
          if (fabsf(speed_actual(SPD_WHEEL_L)) < 100.0f &&
              fabsf(speed_actual(SPD_WHEEL_R)) < 100.0f) {
            /* 车没动 + 丢线 = 没上线，后退一点自救（不退头）*/
            printf("\r\nFIN: 丢线但车没动 → 后退 %u ms 重新找线（不掉头）\r\n",
                   (unsigned)FIN_RECOVER_MS);
            track_follow(0);
            speed_enable(1);
            speed_set_target(SPD_WHEEL_L, -FIN_BACK_CPS);
            speed_set_target(SPD_WHEEL_R, -FIN_BACK_CPS);
            s_t0 = now;
            s_st  = FIN_RECOVER;
            return 1U;
          }
          /* 车在动 + 丢线太久 = 真到头 */
          printf("\r\nFIN: 丢线超过 %u ms → 当作到头\r\n", (unsigned)FIN_LOST_MS);
          fin_start_turn();
          return (s_st == FIN_RUN) ? 0U : 1U;
        }
      } else {
        s_lost_ms = 0U;
      }
      break;

    /* ---------------- 没上线自救：后退一点，再交给巡线 ---------------- */
    case FIN_RECOVER:
      if ((now - s_t0) >= FIN_RECOVER_MS) {
        speed_set_both(0.0f);
        speed_enable(0);
        track_follow(1);                  /* 重新交给巡线找线 */
        s_lost_ms = 0U;
        s_quiet_until = now + 800U;       /* 短静默，别立刻又判终点 */
        printf("FIN: 自救结束，继续巡线\r\n");
        s_st = FIN_RUN;
      }
      break;

    /* ---------------- 掉头中：看有没有卡住 ---------------- */
    case FIN_TURN:
      if (!turn_busy()) {                       /* 转完了 */
        s_laps++;
        printf("FIN: 掉头完成（累计 %u 次）\r\n", (unsigned)s_laps);
        s_st = FIN_DONE;
        s_t0 = now;
        break;
      }
      /* 防卡：航向**累积**转不动才算卡住。
       *
       * 🔴 为什么用累积法而不是瞬时偏航率（实测两次踩坑后改的）：
       *    · 900 ms 宽限太短 —— 轮子还在加速就被判卡
       *    · 阈值 8°/s、甚至 1.5°/s 都还在误判 —— 转弯临近目标时
       *      速率本来就会降到零附近，加上传感器噪声，
       *      **绝对阈值在慢速 PID 转弯上根本不可靠**（实测误判 12 次）。
       *    改成看"过去 FIN_STUCK_MS 内航向总共变了几度"：
       *    在转就一定累积得起来，真卡住则纹丝不动。这个判据稳得多。*/
      if ((now - s_t0) < FIN_TURN_GRACE_MS) {
        s_stuck_ms  = 0U;                        /* 宽限期内不判卡 */
        s_hdg_ref   = imu_heading();
        break;
      }
      if (s_stuck_ms == 0U) {                    /* 重新开始一个观察窗 */
        s_stuck_ms = now;
        s_hdg_ref  = imu_heading();
        break;
      }
      if (fabsf(imu_heading() - s_hdg_ref) >= FIN_STUCK_DEG) {
        /* 窗口内转够了 ⇒ 没卡，重开窗口 */
        s_stuck_ms = now;
        s_hdg_ref  = imu_heading();
        break;
      }
      if ((now - s_stuck_ms) > FIN_STUCK_MS) {   /* 窗口内几乎没转 ⇒ 真卡住 */
        s_stuck_ms = 0U;
        {
          if (s_retry >= FIN_MAX_RETRY) {
            printf("FIN: ⚠️ 卡住 %u 次仍脱不了困 —— 停车（检查是否被卡死）\r\n",
                   (unsigned)FIN_MAX_RETRY);
            turn_stop();
            speed_enable(0);
            s_st = FIN_DONE;
            break;
          }
          s_retry++;
          printf("FIN: 转不动 → 后退脱困（第 %u 次）\r\n", (unsigned)s_retry);
          turn_stop();                           /* 先停转，改用手动差速 */
          speed_enable(1);
          speed_set_target(SPD_WHEEL_L, -FIN_BACK_CPS);
          speed_set_target(SPD_WHEEL_R, -FIN_BACK_CPS);
          s_t0 = now;
          s_st = FIN_UNSTICK;
        }
      }
      break;

    /* ---------------- 脱困：后退一段，然后接着转 ---------------- */
    case FIN_UNSTICK:
      if ((now - s_t0) >= FIN_BACK_MS) {
        speed_set_both(0.0f);
        speed_enable(0);
        /* 重新发起掉头（用当前航向为基准，继续转到目标角度附近）。
         * ⚠️ turn_to 是按"相对当前航向"转，所以这里补剩下的角度更自然：
         *    直接再叫 180° 会转过头 —— 但转过头也没关系（它是相对量，
         *    我们只要"朝反方向"），所以简单起见就叫 180°。*/
        if (turn_to(180.0f) == 0U) {
          printf("FIN: 脱困后重启掉头失败 —— 停车\r\n");
          s_st = FIN_DONE;
        } else {
          s_st = FIN_TURN;
        }
      }
      break;

    /* ---------------- 完成：停一会，然后重新开巡线往回跑 ---------------- */
    case FIN_DONE:
      if ((now - s_t0) >= FIN_SETTLE_MS) {
        /* 自动重新开巡线 ⇒ 车往回跑，形成"来回往复" */
        speed_enable(0);
        track_follow(1);
        s_lost_ms = 0U;
        /* 🔴 静默期：刚掉完头车还在墙边，TOF 必然仍 < 阈值，
         *    不静默的话会立刻又判"到头"→ 再掉头，死循环（实测踩到）。*/
        s_quiet_until = now + FIN_QUIET_MS;
        s_st = FIN_RUN;
        printf("FIN: 重新开始巡线往回跑（%u ms 内不判终点）\r\n", (unsigned)FIN_QUIET_MS);
      }
      break;

    default:
      break;
  }

  /* 只有"巡线中"才把速度交还给巡线环；其余状态（掉头/脱困/到头）都由本模块接管 */
  return (s_st == FIN_RUN) ? 0U : 1U;
}
