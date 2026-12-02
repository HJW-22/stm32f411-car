/**
 * @file    track.c
 * @brief   8 路灰度循迹驱动 + 巡线闭环
 *
 *  巡线结构（串级）：
 *      灰度偏差 → P/D 转向量 ┐
 *                            ├→ 左右轮目标速度 → 速度环(10ms) → PWM
 *      基础速度 ────────────┘
 *  这样"巡线"只管方向，"速度"由速度环保证，两层互不干扰。
 *
 *  丢线处理：8 路全白（没有黑线）时，**保持上一次的转向方向**继续转，试图把线找回来。
 */
#include "track.h"
#include "blackbox.h"   /* 上车自动扫参：用黑匣子的 tag 分组 */
#include "bsp.h"
#include "encoder.h"
#include "imu.h"        /* P2 十字锁航向：imu_heading / imu_calibrated */
#include "odom.h"
#include "race.h"
#include "speed.h"
#include "auto.h"       /* 🔴 避障横向避让：没原型 ⇒ 返回 float 的函数会被当成 int（UB，值全是垃圾）*/
#include <math.h>
#include <stdio.h>   /* printf：调参/诊断要打数据，必须有（隐性声明是 UB）*/

/* 🔴 2026-10-02 从 5 ms 改成 **10 ms**：
 *    5 ms 与速度环的 10 ms 混在一起时，最小公倍数还是 10 ms ——
 *    两者会挤在同一毫秒里互相推迟，周期开始漂移。
 *    统一到 10 ms 基准后两环永远同时刻触发，**抖动为 0**。
 *    200 Hz → 100 Hz 对巡线毫无损失：1 m/s 时 10 ms 走 1 cm，黑线宽 2 cm。*/
#define TRK_PERIOD_MS     10U       /* 巡线控制周期（与速度环对齐）*/
#define TRK_SPRINT_MPS    0.85f
#define TRK_SPRINT_KP_BONUS 0.040f
#define TRK_CURVE_EDGE_ERR 0.23f
#define TRK_CURVE_STRONG_EDGE_ERR 0.30f
#define TRK_CURVE_CENTER_ERR 0.18f
#define TRK_CURVE_YAW_ENTER_DPS 25.0f
#define TRK_CURVE_YAW_EXIT_DPS 16.0f
#define TRK_CURVE_YAW_FILTER_S 0.050f
#define TRK_CURVE_EDGE_TICKS 2U
#define TRK_CURVE_YAW_TICKS 3U
#define TRK_CURVE_EXIT_TICKS 12U
#define TRK_SPRINT_WHITE_TICKS 2U
#define TRK_RECOVERY_ACCEL_YAW_DPS 15.0f
#define TRK_TARGET_ACCEL_MPS2 0.60f
#define TRK_SPRINT_STRAIGHT_ACCEL_MPS2 1.50f
#define TRK_TEST_WHEEL_RAMP_SCALE 4.0f
#define TRK_TEST_STEER_SLEW_SCALE 2.0f
#define TRK_TEST_RECOVERY_ACCEL_MPS2 2.50f
#define TRK_TEST_SPIN_SCAN_BONUS_MPS 0.05f
#define TRK_KEY2_CORNER_LEFT_MASK 0x03U   /* X1 / X2 */
#define TRK_KEY2_CORNER_RIGHT_MASK 0xC0U  /* X7 / X8 */
#define TRK_SPIN_RECOVERY_MPS 0.45f
#define TRK_RECOVERY_STABLE_TICKS 6U /* 对齐避障的 3 × 20 ms */
#define TRK_RECOVERY_STABLE_MM 15.0f
#define TRK_RECOVERY_CENTER_MASK 0x18U /* X4 / X5 */
#define TRK_RECOVERY_CENTER_ERR 0.20f

#define TRK_SETTLE_US     60U       /* 通道切换后的稳定等待（教程要求 ≥50 µs）*/
#define TRK_DARK_MIN      250U      /* MCU 对模块数字输出的判高门槛，非模块光学阈值 */

/* 🔴 极性：2026-10-02 实测**本模块是「黑线 = 高电平」**——
 *    X4/X5 压在黑胶带上读到 4030，其余 6 路压在白瓷砖上读到 ~145。
 *    ⚠️ 厂家教程里写的是"1 = 白、0 = 黑"，与本模块实测**相反**，以实测为准。
 *    另外注意本模块 OUT 是**数字量**（读数只有 ~145 / ~4030 两种），
 *    所以只能做"压线/没压线"二值判断 —— 8 路足够巡线，但没有中间灰度可用。
 *    换模块若发现极性相反，把下面这行改成 0。*/
#define TRK_BLACK_IS_HIGH   1

/* 通道权重：X1..X8 → -1.0 ~ +1.0（正 = 车头方向的右边）*/
static const float s_w[TRK_CHANNELS] = {
  -1.000f, -0.714f, -0.429f, -0.143f, 0.143f, 0.429f, 0.714f, 1.000f
};

static uint16_t s_v[TRK_CHANNELS];
static uint8_t s_adc_snapshot[TRK_CHANNELS];
/* 🔴 2026-10-02 调参（解决"画龙"）：本模块是**数字量**输出，偏差只能取
 *    0 / ±0.143 / ±0.429 / ±0.714 / ±1.0 这几个台阶值，是**跳变**的。
 *    用大 kp 直接放大台阶 → 车左右摆（实测 X1~X8 依次闪）。
 *    所以：① kp 降下来 ② 加一级偏差低通 ③ kd 从"尖刺"改成"真阻尼"。*/
/* 🔴 2026-10-02 上车自动扫参实测收敛值（不是拍脑袋）：
 *    扫了 3 轮（每轮 5 组、每组 4 秒、100 Hz 记录、按 tag 分组对比）：
 *      kp 粗扫 0.10~0.22  →  0.13 最优（RMS 0.0786，比原 0.22 好 3 倍）
 *      细扫 + kd          →  kd=0.03 把峰值从 0.800 压到 0.110（差 7 倍）
 *      速度扫描           →  0.25 m/s 是"坏速度"（丢线 4/35），
 *                            0.18 与 0.20 完全一致（RMS 0.0320、峰值 0.032、振荡 0）
 *    对比原参数（kp=0.22 kd=0.08 速度 0.25）：
 *      偏差 RMS 0.25 → 0.032（好 8 倍）、丢线 9 次 → 0 次
 *    ⚠️ 扫参时车越跑越靠赛道末端，数据质量会下降 —— 每轮都要让车回到起点。*/
static float    s_kp = 0.16f;          /* 🔴 2026-10-06：0.13 → 0.16（木地板实测：
                                        * 0.16 超调 0 次；0.17 超调 1 次；0.18 超调 2 次；
                                        * 0.22 起直接丢线。用户现场观察 + 整圈验证都指向 0.16）。*/
static float    s_kd = 0.03f;
static float    s_base = 0.25f;         /* 🔴 2026-10-06：0.20 → 0.25（0.25 已能稳定跑完整圈）*/
static track_sprint_mode_t s_sprint;
static uint8_t  s_curve_active;
static uint8_t  s_curve_edge_ticks, s_curve_yaw_ticks, s_curve_straight_ticks;
static uint8_t  s_sprint_white_ticks;
static uint8_t  s_sprint_tof_limited;
static int8_t   s_curve_edge_side;
static int8_t   s_key2_corner_side;
static float    s_curve_yaw;
static float    s_track_target_mps;
static enum { RECOVERY_SPEED_OFF, RECOVERY_SPEED_STABILIZE, RECOVERY_SPEED_RAMP } s_recovering_speed;
static float    s_recovery_speed_mps;
static float    s_recovery_stable_mm;
static uint8_t  s_recovery_stable_ticks;
static int32_t  s_recovery_last_left, s_recovery_last_right;
static float    s_err_f = 0.0f;      /* 低通滤波后的偏差 */
static float    s_steer_prev = 0.0f; /* 上一次的转向量（用于限速）*/
static uint8_t  s_on = 0;
static uint32_t s_t_last = 0;
static float    s_prev_err = 0.0f;
static float    s_last_err = 0.0f;
static int8_t   s_last_dir = 1;
static uint8_t  s_lost = 0;
static uint8_t  s_pressed = 0;
static uint8_t  s_bitmap = 0;

/* ---------------------------------------------------------------- 跑完一圈：数黑色横带
 *  闭环赛道上，一圈会遇到 4 条"黑横带"（8 路全黑）：
 *      起始线（起跑时就在它上面，**不算**）、十字 A、十字 B、回到起始线 = 终点。
 *  ⇒ **只数"从白变黑"的边沿**，数到第 3 条就停车（十字 A → 十字 B → 终点线）。
 *
 *  ⚠️ 为什么不用里程：
 *      · 脱线找回要后退 + 转向，轮子里程 ≠ 赛道位置；
 *      · 避障要绕路，同样会让里程对不上；
 *      · 里程判据还依赖"一圈多长"，换赛道就要重新标 —— 事件计数与位置无关。
 *  ⚠️ 边沿计数 + 迟滞：一条带子只算一次（不然压在上面 100 Hz 会数成几十次）。
 *     真黑带读数 ≈ 4030、"压线"门槛 395 ⇒ 迟滞用 7/4 路，抗单路抖动。*/
#define TRK_CROSS_ON   7U      /* 压 ≥7 路 = 黑横带（P2 判据，留一路容错）*/
#define TRK_CROSS_OFF  4U      /* 掉到 ≤4 路才算"离开带子"（迟滞）*/
#define TRK_CROSS_DEBOUNCE 3U  /* 连续几拍 ≥ON 才认（3 拍 = 30 ms 去抖）。
                                * 🔴 2026-10-06：5 拍（50 ms）→ **3 拍（30 ms）**。
                                *   为什么：0.45 m/s 时一条 **1.8 cm** 的带子只要 40 ms 通过
                                *   ⇒ 5 拍判不出来 ⇒ **漏计**（实测那一圈"过 6 个位置只数到 3 条"，
                                *   结果多跑 1/2 圈才停）。3 拍（30 ms）能判出 1.8 cm 的带子，
                                *   地板缝的误判风险基本不变（缝是"横贯很多路"、持续时间更长）。*/
#define TRK_CROSS_STOP 3       /* 数到第 **N** 条黑横带 ⇒ 到终点，停车（`M X <n>` 可改）。
                                * ⚠️ 一圈其实有 **4 条**（起始线/十字A/十字B/起始线）——
                                *    数到第 3 条停 = 停在"十字B"；要使"停在起始线"，
                                *    得改成数 4 条（见 s_cross_stop，运行时可变）。*/
/* 🔴 P2：压在全黑带（十字/起始线）上时，**用 IMU 锁航向直穿**。
 *    为什么：全黑期间 8 路都没有横向信息 ⇒ `track_error()` 恒为 0 ⇒ 巡线环等于"闭眼"，
 *    进去时是斜的、出来还是斜的（40 cm 的十字按 0.2 m/s 要走 2 秒，够歪掉）。
 *    做法：进带子的那一刻记住航向，带子期间用"航向偏差 × K"当转向量（左右差速纠回来）。
 *    K 的单位是 m/s per 度：K=0.01 ⇒ 差 5° 给 0.05 m/s 差速，±0.18 限幅在 ±18° 处饱和。*/
#define TRK_CROSS_HDG_K    0.010f
#define TRK_CROSS_HDG_CLAMP 15.0f  /* 偏差超过这么多度就放弃纠偏（直着走更安全）*/
static uint16_t s_cross;      /* 已数过几条黑横带 */
static uint8_t s_finished;
static uint16_t s_recovery_entries[3];
static uint8_t  s_cross_stop = TRK_CROSS_STOP;   /* 数到几条停（`M X <n>` 运行时可变）*/
static uint8_t  s_black_prev;  /* 上一拍是否已在黑带上（边沿检测用）*/
static uint8_t  s_black_cnt;   /* 连续 ≥ON 的拍数（去抖用）*/
static uint8_t  s_seen_white;  /* 是否见过"白"（离开过黑带）—— 起跑压在起始线上时的保护 */
static uint8_t  s_hdg_lock;    /* 1 = 正在用航向锁穿黑带 */
static float    s_hdg0;        /* 进带子那一刻的航向 */
static uint8_t  s_relost;      /* 丢线后"重新获得"的次数（见 TRK_RELOST_MAX）*/
static uint8_t  s_seen_ok;     /* "有线"连续拍数（给"找回"去抖用，见 track_tick）*/
static uint32_t s_ok_t0;       /* 最近一次"一直有线"的起始时刻（用于衰减）*/

/* ---------------------------------------------------------------- P4 脱线找回
 *  用户定的方案（2026-10-06）：「顺势脱线 ⇒ 状态机介入**原地自旋**」
 *  ① 记忆极性：全白那一瞬间，锁定最后一次有效偏差的符号（s_last_dir）—— 沿用原逻辑
 *  ② 原地自旋：切断巡线 PID，**内侧轮反转**、外侧轮正转（ICR 锁在底盘几何中心，
 *     传感器阵列原地扇形横扫，纵向位移为零 ⇒ 最短路径横切回黑线）
 *     · 用户明确否决"抱死"：抱死的 ICR 在内侧轮接地点，车仍带前向分量走大圆弧，
 *       冲出直角时车头已在赛道边缘，弧线会把探头推得更远甚至出外沿白区。
 *  ③ 退出（**分级**，见下面的 TRK_P4_* 说明）：
 *     · 一级（外侧触线）：最外侧 X1/X8（掩码 TRK_P4_OUT_MASK）碰到黑线 ⇒ 自旋差速
 *       降到 TRK_P4_SPIN_S1_MPS **蠕动进线**，**不交接**（那只说明"线贴在探头边上"）
 *     · 二级（中间确认）：X3~X6（掩码 0x3C）连续 TRK_P4_HIT_N 拍命中 ⇒ 认定捕获
 *       ⇒ **对称阻尼** TRK_P4_DAMP_TICKS 拍（把角速度刹到 0）⇒ 交回巡线（清历史）
 *     · 放弃：丢线累计超过 TRK_LOST_STOP、或转过超过 TRK_P4_MAX_DEG ⇒ 停车
 *  ⚠️ P4 只在"IMU 已标定"时用航向算角度预算；标定与否都不影响找回本身。*/
#define TRK_P4_SPIN_MPS 0.13f      /* 🔴 2026-10-06 用户定：自旋差速**锁死 0.13 m/s**（治超调）。
                                    * 演变（同一天、同一段赛道、0.45 m/s）：
                                    *   0.60×base（±0.27）⇒ 太猛，第二弯超调严重、9.8 s 丢到停；
                                    *   0.35×base（±0.157）⇒ 完赛（31.3 / 29.0 s），**但用户说还会超调**；
                                    *   先试 ±0.13（当时**没有**前制动）⇒ "出线太多+转向慢、扫到黑线"；
                                    *   现在**已有出线前制动 30 ms**（先吃掉前冲动能），再回到 0.13 ⇒
                                    *     转速更低 ⇒ 超调更小，且不会像上次那样"带着惯性滑出去"。
                                    * ⚠️ 下限是电机死区：占空比 <0.1（≈0.09 m/s）轮子只原地"抽"。
                                    *   要再改就改这一个数（别再加"随速度变"的逻辑）。*/
#define TRK_P4_MAX_DEG  100.0f     /* 累计转过这么多度还没找到线 ⇒ 停车。
                                    * 🔴 用户 2026-10-06 拍板回到 **100°**（他最早给的阈值）：
                                    *    "回到度数吧，那个至少看起来像累加错误而已"。
                                    *    （200° 那版与时间判据的结果一样，没有更好。）*/
#define TRK_P4_MID_MASK 0x3CU      /* 中间 4 路 = X3~X6（bit i 对应 X(i+1)）*/
#define TRK_P4_HIT_N    3U         /* 🔴 甲：连续几拍命中才算"真找到线"（3 拍 = 30 ms）。
                                    *   为什么必须去抖：自旋扫线时黑线**一次次扫过探头**，
                                    *   "扫到就算找到"会让 P4 被切成无数小段
                                    *   ⇒ 100° 的预算被"看-丢"反复透支（用户实测：
                                    *     100° 停在第二个直角、200° 停在第三个 ⇒ 跨弯累加）。
                                    *   ±0.15 m/s 自旋时探头横扫线速约 20 cm/s，跨 2.5 cm 黑线
                                    *   约 120 ms ⇒ 30 ms 去抖既滤毛刺、又绝不会漏掉真线。*/
#define TRK_P4_COOL_MS  80U        /* 🔴 乙：找到线后的冷却窗口（用户定 80 ms，否决了 300）。
                                    *   作用只是给底层速度环 2~3 个机械时间常数，
                                    *   让自旋角速度刹停 + 建立反向阻尼，避免交接瞬间
                                    *   车身晃动又把 P4 切回来。
                                    *   ⚠️ 绝不能给 300 ms：0.25 m/s 跑 300 ms = 盲开 7.5 cm，
                                    *      若交接时没咬正，这 7.5 cm 内脱线却被冷却锁死 ⇒ 冲出跑道。*/
#define TRK_P4_DAMP_TICKS 3U       /* 🔴🔴 2026-10-06 晚（用户点破"进线分级制动"）：**二级制动**。
                                    *   做法：`speed_set_both(0)` + `speed_brake(1)`
                                    *   ⇒ 速度环输出 `out = −Kp × 实测转速` = **对称阻尼**：
                                    *     自旋时两轮转速一正一反 ⇒ 这一项把**角速度**刹到 0（车停转），
                                    *     而且**不会把自旋转反**。
                                    *   ⚠️⚠️ **绝不能用 `speed_brake_hold()`（倒挡式）**：它按"每轮各自
                                    *     实测转速的反方向"写目标 ⇒ 自旋时 L=−|pv| / R=+|pv|
                                    *     ⇒ **把自旋整个转反**（这不是刹车），带着反向旋转惯性交回
                                    *     巡线 ⇒ 就是用户看到的"3~4 次摆头"。倒挡式只适合"车还在
                                    *     往前冲"的前制动（见 s_p4_preb）。
                                    *   ⚠️ 也不能"目标 0 + 关制动" = 断电滑行（实测轮子还在 4800 counts/s）。
                                    *   计数：前 2 拍纯阻尼（20 ms），**第 3 拍当拍**就交回巡线
                                    *   （治原来"多滑行一拍"）⇒ 所以这里比实际阻尼拍数多 1。*/
#define TRK_P4_OUT_MASK  0x81U     /* 最外侧 2 路：bit0=X1、bit7=X8（bit i ↔ X(i+1)，见 track.h）*/
#define TRK_P4_SPIN_S1_MPS 0.11f   /* 🔴 一级（"外侧触线 ⇒ 蠕动进线"）的自旋差速：0.13 → **0.11 m/s**。
                                    *   用户方案原话：「最外侧 2 路（第 0/7 路）一旦碰到黑线，
                                    *   立即降速蠕动进线，抑制超调动能」—— 线已经贴在探头边缘了，
                                    *   再快就会**冲过去 ⇒ 转回来**，那就是"摆头"的机械来源。
                                    *   ⚠️ 下限是电机死区（~0.10 m/s），0.11 只留一点余量；
                                    *      要**停用一级**就把它改成与 TRK_P4_SPIN_MPS 相同的 0.13。*/
#define TRK_P4_PREBRAKE_MS 30U     /* 出线前制动的**基准**时长（ms）—— 见下面的动态算法。
                                    *   0.45 m/s 时用 30 ms 实跑验证过（能完赛）。
                                    *   ⚠️ 0.65 m/s 时 30 ms **不够**（实测"冲出去了"）：
                                    *      前冲动能 ∝ v² ⇒ 0.65/0.45 的动能是 2.1 倍，
                                    *      需要的制动时间也得跟着涨。*/
#define TRK_P4_PREBRAKE_K  100U    /* 前制动**每超出 1 m/s 追加多少 ms**：
                                    *   时长 = 基准 + K × (base − 0.25)
                                    *   0.45 档 → 30 + 100×0.20 = 50 ms？不对，见下面公式说明 ——
                                    *   实际按"0.25 档基准 30 ms、每 +0.20 m/s 加 20 ms"来算：
                                    *     0.25 → 30 ms · 0.45 → 50 ms · 0.65 → 70 ms。
                                    *   （0.45 实跑时用的是固定 30 ms 且能完赛，所以 50 ms 更保险、不会更差。）*/
#define TRK_P4_PREBRAKE_MAX 120U   /* 上限：再长就变成"出线后先愣一下"，找回反应太慢。*/
static uint8_t  s_p4_on;           /* 1 = 正在执行脱线找回 */
static uint8_t  s_p4_hit;          /* 甲：连续命中计数 */
static uint16_t s_p4_cool;         /* 乙：冷却剩余（ms），每拍减 10 */
static uint8_t  s_p4_damp;         /* 🔴 二级阻尼剩余**拍数**（捕获确认后，见 TRK_P4_DAMP_TICKS）。
                                    *   ⚠️ 原来是 `s_p4_brake`（ms 制），且 `if (x > 10) x -= 10
                                    *      else x = 0` 在 20 ms 时只生效 1 拍 —— 那是另一个 bug。*/
static uint8_t  s_p4_s1;           /* 🔴 一级锁存：本轮 P4 已"外侧触线 ⇒ 蠕动进线"（0/1）*/
static uint16_t s_p4_preb;         /* 🔴 出线后"前制动"剩余（ms）—— 先吃掉前冲动能再自旋 */
static float    s_p4_pos;          /* 本次 P4 已累计转过的角度（每次进入清零）*/
static float    s_p4_prev;         /* 上一拍的航向（取增量用）*/
/* 🔴🔴 2026-10-07（用户："现在网页可调参数挺少的 / 写死了吗"）：P4 这几个值从**编译期宏**
 *   改成**运行时变量**（`M G` 可改、`Q` 可读）—— 它们全是现场试出来的（0.13 / 0.11 / 3 拍 / 100°），
 *   以前每动一次都得重烧固件。上面那几个宏保留为**默认值**（逐字未变）。*/
static float    s_p4_spin   = TRK_P4_SPIN_MPS;      /* 自旋差速（m/s）*/
static float    s_p4_spin1  = TRK_P4_SPIN_S1_MPS;   /* 一级（外侧触线 ⇒ 蠕动）*/
static uint8_t  s_p4_damp_n = TRK_P4_DAMP_TICKS;    /* 捕获后阻尼几拍 */
static float    s_p4_maxdeg = TRK_P4_MAX_DEG;       /* 转过这么多度还没找到 ⇒ 放弃 */
static uint32_t s_p4_ok;                            /* 找回成功次数（累计；Q/工具用）*/
static uint32_t s_p4_fail;                          /* 放弃次数（转到上限）*/
static uint32_t s_lost_ms = 0;
static track_loss_mode_t s_loss_mode = TRK_LOSS_SWAY;
static track_loss_mode_t s_loss_episode = TRK_LOSS_STOP;
static float    s_track_turn_evidence;
#define TRK_LOSS_TURN_YAW_DPS 60.0f
#define TRK_LOSS_TURN_STEER_RATIO 0.20f
#define TRK_SWAY_YAW_LOOKAHEAD_S 0.10f
#define TRK_SWAY_START_DEG 12.0f
#define TRK_SWAY_STEP_DEG 8.0f
#define TRK_SWAY_BLIND_TURN_MS 450U
#define TRK_SWAY_SEARCH_MAX_MS 3000U
#define TRK_SWAY_SEARCH_MAX_MM 800.0f
#define TRK_SWAY_BRAKE_MAX_MS 180U
#define TRK_SWAY_BRAKE_DONE_CPS 800.0f
#define TRK_SWAY_BASE_MPS 0.45f
#define TRK_SWAY_SPEED_RATIO_DEF 0.50f
#define TRK_SWAY_LINE_TICKS 2U
#define TRK_SWAY_LINE_HOLD_TICKS 6U  /* 短暂扫丢时继续收角，60 ms 后才恢复摆动 */
#define TRK_SWAY_CENTER_TICKS 3U
#define TRK_SWAY_CENTER_ERR 0.25f
#define TRK_SWAY_YAW_DAMP 0.005f   /* 归一化差速 / (度/秒) */
#define TRK_SWAY_CAPTURE_SPEED_RATIO 0.65f
#define TRK_SWAY_CAPTURE_MIN_MPS 0.11f
static uint8_t  s_white_ticks;
static uint8_t  s_spin_lost_ticks = 3U;  /* M N 1 [拍数] */
static float    s_sway_angle = TRK_SWAY_MAX_DEG;   /* M H：相对丢线时航向的最大摆角 */
static float    s_sway_speed_ratio = TRK_SWAY_SPEED_RATIO_DEF;
static uint32_t s_sway_leg_start;
static uint32_t s_sway_search_start;
static int32_t  s_sway_last_left, s_sway_last_right;
static float    s_sway_search_mm;
static uint8_t  s_sway_braking;
static uint32_t s_sway_brake_start;
static float    s_sway_heading;
static float    s_sway_leg_angle;
static float    s_sway_base_mps;
static int8_t   s_sway_dir;                       /* 0 = 未搜索，±1 = 目标所在侧 */
static uint8_t  s_sway_turns;
static uint8_t  s_sway_have_heading;
static uint8_t  s_sway_line_ticks;
static uint8_t  s_sway_blind_ticks;
static uint8_t  s_sway_hits;

/* 🔴 2026-10-04：从编译期宏改成"默认值 + 运行时变量"（`M L`/`M S` 可改、`Q` 可读）。*/
#define TRK_STEER_MAX_DEF   0.18f    /* 转向量限幅（m/s）—— **现在默认跟基础速度成比例**，
                                      * 见 track_auto_steer_max()：0.9 × s_base
                                      * （0.2 m/s 时正好 0.18，和以前逐字相同）*/
#define TRK_STEER_SLEW_K   36.0f    /* 🔴 2026-10-06 用户定：24 → **36**（治"0.65 打舵来不及"）。
                                     *   账：0.65 m/s 时偏差 0.2（2.5 cm）需要 0.65 转向量，
                                     *   斜率 24×0.65=15.6/s ⇒ 打满要 41 ms，而这 41 ms 车又走
                                     *   2.6 cm ⇒ **弯里永远追不上** ⇒ 出线。
                                     *   36×0.65 = 23.4/s ⇒ 打满 28 ms（缩短 1/3）。
                                     *   ⚠️ 风险：打舵太快会**画龙**（0.25 档实测 6.0 是标定点；
                                     *      36×0.25 = 9.0 —— 只比用户认可的 10.0 略小，应该还稳）。
                                     *   如果画龙就退回 30。
                                     *   （原始依据：过弯需要的转向量变化率 ≈ v/R × 轮距/2
                                     *     ⇒ **正比于速度**；K=24 是拿实车标定的 ——
                                     *     用户在 0.25 m/s 上手感最好的是 6.0 ⇒ 6.0/0.25 = 24。
                                     *     现在改 36：0.25→9.0（比认可的 10.0 略小）、
                                     *     0.45→16.2、0.65→23.4。）*/
#define TRK_STEER_SLEW_DEF  6.0f     /* 兜底默认值（未调用 track_set_speed 时用）*/
#define TRK_LOST_STOP_DEF   1500U    /* 丢线超过这么久还找不回来 → 停车
                                      * 🔴 2026-10-06：700 → 1500。
                                      *    实测（木地板、椭圆 R≈16.5、0.2 m/s）：
                                      *    转弯上丢线时 700 ms 不够找回来，车在 4.4 m 的弯上
                                      *    被判"丢线超时"停车（日志 2.8/3.4 m 两次丢线后失手）。
                                      *    直道上 700 ms 够用，所以这个时限是"为直道调的"。
                                      *    代价：真脱轨时多跑 ~0.3 m 才停。*/
/* 🔴 2026-10-06 补：**丢线"累计次数"保护**。
 *    为什么需要（0.30 m/s 实测）：丢线 → 短暂摸到线 → 又丢 → 又摸到……
 *    每次摸到线都把 `s_lost_ms` 清零 ⇒ **连续时长永远攒不到 1500 ms** ⇒ 丢线保护
 *    永不触发，车就在那里原地画龙/甩出去（那次最后是**撞到东西**被防撞停的）。
 *    判据：**重新获得线的次数**在窗口内超限 ⇒ 判定"已经追不回线了"，停车。
 *    ⚠️ 这不是"丢一次就停"：允许 TRK_RELOST_MAX 次重新获得，超了才停。*/
#define TRK_RELOST_MAX      5U       /* 窗口内最多允许"重新获得"几次 */
#define TRK_RELOST_DECAY_MS 5000U    /* 连续这么久一直有线 ⇒ 次数按 1 次衰减 */

/* 🔴 2026-10-04 起，这三个是**运行时变量**（`M L` / `M S` 可改、`Q` 可读）
 * 🔴 2026-10-06：`s_steer_max` 默认**跟基础速度成比例**（0.9 × s_base，见 track_auto_steer_max）；
 *    只有用户用 `M L` 手动指定过，才固定成那个值（s_steer_manual = 1）。*/
static float    s_steer_max = TRK_STEER_MAX_DEF;
static uint8_t  s_steer_manual = 0U;
static float    s_slew      = TRK_STEER_SLEW_DEF;
static uint32_t s_lost_stop = TRK_LOST_STOP_DEF;

/* 🔴 P2.5「陀螺领弯」（2026-10-06 用户定：丙）
 *  问题：0.45 m/s 时纯反馈"到弯前才反应、然后猛打、过冲飞出"（用户现场观察 + 遥测证实：
 *        一秒内占空比从 0.63/0.63 甩到 0.78/0.06、再到 −0.18/+0.79）。
 *  原理：把"舵"改成对**横摆角速度**的内环控制：
 *        w_target = −kp·err·57.3   （偏差决定"该以多快转"，左偏为正 ⇒ 目标横摆率为负）
 *        steer    = K · (w_target − imu_yaw_rate())
 *        · 陀螺一说"已经在转了"，括号变小 ⇒ **自动收舵** ⇒ 阻尼、不超调
 *        · w_target 在偏差还没长起来时就给出"该转多快" ⇒ **提前领弯**
 *  ⚠️ 符号：`imu.c:183` 写着 s_yaw_rate = IMU_YAW_SIGN·(−gz)，文件头注释说"左转为正"，
 *     但**实测相反**（发 `D 0.53 0.34` 左转 2 秒，航向 −32°→−254° ⇒ 左转读负）
 *     ⇒ **以实测为准**：左转 ⇒ 横摆率为负 ⇒ 公式里要带负号。
 *  ⚠️ 没标定（`J C`）就不启用，退回原来的纯 kp 控制（否则陀螺零偏会顶死舵）。*/
#define TRK_YAW_K_DEF   0.0007f    /* 舵(m/s) per (度/秒)；实测斜率 ≈1400°/s per 1.0 舵
                                    * ⇒ K=0.0007 时内环时间常数 ≈ 1 ms，先给保守值再往上调
                                    * ⚠️ 实测结论（2026-10-06 下午）：K=0.0002/0.0004 对 0.25 和
                                    *    0.45 都**没有可测到的改善**；K=0.0008 起反而更容易丢线；
                                    *    K=0.0015 直接 1 秒就丢（噪声被放大）⇒ **默认关闭**。*/
static float    s_yaw_k = TRK_YAW_K_DEF;
static uint8_t  s_yaw_loop = 0U;   /* 🔴 默认 0 = **关**（未调好的实验特性，别默认带上）；
                                    *    用 `M Y <K>` 打开。IMU 未标定时这个项自动失效。*/

static void track_auto_steer_max(void);   /* 见下方定义：限幅/斜率跟基础速度成比例 */

/* 粗略微秒延时（100 MHz 内核；每轮约 4 个周期，多给一些不亏）*/
static void trk_delay_us(uint32_t us)
{
  uint32_t n = us * 30U;
  while (n--) { __NOP(); }
}

/* 由 main.c 提供（PA4 = ADC1_IN4）*/
extern uint16_t board_adc_read(uint32_t channel);

void track_init(void)
{
  GPIO_InitTypeDef g = {0};

  /* AD0/AD1/AD2 = PA5/PA6/PA7 推挽输出 */
  g.Pin   = TRK_AD0_PIN | TRK_AD1_PIN | TRK_AD2_PIN;
  g.Mode  = GPIO_MODE_OUTPUT_PP;
  g.Pull  = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(TRK_GPIO_PORT, &g);

  /* OUT = PA4 模拟输入（ADC 的 GPIO 配置在 main.c 的 adc_init 里做）*/
  HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD0_PIN | TRK_AD1_PIN | TRK_AD2_PIN, GPIO_PIN_RESET);

  s_on = 0;
  s_t_last = bsp_millis();
  /* 🔴 上电时必须让"限幅/斜率"从当前 s_base 推出来一次 ——
   *    否则开机后 `Q` 会显示"base=0.25 但限幅=0.18（旧默认）"，
   *    要等第一次 `G S` 才对齐（踩过：固化 kp/base 后忘了这一步）。*/
  track_auto_steer_max();
}

void track_read_all(uint16_t *v)
{
  for (uint8_t ch = 0; ch < TRK_CHANNELS; ch++) {
    HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD0_PIN, (ch & 0x01U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD1_PIN, (ch & 0x02U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(TRK_GPIO_PORT, TRK_AD2_PIN, (ch & 0x04U) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    trk_delay_us(TRK_SETTLE_US);
    v[ch] = board_adc_read(ADC_CHANNEL_4);       /* PA4 */
  }
}

float track_error(const uint16_t *v)
{
  float sum = 0.0f, wsum = 0.0f;
  uint8_t pressed = 0;
  uint8_t bits = 0;

  for (uint8_t i = 0; i < TRK_CHANNELS; i++) {
    s_adc_snapshot[i] = (uint8_t)(v[i] >> 4);
#if TRK_BLACK_IS_HIGH
    float dark = (float)v[i];                    /* 黑线 -> 数值高 */
#else
    float dark = 4095.0f - (float)v[i];          /* 黑线 -> 数值低 */
#endif
    sum  += dark;
    wsum += dark * s_w[i];
    if (dark > TRK_DARK_MIN) {
      pressed++;
      bits |= (uint8_t)(1U << i);
    }
  }

  s_pressed = pressed;
  s_bitmap = bits;
  /* 8 路都没有压线 = 丢线（注意要按 pressed 判，不能按 sum 判：
   * 全白时每路 ~145，sum ≈ 1160 并不小）*/
  if (pressed == 0) { s_lost = 1; return 0.0f; }
  s_lost = 0;
  return wsum / sum;
}

static void reset_sprint_curve(uint8_t hold)
{
  s_curve_active = hold;
  s_curve_edge_ticks = s_curve_yaw_ticks = s_curve_straight_ticks = 0U;
  s_curve_edge_side = 0;
  s_curve_yaw = 0.0f;
}

/* ---------------------------------------------------------------- 巡线闭环 */
void track_follow(uint8_t on)
{
  s_on = on ? 1U : 0U;
  s_key2_corner_side = 0;
  reset_sprint_curve(0U);
  s_sprint_white_ticks = 0U;
  s_sprint_tof_limited = 0U;
  s_track_target_mps = s_base;
  s_recovering_speed = RECOVERY_SPEED_OFF;
  s_sway_dir = 0;
  s_sway_braking = 0U;
  s_loss_episode = TRK_LOSS_STOP;
  s_track_turn_evidence = 0.0f;
  if (s_on) {
    s_finished = 0U;
    for (unsigned i = 0; i < 3U; ++i) s_recovery_entries[i] = 0U;
    speed_enable(1);
    float start_cps = s_base * SPD_COUNTS_PER_MPS;
    if (track_sprint_test())
      speed_set_targets_with_ramp(start_cps, start_cps, TRK_TEST_WHEEL_RAMP_SCALE);
    else
      speed_set_both(start_cps);
    s_prev_err = 0.0f;
    s_err_f = 0.0f;
    s_steer_prev = 0.0f;
    s_lost_ms = 0;
    s_white_ticks = 0U;
    s_t_last = bsp_millis();
    /* 🔴 跑圈结束时重新起跑 ⇒ 计数清零（见 s_cross）。
     *    ⚠️ 故意**不用里程**判"跑完一圈"：脱线找回要后退/转向、避障要绕路，
     *       轮子转过的距离 ≠ 赛道上的位置 ⇒ 里程判据会被这两件事毁掉，
     *       而且它依赖"一圈多长"，换赛道就废。数"黑色横带"次数则与位置无关。*/
    s_cross = 0;
    s_black_prev = 0;
    s_black_cnt  = 0;
    s_seen_white = 0;      /* 起跑时可能正压在起始线上 ⇒ 先见过白才开始计数 */
    s_hdg_lock   = 0;      /* 航向锁（P2）复位 */
    s_relost     = 0;      /* 丢线累计次数复位 */
    s_seen_ok    = 0;      /* "有线"连续拍数复位 */
    s_ok_t0      = 0;
    s_p4_on      = 0;      /* 脱线找回（P4）复位 */
    s_p4_hit     = 0;
    s_p4_cool    = 0;
    s_p4_damp    = 0;
    s_p4_s1      = 0;
    s_p4_preb    = 0;      /* 🔴 修 bug：原来漏了它 —— 残留 ⇒ 下次丢线先白刹一段 */
    s_p4_pos     = 0.0f;
    s_p4_prev    = 0.0f;
    speed_brake(0);        /* 🔴 修 bug：制动的开关状态别被带出 P4 */
    speed_brake_hold(0);
  } else {
    speed_set_both(0.0f);
    speed_enable(0);
  }
}

uint8_t track_following(void)   { return s_on; }
uint8_t track_recovery_active(void) { return s_p4_on || s_p4_damp || s_sway_dir; }
uint8_t track_recovery_braking(void) { return s_sway_braking; }

/* 转向限幅跟基础速度成比例：过弯需要的转向量 = v × 轮距 ÷ (2R)。
 *  R≈16.5、轮距≈0.10 时，0.9 × v 有足够余量（0.2 m/s → 0.18，与旧值相同；
 *  0.6 m/s → 0.54，而需要只有 0.182 ⇒ 不再卡死）。
 *  转向**斜率**同理（见 TRK_STEER_SLEW_K）：需要的打舵速率也正比于速度。
 *  ⚠️ 用户用 `M L` 手动设过之后就不再自动覆盖（见 s_steer_manual）。*/
static void track_auto_steer_max(void)
{
  if (s_steer_manual) return;
  s_steer_max = 0.9f * s_base;
  if (s_steer_max < 0.05f) s_steer_max = 0.05f;
  s_slew = TRK_STEER_SLEW_K * s_base;      /* 0.25 → 6.0（实车标定过的点）*/
  if (s_slew < 0.50f) s_slew = 0.50f;
}

void    track_set_speed(float m) { if (m < 0.05f) m = 0.05f;
                                   if (m > 1.20f) m = 1.20f;
                                   s_base = m;
                                   track_auto_steer_max(); }
float   track_speed(void)        { return s_base; }

void track_set_sprint(track_sprint_mode_t mode)
{
  s_sprint = mode;
  s_key2_corner_side = 0;
  reset_sprint_curve(0U);
  s_sprint_white_ticks = 0U;
  s_sprint_tof_limited = 0U;
  s_track_target_mps = s_base;
  s_recovering_speed = RECOVERY_SPEED_OFF;
}

float track_sprint_speed(void)
{
  if (s_sprint == TRK_SPRINT_OFF) return 0.0f;
  return fmaxf(s_base, TRK_SPRINT_MPS);
}
uint8_t track_sprint_test(void) { return s_sprint == TRK_SPRINT_TEST; }
void    track_set_gains(float kp, float kd) { if (kp < 0) kp = 0; if (kd < 0) kd = 0;
                                              s_kp = kp; s_kd = kd; }
void    track_get_gains(float *kp, float *kd) { if (kp) *kp = s_kp; if (kd) *kd = s_kd; }

/* 🔴 P2.5「陀螺领弯」的开关/增益（`M Y <K>` / `M Y 0` 关）。*/
void    track_set_yaw(float K, uint8_t on)
{
  if (K < 0.0f)    K = 0.0f;
  if (K > 0.0100f) K = 0.0100f;
  s_yaw_k = K;
  s_yaw_loop = on ? 1U : 0U;
}
void    track_get_yaw(float *K, uint8_t *on)
{
  if (K)  *K  = s_yaw_k;
  if (on) *on = s_yaw_loop;
}

/* 🔴 2026-10-04 加：转向限幅 / 斜率 / 丢线停车阈值 —— 运行时可变（原来都是宏）*/
void track_set_limits(float steer_max, float slew, uint32_t lost_stop_ms)
{
  if (steer_max < 0.02f) steer_max = 0.02f;
  if (steer_max > 1.00f) steer_max = 1.00f;
  if (slew      < 0.10f) slew      = 0.10f;
  if (slew      > 50.0f) slew      = 50.0f;
  if (lost_stop_ms < 100U)  lost_stop_ms = 100U;
  if (lost_stop_ms > 5000U) lost_stop_ms = 5000U;
  s_steer_max = steer_max; s_slew = slew; s_lost_stop = lost_stop_ms;
  /* 记住"手动设过限幅"：之后改基础速度不再自动覆盖它。
   * 传进来的值如果正好等于自动值（0.9×base），当成"交还给自动"。*/
  s_steer_manual = (fabsf(steer_max - 0.9f * s_base) > 0.001f) ? 1U : 0U;
}
void track_get_limits(float *steer_max, float *slew, uint32_t *lost_stop_ms)
{
  if (steer_max)    *steer_max    = s_steer_max;
  if (slew)         *slew         = s_slew;
  if (lost_stop_ms) *lost_stop_ms = s_lost_stop;
}
float   track_last_error(void)   { return s_last_err; }
/* 🔴 2026-10-06：**数到第几条黑横带停车**（`M X <n>` 可改，`Q` 可读）。
 *   为什么要可变：一圈实际有 **4 条**（起始线/十字A/十字B/起始线），
 *   数 3 条会停在"十字B"、数 4 条才停在起始线 —— 得在车上试出来。*/
void    track_set_cross_stop(uint8_t n) { if (n <= 9U) s_cross_stop = n; }
uint8_t track_cross_stop(void)          { return s_cross_stop; }
uint16_t track_cross_count(void)        { return s_cross; }
uint8_t track_finished(void)            { return s_finished; }
uint16_t track_recovery_entries(track_loss_mode_t mode)
{
  return mode <= TRK_LOSS_SWAY ? s_recovery_entries[mode] : 0U;
}

/* 🔴 2026-10-07：P4（脱线找回）参数运行时可变 + 找回/放弃计数（`M G` 改、`Q` 读）。
 *   为什么要能读：这几个值是"0.45 实跑完赛"实测定的，可信前**外部一行都看不见** ——
 *   `tools/laplog.py` 的 q_p4() 一直在等 Q 里的一行 `P4 脱线找回 找到=… 失败=…`，
 *   以前**永远等不到**（每次都报 None），那个解析器是死的。*/
void track_set_loss_mode(track_loss_mode_t mode) { s_loss_mode = mode; }
track_loss_mode_t track_loss_mode(void) { return s_loss_mode; }
void track_set_spin_lost_ticks(uint8_t ticks) { s_spin_lost_ticks = ticks; }
uint8_t track_spin_lost_ticks(void) { return s_spin_lost_ticks; }

void track_set_sway(float angle_deg, float speed_ratio)
{
  s_sway_angle = fmaxf(TRK_SWAY_MIN_DEG, fminf(angle_deg, TRK_SWAY_MAX_DEG));
  s_sway_speed_ratio = fmaxf(0.15f, fminf(speed_ratio, 1.0f));
}

void track_get_sway(float *angle_deg, float *speed_ratio)
{
  *angle_deg = s_sway_angle;
  *speed_ratio = s_sway_speed_ratio;
}

void track_p4_set(float spin, float spin1, uint8_t damp_ticks, float max_deg)
{
  if (spin  < 0.05f) spin  = 0.05f;
  if (spin  > 0.60f) spin  = 0.60f;
  if (spin1 < 0.05f) spin1 = 0.05f;
  if (spin1 > spin)  spin1 = spin;            /* 一级（蠕动）不该比二级快 */
  if (damp_ticks < 1U)  damp_ticks = 1U;
  if (damp_ticks > 10U) damp_ticks = 10U;
  if (max_deg < 30.0f)  max_deg = 30.0f;
  if (max_deg > 720.0f) max_deg = 720.0f;
  s_p4_spin = spin; s_p4_spin1 = spin1; s_p4_damp_n = damp_ticks; s_p4_maxdeg = max_deg;
}
void track_p4_get(float *spin, float *spin1, uint8_t *damp_ticks, float *max_deg)
{
  if (spin)       *spin       = s_p4_spin;
  if (spin1)      *spin1      = s_p4_spin1;
  if (damp_ticks) *damp_ticks = s_p4_damp_n;
  if (max_deg)    *max_deg    = s_p4_maxdeg;
}
void track_p4_stats(uint32_t *ok, uint32_t *fail)
{
  if (ok)   *ok   = s_p4_ok;
  if (fail) *fail = s_p4_fail;
}
/* 上一次算出的转向量（m/s）。给黑匣子/调参用 —— 自动调参要看
 * "偏差怎么变、转向量怎么跟"，只记偏差是不够的。*/
float   track_last_steer(void)   { return s_steer_prev; }
uint8_t track_line_lost(void)    { return s_lost; }
uint8_t track_channel_count(void){ return s_pressed; }

uint16_t track_raw(uint8_t ch)   { return (ch < TRK_CHANNELS) ? s_v[ch] : 0; }

/* ================================================================ 上车自动扫参
 * 🔴 2026-10-02 加。为什么需要它（用户点破的效率问题）：
 *
 *  原来的调参流程是"改一个参数 → 发命令 → 跑 → 倒数据 → 再改 → 再跑"，
 *  每一轮都要等串口/等 ESP 重连，**反馈环太长**（用户原话：
 *  "现在烧录 5 分钟、写代码 10 秒钟，你没发现吗"）。
 *
 *  ⇒ 把扫描搬到**车上一次跑完**：固件自己按顺序跑几组参数，
 *    每组跑 SWEEP_SEC 秒，靠黑匣子的 `tag` 字段分组，
 *    事后**一次倾倒**就能对比所有组 —— 一轮扫描只发两条命令。
 *
 *  用法：`G W` 开始扫（车会连续跑 5×4=20 秒），扫完自动停并倾倒。
 *  ⚠️ 扫描期间车会一直跑，**务必确保赛道够长、两端有空间**。
 */
#define SWEEP_N      5U
#define SWEEP_SEC    4U

/* 第 2 轮：在 kp=0.13 附近细分，并开始给 kd（治振荡）。
 *  tag 编码 = 组号×1000 + kp×100，所以 kp 必须 ≤9.99 且保留两位。*/
/* 第 3 轮：确认最优 (0.13/0.03) 并试提速 / 加大 kd */
/* 第 4 轮：验证 0.25 m/s 是否可复现，并继续往上探
 * （第 3 轮里 0.25 那组 RMS 0.026、丢线 0、振荡 0 —— 好得需要复测确认）*/
static const float s_sweep_kp[SWEEP_N] = { 0.13f, 0.13f, 0.13f, 0.13f, 0.13f };
static const float s_sweep_kd[SWEEP_N] = { 0.03f, 0.03f, 0.03f, 0.03f, 0.03f };
static const float s_sweep_sp[SWEEP_N] = { 0.25f, 0.25f, 0.30f, 0.18f, 0.20f };

static uint8_t  s_sweep_on;
static uint8_t  s_sweep_i;
static uint32_t s_sweep_t0;

void track_sweep_start(void);
void track_sweep_tick(void);
uint8_t  track_sweep_busy(void);

void track_sweep_start(void)
{
  s_sweep_on = 1U;
  s_sweep_i  = 0U;
  s_sweep_t0 = bsp_millis();

  bb_start();                                   /* 黑匣子清空重记 */
  s_kp = s_sweep_kp[0];
  s_kd = s_sweep_kd[0];
  s_base = s_sweep_sp[0];
  track_auto_steer_max();
  bb_set_tag((int16_t)(0 * 1000 + (int)(s_sweep_kp[0] * 100.0f)));
  printf("\r\nSWEEP: 开始扫 %u 组，每组 %u 秒（共 %u 秒）\r\n",
         (unsigned)SWEEP_N, (unsigned)SWEEP_SEC, (unsigned)(SWEEP_N * SWEEP_SEC));
  track_follow(1);                              /* 开跑 */
  printf("SWEEP: 第 1 组 kp=%.2f kd=%.2f v=%.2f\r\n", (double)s_kp, (double)s_kd, (double)s_base);
}

void track_sweep_tick(void)
{
  if (!s_sweep_on) return;
  if ((bsp_millis() - s_sweep_t0) < (SWEEP_SEC * 1000U)) return;

  s_sweep_t0 = bsp_millis();
  s_sweep_i++;

  if (s_sweep_i >= SWEEP_N) {                   /* 扫完 */
    s_sweep_on = 0U;
    race_note_stop(RACE_STOP_SWEEP_END);
    track_follow(0);
    speed_set_both(0.0f);
    speed_enable(0);
    bb_stop();
    printf("SWEEP: 扫描结束（%u 组）—— 发 O D 倒数据\r\n", (unsigned)SWEEP_N);
    return;
  }

  s_kp = s_sweep_kp[s_sweep_i];
  s_kd = s_sweep_kd[s_sweep_i];
  s_base = s_sweep_sp[s_sweep_i];
  track_auto_steer_max();                 /* 🔴 限幅跟着新速度走（否则测试组之间限幅还是旧的）*/
  bb_set_tag((int16_t)((int)s_sweep_i * 1000 + (int)(s_kp * 100.0f)));
  printf("SWEEP: 第 %u 组 kp=%.2f kd=%.2f v=%.2f\r\n",
         (unsigned)(s_sweep_i + 1U), (double)s_kp, (double)s_kd, (double)s_base);
}

uint8_t track_sweep_busy(void) { return s_sweep_on; }

void track_resume_after_avoidance(float steer)
{
  s_err_f = s_last_err;
  s_prev_err = s_last_err;
  s_steer_prev = steer;
}

uint8_t track_bitmap(void)
{
  return s_bitmap;
}

void track_adc_snapshot(uint8_t *values)
{
  for (unsigned i = 0; i < TRK_CHANNELS; ++i) values[i] = s_adc_snapshot[i];
}

static float sway_search_speed(uint32_t now)
{
  float speed = s_sprint ? s_base : fminf(s_base, TRK_SWAY_BASE_MPS);
  speed *= fminf(1.0f, s_sway_speed_ratio / TRK_SWAY_SPEED_RATIO_DEF);
  if (s_recovering_speed || !imu_online() || !imu_calibrated())
    speed = fminf(speed, TRK_SWAY_BASE_MPS);
  return auto_track_speed(speed, now);
}

static void hold_recovery_speed(float mps)
{
  s_recovering_speed = RECOVERY_SPEED_STABILIZE;
  s_recovery_speed_mps = mps;
  s_recovery_stable_mm = 0.0f;
  s_recovery_stable_ticks = 0U;
  s_recovery_last_left = odom_left_counts();
  s_recovery_last_right = odom_right_counts();
  s_track_target_mps = fminf(s_track_target_mps, mps);
}

static void update_recovery_stability(float err, uint8_t searching)
{
  int32_t left = odom_left_counts();
  int32_t right = odom_right_counts();
  float moved_mm = (fabsf((float)left - s_recovery_last_left) +
                    fabsf((float)right - s_recovery_last_right)) * (500.0f / SPD_COUNTS_PER_MPS);
  s_recovery_last_left = left;
  s_recovery_last_right = right;

  if (searching) {
    s_recovering_speed = RECOVERY_SPEED_STABILIZE;
    s_recovery_stable_mm = 0.0f;
    s_recovery_stable_ticks = 0U;
  } else if (s_recovering_speed == RECOVERY_SPEED_STABILIZE) {
    if (s_pressed < TRK_CROSS_ON && (s_bitmap & TRK_RECOVERY_CENTER_MASK) &&
        fabsf(err) <= TRK_RECOVERY_CENTER_ERR) {
      s_recovery_stable_mm += moved_mm;
      if (s_recovery_stable_ticks < TRK_RECOVERY_STABLE_TICKS) ++s_recovery_stable_ticks;
    } else {
      s_recovery_stable_mm = fmaxf(0.0f, s_recovery_stable_mm - moved_mm);
      if (s_recovery_stable_ticks > 0U) --s_recovery_stable_ticks;
    }
  }
}

static void start_sway_search(uint32_t now)
{
  speed_brake_hold(0U);
  s_p4_on = 0U;
  s_p4_damp = 0U;
  s_lost_ms = 0U;
  s_relost = 0U;
  s_sway_leg_start = now;
  s_sway_search_start = now;
  s_sway_search_mm = 0.0f;
  s_sway_last_left = odom_left_counts();
  s_sway_last_right = odom_right_counts();
  s_sway_heading = imu_heading();
  s_sway_have_heading = imu_online() && imu_calibrated();
  s_sway_leg_angle = fminf(s_sway_angle, TRK_SWAY_START_DEG);
  s_sway_base_mps = sway_search_speed(now);
  s_sway_dir = -s_last_dir;
  ++s_recovery_entries[TRK_LOSS_SWAY];
  s_sway_turns = 0U;
  s_sway_line_ticks = 0U;
  s_sway_blind_ticks = 0U;
  s_sway_hits = 0U;
  printf("TRK: 摆动找线（±%.0f° 起，%.2f m/s）\r\n", (double)s_sway_leg_angle,
         (double)s_sway_base_mps);
}

static race_stop_reason_t sway_stop_reason(uint32_t now)
{
  if ((uint32_t)(now - s_sway_search_start) >= TRK_SWAY_SEARCH_MAX_MS) return RACE_STOP_SWAY_TIMEOUT;

  int32_t left = odom_left_counts();
  int32_t right = odom_right_counts();
  s_sway_search_mm += (fabsf((float)left - s_sway_last_left) +
                       fabsf((float)right - s_sway_last_right)) * (500.0f / SPD_COUNTS_PER_MPS);
  s_sway_last_left = left;
  s_sway_last_right = right;
  if (s_sway_search_mm >= TRK_SWAY_SEARCH_MAX_MM) return RACE_STOP_SWAY_DISTANCE;
  return RACE_STOP_NONE;
}

static uint8_t sway_tick(uint32_t now, float err)
{
  race_stop_reason_t reason = sway_stop_reason(now);
  if (reason != RACE_STOP_NONE) {
    race_note_stop(reason);
    s_sway_braking = 1U;
    s_sway_brake_start = now;
    ++s_p4_fail;
    speed_set_both(0.0f);
    speed_brake(1U);
    return 0U;
  }
  s_last_err = err;
  uint8_t bits = track_bitmap();
  uint8_t seeing_line = !s_lost && bits && track_channel_count() < TRK_CROSS_ON;
  uint8_t centered = seeing_line && (bits & TRK_P4_MID_MASK) && fabsf(err) <= TRK_SWAY_CENTER_ERR;
  if (centered) ++s_sway_hits;
  else s_sway_hits = 0U;
  uint8_t have_heading = imu_online() && imu_calibrated();
  if (have_heading != s_sway_have_heading) {
    s_sway_have_heading = have_heading;
    s_sway_heading = imu_heading();
    s_sway_leg_start = now;
    s_sway_turns = 0U;
  }
  if (seeing_line) {
    s_sway_blind_ticks = 0U;
    if (s_sway_line_ticks < TRK_SWAY_LINE_TICKS) {
      if (++s_sway_line_ticks == TRK_SWAY_LINE_TICKS) {
        printf("TRK: 摆动扫到线，减速收角\r\n");
      }
    }
  } else if (s_sway_line_ticks < TRK_SWAY_LINE_TICKS ||
             ++s_sway_blind_ticks >= TRK_SWAY_LINE_HOLD_TICKS) {
    s_sway_line_ticks = 0U;
  }

  float yaw_rate = have_heading ? imu_yaw_rate() : 0.0f;
  float base = fminf(s_sway_base_mps, sway_search_speed(now));
  float ratio;
  if (s_sway_line_ticks >= TRK_SWAY_LINE_TICKS) {
    /* 借鉴自旋找回的分级捕获。外侧见线后减小前冲，居中时优先压住偏航。 */
    base = fminf(base, fmaxf(TRK_SWAY_CAPTURE_MIN_MPS, base * TRK_SWAY_CAPTURE_SPEED_RATIO));
    float line_steer = seeing_line && !centered ? err : 0.0f;
    ratio = line_steer + TRK_SWAY_YAW_DAMP * yaw_rate;
    if (s_sway_hits >= TRK_SWAY_CENTER_TICKS) {
      s_sway_dir = 0;
      s_white_ticks = 0U;
      s_loss_episode = TRK_LOSS_STOP;
      s_p4_ok++;
      hold_recovery_speed(base);
      track_resume_after_avoidance(0.0f);
      printf("TRK: 摆动找到线，交回巡线\r\n");
      return 1U;
    }
  } else {
    float predicted = imu_heading() - s_sway_heading + yaw_rate * TRK_SWAY_YAW_LOOKAHEAD_S;
    uint32_t leg_ms = have_heading ? s_lost_stop : TRK_SWAY_BLIND_TURN_MS;
    if ((have_heading && (float)s_sway_dir * predicted >= s_sway_leg_angle) ||
        (uint32_t)(now - s_sway_leg_start) >= leg_ms) {
      s_sway_dir = -s_sway_dir;
      s_sway_leg_start = now;
      if (have_heading && ++s_sway_turns == 2U) {
        float next = fminf(s_sway_angle, s_sway_leg_angle + TRK_SWAY_STEP_DEG);
        if (next > s_sway_leg_angle) printf("TRK: 摆动扩大到 ±%.0f°\r\n", (double)next);
        s_sway_leg_angle = next;
        s_sway_turns = 0U;
      }
    }
    ratio = have_heading ? (predicted - (float)s_sway_dir * s_sway_leg_angle) / s_sway_leg_angle :
                           -(float)s_sway_dir;
  }

  /* 减小前进速度后保留差速请求，再限幅让两轮保持前转。 */
  float steer_limit = 0.8f * base;
  float steer = fmaxf(-steer_limit, fminf(steer_limit, s_sway_base_mps * ratio));
  s_steer_prev = steer;
  speed_set_target(SPD_WHEEL_L, (base + steer) * SPD_COUNTS_PER_MPS);
  speed_set_target(SPD_WHEEL_R, (base - steer) * SPD_COUNTS_PER_MPS);
  return 0U;
}

static track_loss_mode_t effective_loss_mode(uint32_t now)
{
  if (s_sway_dir) return TRK_LOSS_SWAY;
  if (s_loss_mode != TRK_LOSS_AUTO) return s_loss_mode;
  if (s_p4_on || s_p4_damp) return s_loss_episode;

  uint8_t imu_ready = imu_online() && imu_calibrated();
  float yaw = imu_ready ? fabsf(imu_yaw_rate()) : 0.0f;
  if (!s_lost) {
    /* 巡线已连续请求转弯时，即使车身偏航尚未跟上，也保留弯道证据。 */
    float base = auto_track_speed(s_base, now);
    float steer_ratio = fabsf(s_steer_prev) / (base * TRK_LOSS_TURN_STEER_RATIO);
    float evidence = fminf(2.0f, fmaxf(yaw / TRK_LOSS_TURN_YAW_DPS, steer_ratio));
    s_track_turn_evidence += 0.25f * (evidence - s_track_turn_evidence);
    s_loss_episode = TRK_LOSS_STOP;
  } else if (s_loss_episode == TRK_LOSS_STOP) {
    s_loss_episode = imu_ready && (yaw >= TRK_LOSS_TURN_YAW_DPS || s_track_turn_evidence >= 1.0f)
      ? TRK_LOSS_SPIN : TRK_LOSS_SWAY;
  }
  return s_loss_episode;
}

static float sprint_curve_limit(float straight, float raw_error, float yaw_rate, float dt)
{
  if (s_pressed >= TRK_CROSS_ON) {
    /* 横带缺少横向信息，沿用当前限速，重新确认出弯。 */
    s_curve_edge_ticks = s_curve_yaw_ticks = s_curve_straight_ticks = 0U;
    return s_track_target_mps;
  }
  /* 保留偏航率符号做低通，直道上来回纠偏不会累积成过弯证据。 */
  s_curve_yaw += dt / (TRK_CURVE_YAW_FILTER_S + dt) * (yaw_rate - s_curve_yaw);
  float edge = fabsf(raw_error);
  float yaw = fabsf(s_curve_yaw);
  if (s_curve_active) {
    if ((s_bitmap & TRK_RECOVERY_CENTER_MASK) && edge <= TRK_CURVE_CENTER_ERR && yaw <= TRK_CURVE_YAW_EXIT_DPS) {
      if (++s_curve_straight_ticks >= TRK_CURVE_EXIT_TICKS) {
        s_curve_active = 0U;
        s_curve_edge_ticks = s_curve_yaw_ticks = s_curve_straight_ticks = 0U;
        printf("TRK: KEY2 确认直道，恢复冲刺\r\n");
      }
    } else {
      s_curve_straight_ticks = 0U;
    }
  } else {
    /* 中间还能看到线时，普通纠偏靠偏航率确认；较强的外移直接限速。 */
    uint8_t off_center = (s_bitmap & TRK_RECOVERY_CENTER_MASK) == 0U;
    uint8_t strong_edge = off_center && edge >= TRK_CURVE_STRONG_EDGE_ERR;
    int8_t side = off_center && edge >= TRK_CURVE_EDGE_ERR ? (raw_error > 0.0f ? 1 : -1) : 0;
    s_curve_edge_ticks = side == 0 ? 0U : (side == s_curve_edge_side ? s_curve_edge_ticks + 1U : 1U);
    s_curve_edge_side = side;
    s_curve_yaw_ticks = yaw >= TRK_CURVE_YAW_ENTER_DPS ? s_curve_yaw_ticks + 1U : 0U;
    uint8_t edge_turn = strong_edge || s_curve_edge_ticks >= TRK_CURVE_EDGE_TICKS;
    if (edge_turn || s_curve_yaw_ticks >= TRK_CURVE_YAW_TICKS) {
      s_curve_active = 1U;
      printf("TRK: KEY2 入弯限速（%s）\r\n", edge_turn ? "灰度" : "偏航率");
    }
  }
  return s_curve_active ? s_base : straight;
}

static uint8_t sprint_fast_tracking(void)
{
  return track_sprint_test() && !s_recovering_speed &&
         (auto_stage() == 0U || auto_stage() == 8U);
}

static uint8_t key2_corner_ahead(float raw_error)
{
  int8_t side = 0;
  if (track_sprint_test() && auto_stage() == 0 && !s_recovering_speed &&
      !track_recovery_active() && !s_lost && s_pressed < TRK_CROSS_ON) {
    uint8_t outer = s_bitmap & (TRK_KEY2_CORNER_LEFT_MASK | TRK_KEY2_CORNER_RIGHT_MASK);
    if (outer && !(outer & TRK_KEY2_CORNER_RIGHT_MASK) && raw_error <= -TRK_CURVE_EDGE_ERR)
      side = -1;
    if (outer && !(outer & TRK_KEY2_CORNER_LEFT_MASK) && raw_error >= TRK_CURVE_EDGE_ERR)
      side = 1;
  }
  uint8_t confirmed = side != 0 && side == s_key2_corner_side;
  s_key2_corner_side = side;
  return confirmed;
}

static float track_target(float raw_error, float dt, uint32_t now)
{
  if (!s_sprint && !s_recovering_speed) return s_base;
  float limit = s_base;
  uint8_t yaw_ready = imu_online() && imu_calibrated();
  float yaw_rate = yaw_ready ? imu_yaw_rate() : 0.0f;
  float yaw = fabsf(yaw_rate);
  if (s_sprint) {
    float cruise = track_sprint_speed();
    const char *tof_reason;
    float tof_limit = auto_approach_speed_limit(cruise, s_base, now, &tof_reason);
    float curve_limit = track_sprint_test() ? cruise :
                        sprint_curve_limit(cruise, raw_error, yaw_rate, dt);
    if (!track_sprint_test()) {
      /* 只在主限速来源切换时记录，留出迟滞避免反复刷串口。 */
      float difference = curve_limit - tof_limit;
      if (!s_sprint_tof_limited && difference >= 0.05f) {
        s_sprint_tof_limited = 1U;
        printf("TRK: KEY2 ToF 限速 %.2f m/s\r\n", (double)tof_limit);
      } else if (s_sprint_tof_limited && difference <= 0.02f) {
        s_sprint_tof_limited = 0U;
        printf("TRK: KEY2 ToF 已退出主限速\r\n");
      }
    }
    limit = fminf(tof_limit, curve_limit);
  }

  if (s_recovering_speed == RECOVERY_SPEED_STABILIZE) {
    limit = fminf(limit, fminf(s_base, s_recovery_speed_mps));
    if (s_recovery_stable_ticks >= TRK_RECOVERY_STABLE_TICKS && s_recovery_stable_mm >= TRK_RECOVERY_STABLE_MM &&
        yaw_ready && yaw <= TRK_RECOVERY_ACCEL_YAW_DPS)
      s_recovering_speed = RECOVERY_SPEED_RAMP;
  }
  if (s_recovering_speed && (!yaw_ready || yaw > TRK_RECOVERY_ACCEL_YAW_DPS))
    limit = fminf(limit, s_track_target_mps);

  /* 实体 KEY2 正常巡线只用轮速斜坡。回线 ⑧ 仍由 auto_track_speed 控制提速。 */
  if (sprint_fast_tracking()) {
    s_track_target_mps = limit;
    return limit;
  }

  /* 限速下降立即提交，解除限速时逐拍提速。 */
  float accel = s_sprint && auto_stage() == 0 && (track_sprint_test() || !s_curve_active) &&
                !s_recovering_speed && s_pressed < TRK_CROSS_ON ?
                TRK_SPRINT_STRAIGHT_ACCEL_MPS2 : TRK_TARGET_ACCEL_MPS2;
  if (track_sprint_test() && s_recovering_speed == RECOVERY_SPEED_RAMP)
    accel = TRK_TEST_RECOVERY_ACCEL_MPS2;
  s_track_target_mps = fminf(limit, s_track_target_mps + accel * fminf(dt, 0.020f));
  if (s_recovering_speed == RECOVERY_SPEED_RAMP && s_track_target_mps >= s_base)
    s_recovering_speed = RECOVERY_SPEED_OFF;
  return s_track_target_mps;
}

void track_tick(void)
{
  uint32_t now = bsp_millis();
  float    err, d, steer, base_cps;
  float    lt, rt;
  uint8_t avoiding = auto_avoid_active();

  if (!s_on && !avoiding) return;
  if ((uint32_t)(now - s_t_last) < TRK_PERIOD_MS) return;
  if (s_sway_braking) {
    s_t_last = now;
    if ((fabsf(speed_actual(SPD_WHEEL_L)) <= TRK_SWAY_BRAKE_DONE_CPS &&
         fabsf(speed_actual(SPD_WHEEL_R)) <= TRK_SWAY_BRAKE_DONE_CPS) ||
        (uint32_t)(now - s_sway_brake_start) >= TRK_SWAY_BRAKE_MAX_MS) {
      track_follow(0U);
      auto_enable(0U);
    }
    return;
  }

  {
    float dt = (float)(now - s_t_last) * 0.001f;
    s_t_last = now;
    if (dt < 0.002f) dt = 0.002f;

    track_read_all(s_v);
    err = track_error(s_v);
    float raw_error = err;
    uint8_t corner_ahead = key2_corner_ahead(raw_error);
    if (s_recovering_speed) update_recovery_stability(err, avoiding || track_recovery_active());
    if (!s_lost) s_sprint_white_ticks = 0U;
    else if (s_sprint_white_ticks < TRK_SPRINT_WHITE_TICKS) {
      if (++s_sprint_white_ticks == TRK_SPRINT_WHITE_TICKS &&
          track_sprint_test() && !avoiding && !track_recovery_active())
        printf("TRK: KEY2 连续全白，退出冲刺\r\n");
    }
    uint8_t sprint_lost = s_sprint && s_sprint_white_ticks >= TRK_SPRINT_WHITE_TICKS;
    if (s_sprint && (avoiding || sprint_lost || track_recovery_active())) reset_sprint_curve(1U);
    if (sprint_lost || (s_sprint && avoiding) || (s_recovering_speed && (avoiding || s_lost))) {
      s_track_target_mps = fminf(s_track_target_mps, s_base);
    }

    /* 绕行期间由避障或转向环独占轮速输出，巡线只更新灰度。 */
    if (avoiding) {
      s_err_f = 0.0f;
      s_prev_err = 0.0f;
      s_steer_prev = 0.0f;
      s_last_err = err;
      s_lost_ms = 0U;
      s_seen_ok = 0U;
      s_white_ticks = 0U;
      s_loss_episode = TRK_LOSS_STOP;
      s_track_turn_evidence = 0.0f;
      s_sway_dir = 0;
      s_p4_on = 0U;
      s_p4_damp = 0U;
      s_p4_preb = 0U;
      s_p4_cool = 0U;
      return;
    }

    track_loss_mode_t loss_mode = effective_loss_mode(now);
    if ((s_sprint || s_recovering_speed || loss_mode == TRK_LOSS_SWAY) &&
        s_lost && !track_recovery_active()) {
      /* 确认全白前可能沿用轮速目标，仍执行已施加的限速。 */
      float left = speed_target(SPD_WHEEL_L);
      float right = speed_target(SPD_WHEEL_R);
      float limit_cps = s_track_target_mps * SPD_COUNTS_PER_MPS;
      if (loss_mode == TRK_LOSS_SWAY)
        limit_cps = fminf(limit_cps, sway_search_speed(now) * SPD_COUNTS_PER_MPS);
      float mean_cps = 0.5f * (left + right);
      if (mean_cps > limit_cps) {
        float scale = limit_cps / mean_cps;
        speed_set_target(SPD_WHEEL_L, left * scale);
        speed_set_target(SPD_WHEEL_R, right * scale);
      }
    }
    if (loss_mode != TRK_LOSS_SPIN) {
      if (s_sway_dir != 0) {
        if (!sway_tick(now, err)) return;
      } else if (s_lost) {
        /* 摆动模式已先降速；连续全白达到门槛后才开始找线。 */
        uint8_t confirm = loss_mode == TRK_LOSS_SWAY ? TRK_SWAY_LOST_TICKS : TRK_NO_SPIN_LOST_TICKS;
        if (++s_white_ticks >= confirm) {
          if (loss_mode == TRK_LOSS_SWAY) {
            start_sway_search(now);
            sway_tick(now, err);
          } else {
            ++s_recovery_entries[TRK_LOSS_STOP];
            race_note_stop(RACE_STOP_LINE_WHITE);
            track_follow(0U);
            printf("TRK: 连续 %u 拍全白，已停车\r\n", (unsigned)confirm);
          }
        }
        return;
      }
      s_white_ticks = 0U;
    }

    /* 🔴 乙：P4 冷却倒计时（每拍减 10 ms；只在冷却期结束时归零）。
     *    作用见 TRK_P4_COOL_MS 的说明：交接瞬间挡 80 ms，避免车身晃动把 P4 切回来。*/
    if (s_p4_cool > 10U) s_p4_cool -= 10U;
    else                 s_p4_cool  = 0U;

    /* 🔴🔴 2026-10-06 晚（用户点破"进线分级制动"）：**捕获确认后的二级制动 = 对称阻尼**。
     *    用户方案原话：「中间 4 路连续命中确认退出时，立即执行 1~2 拍主动制动」。
     *    做法：`speed_set_both(0)` + `speed_brake(1)`
     *      ⇒ 速度环输出 `out = −Kp × 实测转速`，对两轮**各自反向出力**；
     *        自旋时两轮转速一正一反 ⇒ 这一项把**角速度**刹到 0（车停转）。
     *    ⚠️⚠️ 原来这里用 `speed_brake_hold()`（倒挡式）是**错的**：它按"每轮各自实测转速
     *      的反方向"写目标 ⇒ L=−|pv| / R=+|pv| ⇒ **把自旋整个转反**（等于反向再转一圈），
     *      反向旋转惯性交回巡线 ⇒ 就是用户看到的"3~4 次摆头"。
     *    ⚠️ 也不能"目标 0 + 关制动" —— 那是断电滑行（实测轮子还在 4800 counts/s 转）。
     *    ⚠️ 计数改成**拍数**：原来 `if (x > 10) x -= 10 else x = 0` 在 20 ms 时只生效 1 拍
     *      （20→10 刹一拍、10→0 就放手），注释却写"2 拍" —— 这是本次修的另一个 bug。
     *    ⚠️ 最后一拍**不 return**：本拍就把控制权交回巡线（治"多滑行一拍"）。*/
    if (s_p4_damp > 0U) {
      speed_set_both(0.0f);          /* 目标 0（不驱动）+ 制动模式 ⇒ 阻尼 */
      speed_brake(1);
      s_p4_damp--;
      if (s_p4_damp > 0U) return;    /* 还有阻尼拍 ⇒ 本拍不跑巡线 */
      speed_brake(0);                /* 最后一拍：关制动，落下去交回巡线 */
    }

    if (loss_mode == TRK_LOSS_SPIN && s_p4_on == 0U) {
      if (!s_lost) {
        s_white_ticks = 0U;
      } else {
        if (s_white_ticks < s_spin_lost_ticks) s_white_ticks++;
        /* 短暂全白沿用上一拍轮速，达到拍数后才启动原 P4。 */
        if (s_white_ticks < s_spin_lost_ticks || s_p4_cool > 0U) return;
        s_white_ticks = 0U;
      }
    }

    /* 🔴🔴 丢线检测**提到最前面、每拍都跑**（2026-10-06 修的 bug）：
     *    原来它写在 "else（正常巡线）" 分支里，而"全黑带 / 航向锁"那两支是
     *    **提前 return** 的 ⇒ 车压在全黑带上或正在锁航向时，`s_lost` 根本不更新、
     *    丢线计时也不累积 ⇒ **那几拍丢线保护等于不存在**（实测：0.45 m/s 脱线时
     *    遥测一直打 0x00，但保护没动作，是我从日志里才看出来的）。
     *    自旋分支全白时累积；固定 MN1 超时或反复丢线就停车。*/
    /* 🔴🔴 2026-10-06 晚（"进线分级"成立的前提）：**P4 进行中不做"重新获得线"的记账**。
     *   为什么：P4 期间"外侧触线"不再交接（见下面 P4 的进入条件），自旋扫线必然出现
     *   "丢 → 外线碰到 → 又丢"的反复；照旧把"连续 3 拍有线"记成一次 relost，
     *   5 次就触发"丢线反复 5 次 ⇒ 停车" —— 这正是之前实测里 P4 一次都没触发就停车的原因。
     *   P4 有自己的预算：100° 累计角 + 1500 ms 累计丢线（s_lost_ms 照常累积，
     *   只是不再因为"碰到一下"被清零）。*/
    if ((s_lost_ms != 0U) && (s_p4_on == 0U)) {
      /* 🔴🔴 2026-10-06 修：**"找回"必须去抖，不能单拍就算**。
       *    bug 原貌：`s_lost` 是单拍判定（8 路全白=丢、有一路压线=不丢）
       *    ⇒ 只要灰度偶发读到"压线"（光照/地板缝/线边缘/自旋扫过附近的东西），
       *      就被记成"找回了一次" ⇒ **离线+自旋时 1 秒内能抖出 5 次**，
       *      直接触发"丢线反复 5 次"保护停车（实测：车明明离线，1 秒就报反复 5 次）。
       *    现在：要有线**连续 TRK_P4_HIT_N 拍（30 ms）**才算真的找回。
       *    （同样今天给"黑横带"和"P4 捕获"都加过 3 拍去抖，这条是漏网的。）*/
      if (s_lost) {
        s_seen_ok = 0U;                     /* 这一拍又丢了 ⇒ 找回计数归零 */
      } else {
        if (s_seen_ok < 255U) s_seen_ok++;
        if (s_seen_ok == TRK_P4_HIT_N) {    /* 刚好达到 3 拍时记一次（不是每拍都记）*/
          s_lost_ms = 0;
          if (s_relost < 255U) s_relost++;
        }
      }
    }
    if (s_lost) {
      s_lost_ms += (uint32_t)(dt * 1000.0f);
      if (s_lost_ms > s_lost_stop || s_relost >= TRK_RELOST_MAX) {
        printf("TRK: 自旋未稳定回线（全白 %lu ms，反复 %u 次）\r\n",
               (unsigned long)s_lost_ms, (unsigned)s_relost);
        if (s_loss_mode == TRK_LOSS_SPIN) {
          ++s_p4_fail;
          race_note_stop(s_relost >= TRK_RELOST_MAX ? RACE_STOP_RELOST : RACE_STOP_LINE_TIMEOUT);
          track_follow(0U);
          auto_enable(0U);
        } else {
          start_sway_search(now);
          sway_tick(now, err);
        }
        return;
      }
    } else {
      /* 长时间一直有线 ⇒ 反复次数按 1 次/5 秒 衰减（正常跑不会被误停）*/
      if (s_relost > 0U) {
        if (s_ok_t0 == 0U) s_ok_t0 = now;
        else if ((uint32_t)(now - s_ok_t0) > TRK_RELOST_DECAY_MS) {
          s_ok_t0 = now;
          s_relost--;
        }
      } else {
        s_ok_t0 = 0U;
      }
    }

    /* 🔴🔴 2026-10-06 晚（用户点破"进线分级制动"）：**P4 的进入条件改了**。
     *    原来：`if (s_lost)` —— 自旋扫线时**最外侧 X1/X8 一定先碰到线**，这一拍 `s_lost`
     *          就变 false ⇒ 直接跳出 P4、把控制权丢回巡线 ⇒ ① 车身还带着自旋惯性、
     *          ② 巡线面对 ±0.77 的大偏差 ⇒ 猛打舵 ⇒ **摆头/超调**（3~4 次摆头就是这么来的）。
     *    现在：`if (s_lost || s_p4_on)` —— 只要还没被"中间 4 路连续 3 拍"确认捕获，
     *          **一直由 P4 掌控**；外侧触线只触发**一级（蠕动进线）**，不交接。
     *    ⚠️ 这是"分级"能成立的前提：一级、二级都必须还在 P4 手里。*/
    if (s_lost || (s_p4_on != 0U)) {
      /* 🔴 P4 脱线找回：原地自旋扫线（见文件上方 TRK_P4_* 的说明）。
       *    ⚠️ 必须在"算出 err/steer 之前"接手并 return —— 自旋期间**不跑巡线 PID**。
       *    退出判据：甲 3 拍去抖（中间 4 路）+ 二级阻尼（TRK_P4_DAMP_TICKS）+ 乙 80 ms 冷却。*/
      /* 乙：冷却期内**不进入** P4 —— 把控制权让给巡线环 80 ms，
       *    否则交接后车身一晃就又被切回自旋（那正是"右转又左转"的成因）。
       *    ⚠️ 只挡"新进入"：已经在跑的 P4（s_p4_on）不受冷却影响。*/
      if (s_lost && (s_p4_cool > 0U))
        return;
      /* ---- P4 状态机（甲 3 拍去抖 + 乙 80 ms 冷却，2026-10-06 用户定）----
       * 为什么需要这两条：自旋扫线时黑线会**一次次扫过探头**，若"扫到就算找到"，
       * P4 会被切成无数小段 ⇒ 100° 的预算被"看-丢"反复透支
       * （用户实测：100° 停在第二个直角、200° 停在第三个 ⇒ 跨弯累加）。*/
      if (!s_p4_on) {                   /* 本轮自旋：每次进入都清零预算 + 记下当前航向 */
        s_p4_on   = 1U;
        ++s_recovery_entries[TRK_LOSS_SPIN];
        if (s_loss_mode == TRK_LOSS_AUTO) printf("TRK: 转弯中丢线，选择自旋找线\r\n");
        /* 🔴 出线前制动：**跟速度成比例**（前冲动能 ∝ v²）。
         *   时长 = 基准 30 ms + 100 × (base − 0.25)，上限 120 ms
         *   0.25 → 30 ms · 0.45 → 50 ms · 0.65 → 70 ms。
         *   为什么必须动态：0.65 档用固定 30 ms 时实测"冲出去了"（动能是 0.45 档的 2.1 倍）。*/
        {
          float entry_mps = s_base;
          if (s_sprint) {
            float measured = (speed_actual(SPD_WHEEL_L) + speed_actual(SPD_WHEEL_R)) *
                             (0.5f / SPD_COUNTS_PER_MPS);
            entry_mps = fmaxf(entry_mps, measured);
          }
          float extra = entry_mps - 0.25f;
          uint32_t pb;
          if (extra < 0.0f) extra = 0.0f;
          pb = (uint32_t)TRK_P4_PREBRAKE_MS + (uint32_t)(TRK_P4_PREBRAKE_K * extra / 1.0f);
          if (pb > TRK_P4_PREBRAKE_MAX) pb = TRK_P4_PREBRAKE_MAX;
          s_p4_preb = (uint16_t)pb;
        }
        s_p4_hit  = 0U;
        s_p4_s1   = 0U;     /* 🔴 一级锁存：每轮清零 */
        s_p4_pos  = 0.0f;
        s_p4_prev = imu_heading();
      }
      /* 🔴🔴 出线后的**反向制动**（用户 2026-10-06 要求："得反向制动一下"）。
       *   做法：制动期间**只有这一段写目标**（自旋/巡线都被 return 挡住），
       *         目标 = 反向追一个反向速度（speed_brake_hold 内部按实测转速算）。
       *   为什么不能写 0：目标 0 ⇒ 速度环"不驱动"（out=0）⇒ **断电滑行**，不是刹车。
       *   为什么不用"每拍写 0"：那是上一版的错，看起来就是"完全没变"。*/
      if (s_p4_preb > 0U) {
        if (s_p4_preb > 10U) s_p4_preb -= 10U;
        else                 s_p4_preb  = 0U;
        speed_brake_hold(1);              /* 反向急刹（内部绕过斜坡） */
        /* 🔴 **刹到"真的慢了"才放手**（不是固定 70 ms 到点就转）：
         *   实测两侧轮速都 < 800 counts/s（≈0.11 m/s）就提前结束制动，
         *   否则一直刹到时间上限。这样 0.45 档会很快放手、0.65 档会刹够。*/
        uint8_t wheels_slow = fabsf(speed_actual(SPD_WHEEL_L)) < 800.0f &&
                              fabsf(speed_actual(SPD_WHEEL_R)) < 800.0f;
        if (wheels_slow) {
          s_p4_preb = 0U;
        }
        if (s_p4_preb > 0U) return;
        speed_brake_hold(0);
        speed_set_target(SPD_WHEEL_L, 0.0f);
        speed_set_target(SPD_WHEEL_R, 0.0f);
        /* KEY2 确认两轮已慢下来后直接交给自旋，制动超时仍按原节奏交接。 */
        if (!track_sprint_test() || !wheels_slow) return;
      }
      {
        /* 增量累加 + **环形规范化**（防 0°/360° 与 ±180° 折返处出现 355° 的假跳变）。
         * 本车的 imu_heading() 是自由累加值、目前不会折返，但那是实现细节、
         * 不是 imu.h 的约定 ⇒ 这里按最坏情况防御。*/
        float hdg  = imu_heading();
        float diff = hdg - s_p4_prev;
        while (diff >  180.0f) diff -= 360.0f;
        while (diff < -180.0f) diff += 360.0f;
        s_p4_pos += fabsf(diff);
        s_p4_prev = hdg;
      }
      if (s_p4_pos > s_p4_maxdeg && !(track_bitmap() & TRK_P4_MID_MASK)) {
        printf("TRK: P4 自旋 %.0f° 仍未找到线\r\n", (double)s_p4_pos);
        if (s_loss_mode == TRK_LOSS_SPIN) {
          ++s_p4_fail;
          race_note_stop(RACE_STOP_SPIN_ANGLE);
          track_follow(0U);
          auto_enable(0U);
        } else {
          start_sway_search(now);
          sway_tick(now, err);
        }
        return;
      }
      {
        /* 🔴 自旋差速：**锁死 0.13 m/s**（用户 2026-10-06 定），不再跟基础速度成比例。
         *   要改就改 TRK_P4_SPIN_MPS 这一个数（别再加"随速度变"的逻辑 —— 那正是
         *   0.45 档 ±0.27 m/s 太猛、一转就甩出去的来源）。
         * 🔴🔴 2026-10-06 晚（用户方案"外侧触线分级制动"）：加**一级 = 蠕动进线**。
         *   判据：最外侧 2 路（X1/X8，掩码 TRK_P4_OUT_MASK）碰到黑线、**且中间 4 路还没
         *   连续确认** ⇒ 说明线已经贴在探头边缘、只差一点就进中间 ⇒ 差速从 0.13 降到
         *   0.11（TRK_P4_SPIN_S1_MPS），**抑制超调动能**：否则会带着角速度冲过线，
         *   冲过去就得再转一圈回来 —— 那就是"摆头"的机械来源。
         *   ⚠️ 一级**锁存**（s_p4_s1）：本轮一旦进过一级就保持蠕动，直到捕获/放弃。*/
        uint8_t bits = track_bitmap();
        float   mps  = s_p4_spin;
        if ((bits & TRK_P4_OUT_MASK) && (s_p4_hit < TRK_P4_HIT_N))
          s_p4_s1 = 1U;
        if (s_p4_s1 != 0U) mps = s_p4_spin1;
        else if (track_sprint_test())
          mps = fminf(0.60f, mps + TRK_TEST_SPIN_SCAN_BONUS_MPS);
        {
          float sp = mps * SPD_COUNTS_PER_MPS;
          float left = s_last_dir > 0 ? sp : -sp;
          if (track_sprint_test()) {
            float ramp_scale = s_p4_s1 ? 2.0f : TRK_TEST_WHEEL_RAMP_SCALE;
            speed_set_targets_with_ramp(left, -left, ramp_scale);
          } else {
            speed_set_target(SPD_WHEEL_L, left);
            speed_set_target(SPD_WHEEL_R, -left);
          }
        }
      }
      /* 甲：**连续 TRK_P4_HIT_N 拍**都在中间 4 路上才算真捕获（单拍毛刺/扫过不算）*/
      if (track_bitmap() & TRK_P4_MID_MASK) {
        if (s_p4_hit < 255U) s_p4_hit++;
        if (s_p4_hit >= TRK_P4_HIT_N) {
          printf("TRK: P4 找到线（转过 %.0f°，一级=%s）⇒ 阻尼 %u 拍后交回巡线\r\n",
                 (double)s_p4_pos, (s_p4_s1 != 0U) ? "是" : "否",
                 (unsigned)s_p4_damp_n);
          s_p4_on    = 0U;
          s_p4_hit   = 0U;
          s_p4_s1    = 0U;
          s_p4_pos   = 0.0f;                   /* 单次预算彻底清空 */
          s_p4_cool  = TRK_P4_COOL_MS;         /* 乙：给巡线环 80 ms 接管窗口 */
          s_p4_damp  = s_p4_damp_n;             /* 🔴 二级：对称阻尼（拍数运行时可调，见 M G）*/
          s_p4_ok++;
          hold_recovery_speed(TRK_SPIN_RECOVERY_MPS);
          /* 🔴 用户 2026-10-06 点破"第二个弯超调严重"的原因 ⇒ 补这两条：
           *    自旋期间车**一直在转**，而巡线环的状态里存着"自旋期间算出来的值"：
           *      · s_err_f      偏差低通（存的是自旋时的旧偏差）
           *      · s_prev_err   微分用（第一拍会算出巨大微分尖峰）
           *      · s_steer_prev 转向斜率（会被"自旋差速"带着慢慢过渡）
           *    不清它们 ⇒ 交接第一拍就按旧状态猛打方向盘 ⇒ 超调 ⇒ 又丢线。
           *    ⚠️ 这两条（刹车 + 清历史）跟"自旋转速怎么控"是**两回事** ——
           *       它们是治"接管瞬间的惯性"，与死区/闭环无关。*/
          s_err_f      = 0.0f;
          s_prev_err   = 0.0f;
          s_steer_prev = 0.0f;
          s_lost_ms    = 0;
        }
      } else {
        s_p4_hit = 0U;                         /* 中间断了就重新计数 */
      }
      return;
    }
    float target_mps = track_target(err, dt, now);
    uint8_t fast_tracking = sprint_fast_tracking();
    /* 走到这里 ⇒ **P4 没在跑、这一拍有线**（丢线/P4 那一支上面已经 return 了）*/
    {
      /* 🔴🔴 2026-10-06 晚：**P4 状态的复位（安全网）**。
       *    自旋扫线时最外侧 X1/X8 先碰到线，原来会"跳出 P4 但不清状态"（State Leak）：
       *    `s_p4_on` 悬空留在 1、角度预算留在上一轮 ⇒ 下一个直角只剩一点预算就报 100° 停车。
       *    ⇒ 现在 P4 的进入条件是 `s_lost || s_p4_on` ⇒ 只要 P4 还在跑就不会走到这里；
       *      能走到这里说明 P4 **确实该交回巡线了** ⇒ 强制复位状态机与角度积分（安全网）。*/
      s_p4_on   = 0U;
      s_p4_hit  = 0U;
      s_p4_s1   = 0U;
      s_p4_pos  = 0.0f;
      /* 注意 s_p4_cool 不在这里清 —— 冷却要照常倒计时，否则交接瞬间又立刻切回 P4 */
      /* 找线/丢线的"人为搜索方向"那段已由 P4 接管，这里不再需要 */
      if (fabsf(err) > 0.02f) s_last_dir = (err > 0.0f) ? 1 : -1;
      /* 一阶低通（EMA）把数字量的台阶抹平成连续量 */
      s_err_f = 0.55f * s_err_f + 0.45f * err;
      err = s_err_f;

      /* 🔴 跑完一圈的判据：数"黑色横带"的**上升沿**（从白变黑才开始数）。
       *    起跑时车就在起始线上 ⇒ 那一条永远不会产生上升沿 ⇒ 自动被忽略。
       *    数到第 3 条（十字 A → 十字 B → 回到起始线）就停车。
       *    ⚠️ **20 ms 去抖**：必须连续 2 拍（2×10 ms）都 ≥TRK_CROSS_ON 才认。
       *       真带子有 9~18 拍，不怕这点延迟；单拍毛刺（地板缝/光照/抖动）被挡掉。*/
      {
        uint8_t n = track_channel_count();
        if (n >= TRK_CROSS_ON) {
          if (s_black_cnt < 255U) s_black_cnt++;
          /* ⚠️ 去抖与边沿必须分开写（我第一版把它们挤在一起，结果**永远数不到**）：
           *    第一版写法是"先 s_black_prev=1，再判 !s_black_prev" ⇒ 第 1 拍就把上升沿
           *    吃掉了，第 2 拍 cnt 够了但 prev 已是 1 ⇒ 条件永不成立。
           *    现在：`s_black_prev` 只在**去抖确认之后**才置 1，边沿判的是"上一条带子"。*/
          if (s_seen_white && !s_black_prev) {
            if (s_black_cnt >= TRK_CROSS_DEBOUNCE) {      /* 连续 2 拍 ≥7 ⇒ 确认是新的一条 */
              s_black_prev = 1U;                          /* 这条带子已计过，等它离开再复位 */
              if (s_cross < UINT16_MAX) ++s_cross;
              printf("TRK: 第 %u 条黑横带（%u 路，偏差 %+.3f）\r\n",
                     (unsigned)s_cross, (unsigned)n, (double)track_error(s_v));
              if (s_cross_stop != 0U && s_cross >= s_cross_stop) {
                race_note_stop(RACE_STOP_FINISH);
                s_finished = 1U;
                track_follow(0);                          /* 关巡线 + 停轮，保留当前横带计数 */
                printf("TRK: 回到起始线 → 已跑完一圈，停车\r\n");
                return;
              }
            }
          }
        } else if (n <= TRK_CROSS_OFF) {
          s_black_cnt  = 0U;                /* 离开带子，准备数下一条 */
          s_black_prev = 0U;
          s_seen_white = 1U;                /* ★ 见过白了，从现在起才开始计数 */
        }
        /* 中间 5~6 路：迟滞区，什么都不做 */
      }
    }

    /* 🔴 P2：全黑带（十字 / 起始线）上 ⇒ **用 IMU 锁航向直穿**，不走巡线环。
     *    判据用"进带子"那一刻的航向；不依赖里程、也不依赖带子多宽。
     *    ⚠️ 没标定 IMU 时航向恒为 0 ⇒ 会乱打舵 ⇒ 那种情况**退回"闭眼直走"**（和以前一样）。*/
    if (track_channel_count() >= TRK_CROSS_ON) {
      if (!s_hdg_lock) {
        s_hdg_lock = 1U;
        s_hdg0     = imu_heading();
        printf("TRK: 进黑带 ⇒ 锁航向 %.1f°（IMU %s）\r\n", (double)s_hdg0,
               imu_calibrated() ? "已标定" : "**未标定，只能闭眼直走**");
      }
      if (imu_calibrated()) {
        float dh = imu_heading() - s_hdg0;
        steer = TRK_CROSS_HDG_K * dh;
        if (steer >  s_steer_max) steer =  s_steer_max;
        if (steer < -s_steer_max) steer = -s_steer_max;
        s_steer_prev = steer;
      } else {
        steer = 0.0f;                 /* 兜底：保持直行（旧行为）*/
        s_steer_prev = 0.0f;
      }
      base_cps = auto_track_speed(target_mps, now) * SPD_COUNTS_PER_MPS;
      if (s_sprint || s_recovering_speed) {
        float base_mps = base_cps / SPD_COUNTS_PER_MPS;
        steer = fmaxf(-base_mps, fminf(base_mps, steer));
      }
      lt = base_cps + steer * SPD_COUNTS_PER_MPS;
      rt = base_cps - steer * SPD_COUNTS_PER_MPS;
      if (lt < 0.0f) lt = 0.0f;
      if (rt < 0.0f) rt = 0.0f;
      if (fast_tracking) {
        speed_set_targets_with_ramp(lt, rt, TRK_TEST_WHEEL_RAMP_SCALE);
      } else {
        speed_set_target(SPD_WHEEL_L, lt);
        speed_set_target(SPD_WHEEL_R, rt);
      }
      return;
    } else if (s_hdg_lock) {
      s_hdg_lock = 0U;                /* 出带子 ⇒ 交回巡线环（它接着压线跑）*/
      printf("TRK: 出黑带 ⇒ 交回巡线（航向 %.1f°）\r\n", (double)imu_heading());
    }

    /* 🔴 微分项：**丢线时必须置 0**。
     *    丢线时 err 是被人为设成 ±0.44（"沿上次方向找"），那不是测量值；
     *    对它求微分会得到巨大尖峰（d ≈ 44/s），再乘 kd 就是一个离谱的猛打方向，
     *    把车甩得更远 —— 第一次丢线尤其明显（err 从正常值一步跳到 ±0.44）。
     *    没有误差信息的时候就不该有微分，这是原则。*/
    if (s_lost) {
      d = 0.0f;
    } else {
      d = (err - s_prev_err) / dt;
    }
    s_prev_err = err;
    s_last_err = err;

    float base_mps = auto_track_speed(target_mps, now);
    float kp = s_kp;
    if (s_sprint && TRK_SPRINT_MPS > s_base) {
      float measured_mps = (speed_actual(SPD_WHEEL_L) + speed_actual(SPD_WHEEL_R)) *
                           (0.5f / SPD_COUNTS_PER_MPS);
      /* 入弯限速刚生效时，实车仍可能在快档，等轮速降下来再收回增益。 */
      float gain_mps = fmaxf(base_mps, measured_mps);
      float fraction = fminf(1.0f, fmaxf(0.0f, (gain_mps - s_base) / (TRK_SPRINT_MPS - s_base)));
      kp += TRK_SPRINT_KP_BONUS * fraction;
    }
    /* 外侧连续两拍才让位置项提前跟随原始偏差，微分仍使用低通后的偏差。 */
    float position_err = err;
    if (corner_ahead)
      position_err = raw_error > 0.0f ? fmaxf(err, raw_error) : fminf(err, raw_error);
    steer = kp * position_err + s_kd * d;
    /* 🔴 P2.5 陀螺领弯（**修正版**）：横摆率只做**阻尼**，不抢位置环的主导权。
     *  第一版写成 `steer = K·(w_target − w)`，K 同时管"内环响应"和"阻尼"，
     *  一个参数不可能同时满足 ⇒ 实测 K=0.0007 在 0.25 上 3.3 s 就丢线
     *  （w 只要 −400°/s 就把 steer 顶到 ±0.28，超过限幅 0.225）。
     *  现在拆成两项：
     *      kp·err   —— 位置环，负责"该转就转"（保留原来验证过的行为）
     *      −Ky·ω    —— 横摆率阻尼，**车已经在转就把舵收回来** ⇒ 治超调
     *  ⚠️ 符号按**实测**推（发 `D 0.53 0.34` 左转 2 秒，航向 −32°→−254°）：
     *     · steer > 0 = 左转；而 `imu_yaw_rate()` 在**左转时为负**
     *     · 阻尼要的是"ω 一大就把舵压小"：
     *         左转 ω<0 ⇒ 要 steer 变小 ⇒ 加一个**负数** ⇒ 必须 **+Ky·ω**
     *       （写成 `-= Ky·ω` 会变成"越转越加油"，方向反了）
     *  没标定时整个项置 0，退回纯 kp。*/
    if (s_yaw_loop && imu_calibrated()) {
      steer += s_yaw_k * imu_yaw_rate();
    }
    steer = auto_track_steer(steer, target_mps, now);
    if (steer >  s_steer_max) steer =  s_steer_max;
    if (steer < -s_steer_max) steer = -s_steer_max;

    /* 🔴 转向限速：每秒钟最多让转向量变化 TRK_STEER_SLEW（≈2 m/s²）。
     *    这一条是治"画龙"的关键 —— 数字量传感器给出的偏差是台阶，
     *    不限速的话车会一看到偏差就打满方向，然后冲过线再打回来。*/
    {
      float dmax = s_slew * dt;
      if (fast_tracking) dmax *= TRK_TEST_STEER_SLEW_SCALE;
      if (steer > s_steer_prev + dmax) steer = s_steer_prev + dmax;
      if (steer < s_steer_prev - dmax) steer = s_steer_prev - dmax;
      s_steer_prev = steer;
    }

    base_cps = base_mps * SPD_COUNTS_PER_MPS;
    if (s_sprint || s_recovering_speed) {
      steer = fmaxf(-base_mps, fminf(base_mps, steer));
    }
    lt = base_cps + steer * SPD_COUNTS_PER_MPS;
    rt = base_cps - steer * SPD_COUNTS_PER_MPS;

    if (lt < 0.0f) lt = 0.0f;
    if (rt < 0.0f) rt = 0.0f;

    if (fast_tracking) {
      speed_set_targets_with_ramp(lt, rt, TRK_TEST_WHEEL_RAMP_SCALE);
    } else if (s_sprint && auto_stage() == 0 && !s_recovering_speed) {
      speed_set_targets_with_ramp(lt, rt, 1.50f);
    } else {
      speed_set_target(SPD_WHEEL_L, lt);
      speed_set_target(SPD_WHEEL_R, rt);
    }
  }
}
