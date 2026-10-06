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
#include "speed.h"
#include <math.h>
#include <stdio.h>   /* printf：调参/诊断要打数据，必须有（隐性声明是 UB）*/

/* 🔴 2026-10-02 从 5 ms 改成 **10 ms**：
 *    5 ms 与速度环的 10 ms 混在一起时，最小公倍数还是 10 ms ——
 *    两者会挤在同一毫秒里互相推迟，周期开始漂移。
 *    统一到 10 ms 基准后两环永远同时刻触发，**抖动为 0**。
 *    200 Hz → 100 Hz 对巡线毫无损失：1 m/s 时 10 ms 走 1 cm，黑线宽 2 cm。*/
#define TRK_PERIOD_MS     10U       /* 巡线控制周期（与速度环对齐）*/
#define TRK_SETTLE_US     60U       /* 通道切换后的稳定等待（教程要求 ≥50 µs）*/
#define TRK_DARK_MIN      250.0f    /* 单通道至少要比"白"高/低这么多才算压线 */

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
static float    s_err_f = 0.0f;      /* 低通滤波后的偏差 */
static float    s_steer_prev = 0.0f; /* 上一次的转向量（用于限速）*/
static uint8_t  s_on = 0;
static uint32_t s_t_last = 0;
static float    s_prev_err = 0.0f;
static float    s_last_err = 0.0f;
static int8_t   s_last_dir = 1;
static uint8_t  s_lost = 0;
static uint8_t  s_pressed = 0;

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
#define TRK_CROSS_DEBOUNCE 5U  /* 连续几拍 ≥ON 才认（5 拍 = 50 ms 去抖，用户定）*/
#define TRK_CROSS_STOP 3       /* 数到第 3 条黑横带 ⇒ 到终点，停车 */
/* 🔴 P2：压在全黑带（十字/起始线）上时，**用 IMU 锁航向直穿**。
 *    为什么：全黑期间 8 路都没有横向信息 ⇒ `track_error()` 恒为 0 ⇒ 巡线环等于"闭眼"，
 *    进去时是斜的、出来还是斜的（40 cm 的十字按 0.2 m/s 要走 2 秒，够歪掉）。
 *    做法：进带子的那一刻记住航向，带子期间用"航向偏差 × K"当转向量（左右差速纠回来）。
 *    K 的单位是 m/s per 度：K=0.01 ⇒ 差 5° 给 0.05 m/s 差速，±0.18 限幅在 ±18° 处饱和。*/
#define TRK_CROSS_HDG_K    0.010f
#define TRK_CROSS_HDG_CLAMP 15.0f  /* 偏差超过这么多度就放弃纠偏（直着走更安全）*/
static int8_t   s_cross;       /* 已数过几条黑横带 */
static uint8_t  s_black_prev;  /* 上一拍是否已在黑带上（边沿检测用）*/
static uint8_t  s_black_cnt;   /* 连续 ≥ON 的拍数（去抖用）*/
static uint8_t  s_seen_white;  /* 是否见过"白"（离开过黑带）—— 起跑压在起始线上时的保护 */
static uint8_t  s_hdg_lock;    /* 1 = 正在用航向锁穿黑带 */
static float    s_hdg0;        /* 进带子那一刻的航向 */
static uint8_t  s_relost;      /* 丢线后"重新获得"的次数（见 TRK_RELOST_MAX）*/
static uint32_t s_ok_t0;       /* 最近一次"一直有线"的起始时刻（用于衰减）*/

/* ---------------------------------------------------------------- P4 脱线找回
 *  用户定的方案（2026-10-06）：「顺势脱线 ⇒ 状态机介入**原地自旋**」
 *  ① 记忆极性：全白那一瞬间，锁定最后一次有效偏差的符号（s_last_dir）—— 沿用原逻辑
 *  ② 原地自旋：切断巡线 PID，**内侧轮反转**、外侧轮正转（ICR 锁在底盘几何中心，
 *     传感器阵列原地扇形横扫，纵向位移为零 ⇒ 最短路径横切回黑线）
 *     · 用户明确否决"抱死"：抱死的 ICR 在内侧轮接地点，车仍带前向分量走大圆弧，
 *       冲出直角时车头已在赛道边缘，弧线会把探头推得更远甚至出外沿白区。
 *  ③ 双重退出：
 *     · 正反馈捕获：**中间 4 路（X3~X6，掩码 0x3C）任一路重新压上黑线 ⇒ 立刻退出**，
 *       这一拍不再动电机，交给巡线环无缝接管（它下一拍就会算新的偏差）
 *     · 陀螺安全阈值：累计转过 > TRK_P4_MAX_DEG 还没摸到线 ⇒ 紧急刹车
 *       （防止原地陀螺式自旋打转违规）
 *  ⚠️ 没标定 IMU 时航向不可信 ⇒ 只能靠"丢线超时 1500 ms"兜底（不能算转过多少度）。*/
#define TRK_P4_SPIN_K   0.60f      /* 自旋速度 = K × 基础速度（0.25 → 0.15 m/s）。
                                    * ⚠️ 实测：占空比 ~0.10 时**推不动电机（低于死区）**，
                                    *    而 0.15 m/s 换算约 0.11 ⇒ 自旋可能时转时不转、
                                    *    靠打滑，角速度完全不可控（实测报 ~400~500°/s）。*/
/* 🔴 自旋的退出判据改成**时间**（2026-10-06 用户拍板）
 *  为什么放弃"转过多少度"：
 *    · 陀螺角度在这台车上**测不准**：同一份代码，遥测看到"1 秒转 44°"、
 *      而内部计数报"200° / 0.4 秒" ⇒ 差一个数量级，无法互证；
 *    · 用户还连续三次观察到"第三个直角只转一点点"（现象真实，但我核过
 *      `s_p4_pos` 每次进入都清零，理论上不该累积 —— **没能定位，就不再依赖它**）。
 *  时间判据不依赖任何传感器：自旋累计超过 TRK_P4_SPIN_MAX_MS 就放弃。
 *  为什么 2000 ms 够：就算只有 200°/s，2 秒也转过 400°（一整圈多），
 *  足够扫过任何方向的黑线；2 秒还扫不到 ⇒ 车确实离线太远（直角冲出场景）。*/
#define TRK_P4_SPIN_MAX_MS  2000U
#define TRK_P4_MID_MASK     0x3CU  /* 中间 4 路 = X3~X6（bit i 对应 X(i+1)）*/
static uint8_t  s_p4_on;           /* 1 = 正在执行脱线找回 */
static uint32_t s_p4_t0;           /* 本次自旋的起始时刻（每次进入重取）*/
static uint32_t s_lost_ms = 0;

/* 🔴 2026-10-04：从编译期宏改成"默认值 + 运行时变量"（`M L`/`M S` 可改、`Q` 可读）。*/
#define TRK_STEER_MAX_DEF   0.18f    /* 转向量限幅（m/s）—— **现在默认跟基础速度成比例**，
                                      * 见 track_auto_steer_max()：0.9 × s_base
                                      * （0.2 m/s 时正好 0.18，和以前逐字相同）*/
#define TRK_STEER_SLEW_K   24.0f    /* 🔴 2026-10-06：斜率改成**跟基础速度成比例**（slew = K × s_base）。
                                      *    为什么必须是比例：过弯需要的转向量变化率
                                      *    ≈ v/R × 轮距/2 ⇒ **正比于速度**（R≈16.5、轮距≈0.10 时
                                      *    约 15.3/s per m/s）。固定值在低速嫌大、高速嫌小：
                                      *    0.65 m/s 需要 ~10/s，固定 6.0 会"打舵太慢"直接丢线。
                                      *    K=24 是拿实车标定的：用户在 0.25 m/s 上手感最好的是 6.0
                                      *    ⇒ 6.0 / 0.25 = 24。0.45 → 10.8，0.65 → 15.6。
                                      *    ⇒ **换速度不用重测斜率**（kp 仍需每档重调）。*/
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

  for (uint8_t i = 0; i < TRK_CHANNELS; i++) {
#if TRK_BLACK_IS_HIGH
    float dark = (float)v[i];                    /* 黑线 -> 数值高 */
#else
    float dark = 4095.0f - (float)v[i];          /* 黑线 -> 数值低 */
#endif
    sum  += dark;
    wsum += dark * s_w[i];
    if (dark > TRK_DARK_MIN) pressed++;
  }

  s_pressed = pressed;
  /* 8 路都没有压线 = 丢线（注意要按 pressed 判，不能按 sum 判：
   * 全白时每路 ~145，sum ≈ 1160 并不小）*/
  if (pressed == 0) { s_lost = 1; return 0.0f; }
  s_lost = 0;
  return wsum / sum;
}

/* ---------------------------------------------------------------- 巡线闭环 */
void track_follow(uint8_t on)
{
  s_on = on ? 1U : 0U;
  if (s_on) {
    speed_enable(1);
    speed_set_both(s_base * SPD_COUNTS_PER_MPS);
    s_prev_err = 0.0f;
    s_err_f = 0.0f;
    s_steer_prev = 0.0f;
    s_lost_ms = 0;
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
    s_ok_t0      = 0;
    s_p4_on      = 0;      /* 脱线找回（P4）复位 */
    s_p4_t0      = 0;
  } else {
    speed_set_both(0.0f);
    speed_enable(0);
  }
}

uint8_t track_following(void)   { return s_on; }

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

uint8_t track_bitmap(void)
{
  uint8_t bm = 0;
  for (uint8_t i = 0; i < TRK_CHANNELS; i++) {
#if TRK_BLACK_IS_HIGH
    if (s_v[i] > 3000U) bm |= (uint8_t)(1U << i);
#else
    if (s_v[i] < 1000U) bm |= (uint8_t)(1U << i);
#endif
  }
  return bm;
}

void track_tick(void)
{
  uint32_t now = bsp_millis();
  float    err, d, steer, base_cps;
  float    lt, rt;

  if (!s_on) return;
  if ((uint32_t)(now - s_t_last) < TRK_PERIOD_MS) return;

  {
    float dt = (float)(now - s_t_last) * 0.001f;
    s_t_last = now;
    if (dt < 0.002f) dt = 0.002f;

    track_read_all(s_v);
    err = track_error(s_v);

    /* 🔴🔴 丢线检测**提到最前面、每拍都跑**（2026-10-06 修的 bug）：
     *    原来它写在 "else（正常巡线）" 分支里，而"全黑带 / 航向锁"那两支是
     *    **提前 return** 的 ⇒ 车压在全黑带上或正在锁航向时，`s_lost` 根本不更新、
     *    丢线计时也不累积 ⇒ **那几拍丢线保护等于不存在**（实测：0.45 m/s 脱线时
     *    遥测一直打 0x00，但保护没动作，是我从日志里才看出来的）。
     *    现在：不管处于哪种模式，只要"8 路全白"就累积；超时/反复次数超限就停车。*/
    if (s_lost_ms != 0U) {
      /* 这一拍刚从丢线恢复 ⇒ "重新获得"计数 +1（见 TRK_RELOST_MAX）*/
      if (!s_lost) {
        s_lost_ms = 0;
        if (s_relost < 255U) s_relost++;
      }
    }
    if (s_lost) {
      s_lost_ms += (uint32_t)(dt * 1000.0f);
      if (s_lost_ms > s_lost_stop) {
        speed_set_both(0.0f);
        speed_enable(0);
        s_on = 0;
        printf("TRK: 丢线超过 %u ms，已停车\r\n", (unsigned)s_lost_stop);
        return;
      }
      /* 累计保护：丢线"重新获得"太多次（每次摸到线都会把上面的计时器清零）
       * ⇒ 判定已经追不回线，直接停车。*/
      if (s_relost >= TRK_RELOST_MAX) {
        speed_set_both(0.0f);
        speed_enable(0);
        s_on = 0;
        printf("TRK: 丢线反复 %u 次追不回来 ⇒ 停车\r\n", (unsigned)s_relost);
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

    if (s_lost) {
      /* 🔴 P4 脱线找回：原地自旋扫线（见文件上方 TRK_P4_* 的说明）。
       *    ⚠️ 必须在"算出 err/steer 之前"接手并 return —— 自旋期间**不跑巡线 PID**。
       *    退出判据：**时间**（不再用陀螺度数，理由见 TRK_P4_SPIN_MAX_MS 的注释）。*/
      if (!s_p4_on) {                   /* 刚脱线：记下起始时刻 */
        s_p4_on = 1U;
        s_p4_t0 = now;
      }
      if ((uint32_t)(now - s_p4_t0) > TRK_P4_SPIN_MAX_MS) {   /* 转够了还没找到 ⇒ 放弃 */
        speed_set_both(0.0f);
        speed_enable(0);
        s_on = 0;
        s_p4_on = 0U;
        printf("TRK: P4 自旋 %u ms 仍未找到线 ⇒ 停车\r\n", (unsigned)TRK_P4_SPIN_MAX_MS);
        return;
      }
      {
        float sp = TRK_P4_SPIN_K * s_base * SPD_COUNTS_PER_MPS;
        if (s_last_dir > 0) {                  /* 线在左边 ⇒ 左转 ⇒ 右轮反转 */
          speed_set_target(SPD_WHEEL_L,  sp);
          speed_set_target(SPD_WHEEL_R, -sp);
        } else {                               /* 线在右边 ⇒ 右转 ⇒ 左轮反转 */
          speed_set_target(SPD_WHEEL_L, -sp);
          speed_set_target(SPD_WHEEL_R,  sp);
        }
      }
      if (track_bitmap() & TRK_P4_MID_MASK) {  /* ★ 中间 4 路摸到线 ⇒ 立刻交回巡线 */
        s_p4_on = 0U;
        printf("TRK: P4 找到线（用了 %u ms）⇒ 交回巡线\r\n",
               (unsigned)(now - s_p4_t0));
      }
      return;
    }
    /* 走到这里 ⇒ **这一拍是有线的**（丢线那支上面已经 return 了）*/
    {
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
              s_cross++;
              printf("TRK: 第 %d 条黑横带（%u 路，偏差 %+.3f）\r\n",
                     (int)s_cross, (unsigned)n, (double)track_error(s_v));
              if (s_cross >= TRK_CROSS_STOP) {
                track_follow(0);                          /* 关巡线 + 停轮（里面清计数）*/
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
      base_cps = s_base * SPD_COUNTS_PER_MPS;
      lt = base_cps + steer * SPD_COUNTS_PER_MPS;
      rt = base_cps - steer * SPD_COUNTS_PER_MPS;
      if (lt < 0.0f) lt = 0.0f;
      if (rt < 0.0f) rt = 0.0f;
      speed_set_target(SPD_WHEEL_L, lt);
      speed_set_target(SPD_WHEEL_R, rt);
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

    steer = s_kp * err + s_kd * d;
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
    if (steer >  s_steer_max) steer =  s_steer_max;
    if (steer < -s_steer_max) steer = -s_steer_max;

    /* 🔴 转向限速：每秒钟最多让转向量变化 TRK_STEER_SLEW（≈2 m/s²）。
     *    这一条是治"画龙"的关键 —— 数字量传感器给出的偏差是台阶，
     *    不限速的话车会一看到偏差就打满方向，然后冲过线再打回来。*/
    {
      float dmax = s_slew * dt;
      if (steer > s_steer_prev + dmax) steer = s_steer_prev + dmax;
      if (steer < s_steer_prev - dmax) steer = s_steer_prev - dmax;
      s_steer_prev = steer;
    }

    base_cps = s_base * SPD_COUNTS_PER_MPS;
    lt = base_cps + steer * SPD_COUNTS_PER_MPS;
    rt = base_cps - steer * SPD_COUNTS_PER_MPS;

    if (lt < 0.0f) lt = 0.0f;
    if (rt < 0.0f) rt = 0.0f;

    speed_set_target(SPD_WHEEL_L, lt);
    speed_set_target(SPD_WHEEL_R, rt);
  }
}
