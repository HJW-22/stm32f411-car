/**     task.c —— 调度器任务（控制环 / 遥测 / 诊断）+ 任务表
 *
 *  🔴 2026-10-04 从 main.c 拆出来的（main.c 原来 1651 行）。
 *     拆分原则：**命令层 / 任务层 / 初始化**各归各的文件，
 *     跨文件共享的运行时状态统一放 `app.h`（见那里的说明）。
 *
 *  改这个文件之前先看 `交接/控制架构.md`（环结构唯一真相源）。
 */
#include "board.h"
#include "auto.h"
#include "bsp.h"
#include "encoder.h"
#include "odom.h" /* 🔴 P1：里程积分（吃双编码器）*/
#include "esp8266.h"
#include "esp_diag.h" /* W 3/4/5：ESP 复位脚电平诊断（驱动主体保持原版）*/
#include "blackbox.h" /* O 命令：控制环黑匣子 */
#include "finish.h"   /* 终点检测 + 自动掉头（自动调参时不用人手搬车）*/
#include "hmi.h"
#include "imu.h"
#include "speed.h"
#include "tof.h"
#include "track.h"
#include "turn.h"
#include "wifi_config.h"
#include "sched.h"
#include <math.h> /* fabsf：死区自测判"轮子动了没有" */
#include <stdio.h>
#include <stdlib.h>
#include "app.h"

static void task_enc(void) {
  /* 🔴 2026-10-04 第二轮：保护停车的**斜坡**推进（1 ms 一次，见 main.c 的 failsafe_ramp_tick）。
   *    放在最前面：它是"正在停车"，不该被任何东西挡在后面。*/
  failsafe_ramp_tick();

  /* 🔴 2026-10-04 指令看门狗：占空比/期望速度非零，却超时没收到"给动力"的命令 ⇒ 停车 + 上锁。
   *    这是"遥控信号丢了必须停"的兜底 —— 覆盖 WiFi 干扰 / 模块沉默 / 桥接被杀 /
   *    上位机崩溃 / `X` 丢失 / 只到了一半（L 到了 R 没到）。详见 app.h 的说明。
   *    ⚠️ 触发后**上锁**（neutral-first）：上位机必须把两轮回中位才解锁，
   *       否则下一条心跳就能把车重新点着（这就是旧版实测到的"停一下又全速转"）。*/
  /* 🔴 2026-10-05 实测事故（用户："不过这看门狗有问题啊"）：`G 1` 起跑后 **1.5 秒**
   *    就被看门狗停车 + 上锁。日志：`> G 1` → `OK 巡线 ON` → 1.5 s →
   *    `[看门狗] 超过 1500 ms 没收到给动力的命令 → 停车中`。
   *    根因：看门狗靠"有没有收到**给动力的命令**"判活，而自驾模式（巡线 / 避障 /
   *    定角转弯）**本来就没有命令流** —— 轮速目标是车自己算的 ⇒ 必然误杀。
   *    设计上也必须放行：巡线是要在**没有上位机**的情况下跑完赛道的
   *    （`esp_take_link_lost()` 只在"连上过又断开"时才触发，不连不误伤）。
   *    兜底仍在：丢线停 700 ms、防撞阈值、`G 0` / `X` 随时能停。
   *    手动模式（L / R / D / U / V）照旧严格判死 —— 那才是"遥控信号丢了必须停"。*/
  if (track_following() || auto_enabled() || turn_busy()) {
    g_last_cmd_ms = HAL_GetTick();      /* 自驾：由控制环自己喂狗 */
  }

  if (g_wd_ms && !g_wd_tripped && !g_safe_lock) {
    uint8_t busy = (g_duty_l != 0.0f) || (g_duty_r != 0.0f) ||
                   (speed_target(0) != 0.0f) || (speed_target(1) != 0.0f);
    /* 🔴 2026-10-06：**只管串口**。最后一条动力命令来自 WiFi（g_power_src==2）时，
     *    这辆车就不是"串口在开"⇒ 看门狗不管（网页让它动多久就动多久）。*/
    if (busy && (g_power_src == 1U) &&
        ((int32_t)(HAL_GetTick() - g_last_cmd_ms) > (int32_t)g_wd_ms)) {
      g_wd_tripped = 1U;                    /* 先置位：避免重复触发/刷屏 */
      watchdog_stop();                      /* 斜坡停车（默认 150 ms）→ 上锁 */
      printf("\r\n[看门狗] 超过 %lu ms 没收到给动力的命令 → 停车中（斜坡 %lu ms）\r\n",
             (unsigned long)g_wd_ms, (unsigned long)g_ramp_stop_ms);
      printf("         🔴 已上锁：先回中位（发 X，或 L 0 + R 0）才能再给动力\r\n");
      printf("         超时 M W <ms> 调（0 = 关），斜坡 M Z <ms> 调，状态看 Q\r\n");
    }
  }
  /* 🔴 蜂鸣器到期就关（B 命令改成非阻塞之后，由这里兜底）*/
  if (g_buzz_until && ((int32_t)(HAL_GetTick() - g_buzz_until) >= 0)) {
    HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, GPIO_PIN_RESET);
    g_buzz_until = 0;
  }
  enc_poll();
  odom_tick(); /* 🔴 P1：吃自己那份增量、累计里程。
                * ⚠️ 必须紧跟在 enc_poll() 后面 —— 它取走的是本轮刚攒的增量，
                *    隔得越久，中间被覆盖的风险越大。*/
} /* 编码器增量累加 + 里程积分：最频繁，放最前 */
static void task_esp(void) {
  esp_task();
} /* WiFi 维护/重连（非阻塞）*/
/* 🔴 2026-10-04 新增：ToF 单独一个任务（50 ms / 预算 3000 µs）。
 *    一次 poll ≈ 2.6 ms，放在这里记它自己的账，不再污染 10 ms 的 steer 环。*/
static void task_tof(void) {
  tof_poll();
} /* VL53L1X 读数：走 I2C，50 ms 一次（传感器周期 100 ms）*/
static void task_imu(void) {
  imu_read();
} /* BMI270 读取 + 航向积分（100 Hz）*/
static void task_speed(void) {
  speed_tick();
} /* 速度环 PID ×2 */
static void task_auto(void) {
  auto_tick();
} /* 自动避障状态机 */

/* ================================================================ 防撞保护
 * 🔴 2026-10-02 加。**因为巡线测试时车撞墙了** —— 我第一次跑巡线完全没有
 *    管前方有什么，这是我的疏漏。以后任何"让车自己跑"的测试，
 *    默认必须有这一层兜底。
 *
 *  设计原则（故意做得又简单又硬）：
 *    · 位置：放在 `task_steer()` 里、**巡线和转弯之前** ——
 *      横向控制只有一个出口，防撞插在这里就能盖住所有自动行为。
 *    · 判据：TOF 有效读数 < 阈值就动作。读数无效（TOF=--）时**不动作**
 *      （否则测距一抖动就误停车，反而没法调试）。
 *    · 动作：**立刻停车 + 关巡线 + 关转弯**。不自动恢复 ——
 *      撞墙的代价远大于多按一次按钮，宁可停下来等人清标志。
 *
 *  ⚠️ 阈值可运行时改（命令 `A T <mm>`）；想让它晚点介入就调小，
 *     但**不建议关掉** —— 撞一次墙的成本比这高得多。
 */
static uint8_t s_wall_on = 1U; /* 1 = 防撞生效（默认开）*/
static uint16_t s_wall_mm = WALL_GUARD_MM;
static uint8_t s_wall_stop = 0U; /* 1 = 因为快撞上而停车了 */

uint8_t wall_guard_on(void) {
  return s_wall_on;
}
uint16_t wall_guard_mm(void) {
  return s_wall_mm;
}
uint8_t wall_stopped(void) {
  return s_wall_stop;
}
void wall_guard_set(uint8_t on) {
  s_wall_on = on ? 1U : 0U;
  if (!s_wall_on)
    s_wall_stop = 0U;
}
void wall_guard_set_mm(uint16_t mm) {
  s_wall_mm = (mm < 50U) ? 50U : mm;
}
void wall_clear(void) {
  s_wall_stop = 0U;
  printf("OK  防撞标志已清除，可以继续跑\r\n");
}

/* 每个横向控制周期（10 ms）调一次；返回 1 = 已被防撞接管 */
static uint8_t wall_guard_tick(void) {
  uint16_t mm;

  if (!s_wall_on)
    return 0U;

  /* 🔴 自动往返开着时，**终点检测优先**，防撞让位。
   *
   *  为什么（实测踩到的冲突）：
   *    两者阈值都是 250 mm，而防撞在 task_steer 里排得更前，
   *    于是"到头"那一瞬防撞先动手 —— 停车 + 关巡线，
   *    而它的设计是"不自动恢复"，结果 **终点掉头永远没机会执行**，
   *    车就停在墙边变成死锁（实测：TOF 243mm → 防撞停车，没掉头）。
   *
   *  为什么让位是安全的：
   *    终点模块会立刻调 turn_to(180°) 掉头，转弯自带"后退脱困"，
   *    离墙越转越远，比"钉死不动"更合理。
   *  ⚠️ 只在自动往返**开着**时让位；关着时防撞照旧兜底。*/
  if (fin_enabled())
    return 0U;

  if (s_wall_stop) { /* 已停：保持停住，等人清标志 */
    motor_drive(0.0f, 0.0f);
    return 1U;
  }

  if (!tof_online())
    return 0U; /* 没测距就不做保护 */
  mm = tof_read_mm();
  if (mm == TOF_MM_INVALID)
    return 0U; /* 读数无效 -> 不动作，避免误停 */

  if (mm < s_wall_mm) {
    s_wall_stop = 1U;
    track_follow(0); /* 先关巡线，别再往前拱 */
    turn_stop();
    speed_set_both(0.0f);
    speed_enable(0);
    motor_drive(0.0f, 0.0f);
    printf("\r\n[防撞] 停车：前方 %u mm < %u mm（巡线已关）\r\n", (unsigned)mm, (unsigned)s_wall_mm);
    printf("       移开障碍后发 A C 清除标志再继续\r\n");
    return 1U;
  }
  return 0U;
}

/* ---------- 横向控制（转向）：**唯一出口** ----------
 * 巡线和定角转弯都会写"左右轮目标速度"，绝不能让它们同时写 ——
 * 所以合并成一个任务，由 turn_busy() 决定这一拍归谁管。
 * （以前是两个独立任务各写各的，谁后跑谁覆盖，出了问题极难查。）
 *
 * 🔴 防撞放在最前面：它是**最高优先级**，一旦触发就接管，
 *    巡线/转弯这拍都不再动速度。*/
static void task_steer(void) {
  if (wall_guard_tick())
    return; /* 防撞优先（最高优先级）*/

  /* 终点检测 + 自动掉头。它**自己在管速度**，所以一旦它说"我在接管"，
   * 这一拍就不用再跑巡线/转弯了（否则两个模块抢着写左右轮目标）。
   * 顺序放在防撞之后、巡线之前：防撞 > 终点掉头 > 巡线。*/
  if (fin_tick())
    return;

  if (turn_busy())
    turn_tick(); /* 定角转弯优先（它是一次性动作）*/
  else
    track_tick(); /* 否则走巡线闭环 */
}


/* ---------- 按键轮询（50 ms）：键值一变就打一行 ---------- */
static void task_key(void) {
  static uint8_t last_key = 0;
  uint16_t raw = hmi_key_raw();
  uint8_t k = hmi_key_from_adc(raw);
  if (k != last_key) {
    printf("[KEY] %u -> %u  (raw=%u, %.3f V)\r\n", (unsigned)last_key, (unsigned)k, (unsigned)raw,
           (double)raw * 3.3 / 4096.0);
    last_key = k;
  }
}

/* ---------- 常规遥测（1 Hz）----------
 * ⚠️ 这一条最长（100+ 字节，115200 下约 9 ms），所以：
 *    · 放任务表**最后**（慢的不许挡住控制环）
 *    · 预算给足（12 ms），超了 `E` 会报出来 */
static void task_telem(void) {
  int32_t dl, dr;
  uint8_t st;

  if (!g_telemetry)
    return;

  dl = enc_take(ENC_C_TELEM, 0);
  dr = enc_take(ENC_C_TELEM, 1);
  st = speed_stalled();
  /* 🔴 2026-10-04 改语义：`L=` / `R=` 从"手动命令值"改成**实际施加的占空比**。
   *    原来闭环（V/U/G/A/F/Y）跑起来时 `g_duty_l/r` 是**陈旧的手动值**，
   *    调参时盯着它判断，看的是错的（实际输出由速度环每 10 ms 直接写 PWM）。
   *    现在：速度环开 ⇒ 打 speed_output()；没开 ⇒ 打手动占空比。*/
  printf("[%6lu ms] VBAT=%.2f V L=%+.2f R=%+.2f | encL=%+6ld encR=%+6ld | KEY=%u | W=%s",
         (unsigned long)bsp_millis(), battery_volts(),
         speed_enabled() ? (double)speed_output(0) : (double)g_duty_l,
         speed_enabled() ? (double)speed_output(1) : (double)g_duty_r,
         (long)dl, (long)dr, (unsigned)hmi_key_poll(), esp_online() ? "ON" : "OFF");
  if (speed_enabled()) {
    printf(" | SPD tgt=%+.0f/%+.0f act=%+.0f/%+.0f d=%+.2f/%+.2f", (double)speed_target(0),
           (double)speed_target(1), (double)speed_actual(0), (double)speed_actual(1), (double)speed_output(0),
           (double)speed_output(1));
  }
  if (st)
    printf(" | 堵转!(累计%lu)", (unsigned long)speed_stall_count());
  if (!imu_online())
    printf(" | IMU=ERR(%d)", (int)imu_last_error());
  else
    printf(" | YAW=%+.0f°", (double)imu_heading());
  if (auto_enabled())
    printf(" | AUTO=%s", auto_state_name());
  if (track_following())
    printf(" | TRK=%+.3f/0x%02X%s", (double)track_last_error(), (unsigned)track_bitmap(),
           track_line_lost() ? "(丢线)" : "");
  if (tof_online()) {
    uint16_t mm = tof_read_mm();
    if (mm == TOF_MM_INVALID)
      printf(" | TOF=--");
    else
      printf(" | TOF=%umm", (unsigned)mm);
  }
  /* 🔴 P1 里程：**必须放最后**。
   *    `tools/pc_web.py` 的 TELEM_RE 是"顺序敏感"的正则（见那里的说明），
   *    加在中间会让后面所有字段匹配不上（TOF 曾经就这么丢过）。
   *    加在末尾 + 正则末尾加一个可选组 ⇒ 老解析器照常工作，新解析器能读到 DIST。*/
  printf(" | DIST=%ld/%ldmm", (long)odom_left_mm(), (long)odom_right_mm());
  printf("\r\n");
}

/* ---------- 调参模式（`M 1` / `M 0`）----------
 * 🔴 为什么需要它：
 *    常规遥测 1 Hz 一条、150 字节。用 1 Hz 的数据调 PID **是不可能的** ——
 *    看不到超调、看不到抖动、看不到上升时间，等于闭着眼调。
 *    1 Hz 的那条是"人看状态"用的，这条是"调参看响应"用的。
 *
 * 报文格式（一行 ~40 字节，20 ms 一条 = 约 16% 带宽，**不会堵串口**）：
 *     调 <ms> T<目标> L<实测><输出> R<实测><输出> E<偏差> Y<航向> C<转弯>
 * 只看 6 个数，够算：超调 / 稳态误差 / 上升时间 / 两轮差。
 *
 * ⚠️ 别往这行里加字段。115200 下 40 字节 ≈ 3.5 ms，50 Hz 已经用了 17% 带宽；
 *    之前 `Y H` 用 10 ms 全速打印，直接把串口堵死、命令都排不进去（踩过）。*/
#define TUNE_PERIOD_MS 20U

static void task_tune(void) {
  if (!g_tune)
    return;
  printf("T %lu %+.0f %+.0f %+.3f %+.0f %+.3f %+.0f %+.1f %u\r\n", (unsigned long)bsp_millis(),
         (double)speed_target(SPD_WHEEL_L), (double)speed_actual(SPD_WHEEL_L),
         (double)speed_output(SPD_WHEEL_L), (double)speed_actual(SPD_WHEEL_R),
         (double)speed_output(SPD_WHEEL_R), (double)track_last_error(), (double)imu_heading(),
         (unsigned)turn_busy());
}

/* ================================================================ 死区自测
 * 🔴 为什么要量它（见 手册/调参撞墙检查表.md §②）：
 *    电机低于某个占空比**根本不转**（实测 **0.42**）。不知道这个数就会出现
 *    "小增益怎么给都不动、一大就猛冲" —— 看着像 PID 没调好，其实是死区。
 *    速度环的 SPD_FF_DUTY=**0.41** 就是照它取的，所以这个数一变（换电池/改机械）
 *    前馈也得跟着改。
 *
 * 做法：**开环**给两轮同一个占空比，从 0.00 每 150 ms 加 0.02，一边加一边看
 *      编码器有没有动。第一次"持续性转动"的占空比就是死区。
 *      · 用开环（不走速度环）：速度环会把死区绕过去，量不出来
 *      · 全程非阻塞（状态机 + 定时），跑的时候主循环照常转
 */
#define DZ_STEP 0.02f /* 每档加多少占空比 */
/* 🔴 每档停留时间：150 ms 太短 —— 电机从"给上电"到"真转起来"可能要 200~300 ms，
 *    停不够就会把"还没起转"误判成"死区比实际更高"。
 *    2026-10-02 第一轮实测（150 ms）得 0.40~0.42，改成 400 ms 复测取准。*/
#define DZ_STEP_MS 400U   /* 每档停留多久（要 > 电机起转时间）*/
#define DZ_MAX 0.60f      /* 扫到多少收工（超过 0.6 还不动就是坏了）*/
#define DZ_MOVE_CPS 60.0f /* 认为"动了"的转速门限 counts/s */

static uint8_t s_dz_on = 0U;
static float s_dz_duty = 0.0f;
static uint32_t s_dz_t = 0U;
static float s_dz_lo = -1.0f; /* 结果：左轮起转占空比（-1 = 未测出）*/
static float s_dz_hi = -1.0f; /* 结果：右轮起转占空比 */

void start_deadzone_sweep(void) {
  s_dz_on = 1U;
  s_dz_duty = 0.0f;
  s_dz_lo = -1.0f;
  s_dz_hi = -1.0f;
  s_dz_t = bsp_millis();
  speed_enable(0); /* 必须开环，否则速度环会把死区绕过去 */
  g_duty_l = 0.0f;
  g_duty_r = 0.0f;
  motor_stop();

  /* 🔴 先把这个通道攒的**历史增量**取走丢掉。
   *    不丢的话第一档采样会把"开机以来累积的 counts"当成这一档的增量
   *    （踩过：手拨过轮子后启动自测，第一档 0.00 就误判成"已起转"）。*/
  (void)enc_take(ENC_C_DIAG, 0);
  (void)enc_take(ENC_C_DIAG, 1);

  printf("DEADZONE: 开始自测（开环 0.00→%.2f，每档 %u ms）—— 轮子必须架空！\r\n", (double)DZ_MAX,
         (unsigned)DZ_STEP_MS);
}

/* 死区自测推进（挂在调度器上，50 ms 一次；没在跑就立刻返回）*/
static void task_deadzone(void) {
  int32_t dl, dr;
  float vl, vr;

  if (!s_dz_on)
    return;
  if ((uint32_t)(bsp_millis() - s_dz_t) < DZ_STEP_MS)
    return;
  s_dz_t = bsp_millis();

  /* 这一档两轮各转了多少 → 换算成 counts/s */
  dl = enc_take(ENC_C_DIAG, 0);
  dr = enc_take(ENC_C_DIAG, 1);
  vl = (float)dl * (1000.0f / (float)DZ_STEP_MS);
  vr = (float)dr * (1000.0f / (float)DZ_STEP_MS);

  printf("DZ %.2f L%+.0f R%+.0f\r\n", (double)s_dz_duty, (double)vl, (double)vr);

  if ((s_dz_lo < 0.0f) && (fabsf(vl) > DZ_MOVE_CPS))
    s_dz_lo = s_dz_duty;
  if ((s_dz_hi < 0.0f) && (fabsf(vr) > DZ_MOVE_CPS))
    s_dz_hi = s_dz_duty;

  if ((s_dz_lo >= 0.0f) && (s_dz_hi >= 0.0f)) { /* 两轮都找到起转点 */
    /* 🔴 2026-10-05：前馈那三个数**运行时会变**（`M F` 可改）⇒ 读当前值打印，
     *    不要在 printf 里写死常数（原来写死 0.38，实际默认值早就是 0.41 了）。*/
    float ff_now = 0.0f, i_now = 0.0f, r_now = 0.0f, d_now = 0.0f;
    speed_get_limits(&ff_now, &i_now, &r_now, &d_now);
    printf("DEADZONE: 结果 左轮 %.2f 右轮 %.2f（速度环前馈现在用的是 %.2f）\r\n", (double)s_dz_lo,
           (double)s_dz_hi, (double)ff_now);
    s_dz_on = 0U;
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    return;
  }

  s_dz_duty += DZ_STEP;
  if (s_dz_duty > DZ_MAX) { /* 扫到底了 */
    printf("DEADZONE: 扫到 %.2f 仍没起转 —— 左轮 %s / 右轮 %s（查供电与接线）\r\n", (double)DZ_MAX,
           (s_dz_lo >= 0.0f) ? "OK" : "★没动", (s_dz_hi >= 0.0f) ? "OK" : "★没动");
    s_dz_on = 0U;
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    return;
  }

  g_duty_l = s_dz_duty; /* 开环直接写两轮 */
  g_duty_r = s_dz_duty;
  motor_apply();
}

/* ---------- 黑匣子：挂在**速度环同一个 10 ms 周期**上
 *  🔴 为什么必须另开一个任务（而不是塞进 task_speed）：
 *     它要记的正是"速度环这一拍做了什么"，跟速度环同频但独立计时，
 *     调度器会给它自己的 t_next —— 不会被速度环的耗时影响，
 *     记下来的时间戳才是真实的控制节奏（10 ms 间隔）。
 *  ⚠️ 它只写 RAM，不打印，所以不会占串口、不会拖慢控制环。*/
static void task_bb(void) {
  bb_record();
}

/* 上车自动扫参的"切组计时器"：每 100 ms 看一眼该不该换下一组。
 * 放调度器里而不是 track_tick 里：换组要打日志（慢），别拖累 10 ms 的控制环。*/
static void task_sweep(void) {
  track_sweep_tick();
}

/* ================================================================ 调度任务表
 * 顺序 = 执行顺序：快而关键的在前，慢的在后。
 * 预算（budget_us）依据：各环实测执行时间 × 2 倍余量（实测值见 `E` 命令）。
 *
 * ⚠️ 后面 6 个字段（t_next/n/max_us/sum_us/over/miss）由调度器维护，
 *    这里必须显式写 0 —— 不写的话 C 会用 0 填充但 gcc 会给 9 条
 *    "missing initializer" 告警，看着很吵。
 */
sched_task_t g_tasks[] = {
    /* 名字        函数            周期ms  预算us   t_next n max sum over miss */
    {"enc", task_enc, 1, 200, 0, 0, 0, 0, 0, 0}, /* 1 kHz，最频繁 */
    /* 🔴 esp 的预算 6000 µs 是**故意给大**的，不是写错：
     *    模块卡住时的恢复动作（硬复位 = 拉低 200 ms + 静默 2 s；一轮 AT 试探）
     *    是**整段连续延时**——用户实测"AT 和复位之间必须给足延迟，否则模块不理人"。
     *    所以这个任务最长会阻塞 ~2~6 秒。
     *    ✅ 可以接受，因为：① 只在**联网异常**时才发生，正常联网走不到；
     *                      ② 比原来的"无上限 10.6 秒"已经收窄；
     *                      ③ 期间电机是停的（没人在跑车还去折腾模块）。
     *    ❌ 不可以接受的是：这个数再往上长。`E` 命令里看到 esp 超预算就要警惕。*/
    {"esp", task_esp, 2, 6000, 0, 0, 0, 0, 0, 0},           /* WiFi 维护（异常时可阻塞数秒）*/
    /* 🔴 2026-10-04 实测：Bosch `bmi2_get_sensor_data()` 一次突发读 I2C **就是 ~2.0 ms**
     *    （400 kHz + 多次寄存器访问），100 Hz 下 = 20% CPU。
     *    原来的 1200 µs 预算是拍脑袋写的 ⇒ `E` 里 imu 永远"超预算 100%"，
     *    那是**预算写错**，不是环变慢了。改成 2500 µs：既符合实测，又还能抓住"以后变慢"的回归。*/
    {"imu", task_imu, 10, 2500, 0, 0, 0, 0, 0, 0},          /* 100 Hz，I2C 读+积分（一次突发 ≈2 ms）*/
    {"speed", task_speed, 10, 800, 0, 0, 0, 0, 0, 0},       /* 100 Hz，速度环 ×2 */
    {"bb", task_bb, 10, 200, 0, 0, 0, 0, 0, 0},             /* 100 Hz 黑匣子（只写 RAM，默认关）*/
    {"sweep", task_sweep, 100, 200, 0, 0, 0, 0, 0, 0},      /* 上车自动扫参：切组计时（默认闲）*/
    /* 🔴 2026-10-04：`task_steer` 里 `wall_guard_tick()` 原来每 10 ms 真读一次 ToF
     *    （实测 626 µs/次、10% 超预算）。ToF 加了 50 ms 门控后应回落到 µs 级。
     *    剩下的开销只在"巡线真的在跑"时出现（8 路灰度 ADC ≈ 500 µs，属正常）。*/
    {"steer", task_steer, 10, 1200, 0, 0, 0, 0, 0, 0},      /* 100 Hz，巡线/转弯二选一 */
    /* 🔴 2026-10-04 加：ToF 独立任务。实测一次 poll **avg 2621 µs / max 4937 µs**
     *    （ULD 的 DataReady + 测量读 + 清中断，好几条 I2C 事务），50 ms 一次 ⇒ 约 5% CPU。
     *    预算按**最坏值**给 5000：既符合实测，又还能抓住"以后更慢"的回归。*/
    {"tof", task_tof, 50, 5000, 0, 0, 0, 0, 0, 0},          /* VL53L1X 读数（50 ms / 20 Hz，一次 ≈2.6 ms）*/
    {"auto", task_auto, 20, 400, 0, 0, 0, 0, 0, 0},         /* 避障状态机 */
    {"tune", task_tune, 20, 800, 0, 0, 0, 0, 0, 0},         /* 调参模式（默认关）*/
    {"deadzone", task_deadzone, 50, 400, 0, 0, 0, 0, 0, 0}, /* 死区自测（默认关）*/
    {"key", task_key, 50, 300, 0, 0, 0, 0, 0, 0},           /* 按键轮询 */
    {"telem", task_telem, 1000, 20000, 0, 0, 0, 0, 0, 0},   /* 1 Hz 遥测（最长）*/
};
const int g_task_n = (int)(sizeof(g_tasks) / sizeof(g_tasks[0]));

