/**     cmd.c —— 串口/TCP 命令层（解析 + 分发）
 *
 *  🔴 2026-10-04 从 main.c 拆出来的（main.c 原来 1651 行）。
 *     拆分原则：**命令层 / 任务层 / 初始化**各归各的文件，
 *     跨文件共享的运行时状态统一放 `app.h`（见那里的说明）。
 *
 *  改这个文件之前先看 `交接/控制架构.md`（环结构唯一真相源）。
 */
#include "board.h"
#include "auto.h"
#include "buzz.h"
#include "bsp.h"
#include "encoder.h"
#include "odom.h" /* 🔴 P1：里程积分（吃双编码器）*/
#include "esp8266.h"
#include "blackbox.h" /* O 命令：控制环黑匣子 */
#include "hmi.h"
#include "race.h"
#include "imu.h"
#include "speed.h"
#include "tof.h"
#include "track.h"
#include "turn.h"
#include "wifi_config.h"
#include "sched.h"
#include <ctype.h>
#include <math.h> /* fabsf：死区自测判"轮子动了没有" */
#include <stdio.h>
#include <stdlib.h>
#include "app.h"

#define MANUAL_DRIVE_MAX_MPS 0.65

/* ---- 🔴 2026-10-04 指令看门狗的状态（说明见 app.h）---- */
uint32_t g_last_cmd_ms  = 0;
/* 🔴 2026-10-06：看门狗只管串口 —— 见 app.h 的说明。0=停/中位 · 1=串口在开 · 2=WiFi 在开 */
uint8_t  g_power_src    = 0U;
uint32_t g_cmd_count    = 0;
uint32_t g_wd_ms        = 1000U;  /* 🔴 2026-10-05：1500 → **1000**（用户定）。
                                   * 配 bt_drive.py 的 300 ms 重复 ⇒ 3.3 倍余量。
                                   * ⚠️ **只管串口**（见 s_cmd_src / g_power_src）
                                   *    —— WiFi 发的动力不受看门狗管。*/
uint8_t  g_wd_tripped   = 0U;
uint32_t g_ramp_stop_ms = 150U;   /* 🔴 第二轮：保护停车的斜坡时长（M Z <ms>）*/
uint32_t g_link_stop_tick = 0U;
uint8_t  g_safe_lock    = 0U;     /* 🔴 第二轮：neutral-first 上锁 */

/* ================================================================ neutral-first 上锁
 *  背景（实测日志）：看门狗停车后 cmd_handle() 开头就清 g_wd_tripped，
 *  而上位机每条心跳都是一条命令 ⇒ 车"停一下又全速转"。
 *  ⇒ 现在：上锁之后**只收中位**，两轮都回中位（或一行 X）才解锁。
 *  见 app.h 里 g_safe_lock 的完整说明。*/

/* 两轮各自"回过中位"的见证位：只有都置上了才算解锁（单轮命令只给单轮作证）*/
static uint8_t s_neutral_l = 0U;
static uint8_t s_neutral_r = 0U;

/* 当前这条命令从哪条线来（`CMD_SRC_WIFI` / `CMD_SRC_SER`）——
 * ⚠️ 前向声明：`lock_gate()` 要用它（定义在下面 wd_feed_* 之前）。*/
static uint8_t s_cmd_src;

/* 给动力命令用：上锁期间回一条明确提示，并告诉调用者"这条别执行"。
 * 返回 1 = 已上锁，命令被拒绝。
 * 🔴 2026-10-06（用户要求）：**WiFi 畅通无阻** —— 上锁只拦**串口**来的动力命令；
 *    WiFi（网页）来的动力命令照常执行。上锁本身仍由串口的看门狗 / 链路丢失触发。*/
static uint8_t lock_gate(const char *what) {
  if (!g_safe_lock)
    return 0U;
  if (s_cmd_src == CMD_SRC_WIFI)
    return 0U;                                  /* ← WiFi 不受上锁限制 */
  printf("ERR 已上锁（%s）—— 保护停车后必须先回中位：发 `X`，或 `L 0` + `R 0`\r\n", what);
  printf("    （上锁期间**串口**的 L/R/D/V/U/G 1/G W/A 1/N 一律拒绝；Y 与 M D 保留）\r\n");
  return 1U;
}

/* 解锁判定：两轮都回过中位（X 一行同时给两轮作证）*/
uint8_t failsafe_unlock(void) {
  return failsafe_unlock_if_neutral();
}

/* 两轮都回过中位才解锁；返回 1 = 真解锁了。
 * ⚠️ 这个"两轮都到过"的条件只该用于**逐轮命令**（L 0 / R 0）。
 *    一行 X 走的是另一条路（failsafe_release_clear），见下面。*/
uint8_t failsafe_unlock_if_neutral(void) {
  if (!(s_neutral_l && s_neutral_r))
    return 0U;                      /* 只有一轮回中位：继续锁着 */
  g_safe_lock  = 0U;
  g_wd_tripped = 0U;                /* 解锁即重新武装看门狗 */
  s_neutral_l  = 0U;
  s_neutral_r  = 0U;
  g_last_cmd_ms = HAL_GetTick();    /* 从"解锁这一刻"重新计时 */
  printf("OK  已解锁（两轮均回中位）—— 可以继续操作\r\n");
  return 1U;
}

/* 一行 X：**它本身就是"两轮同时回中位"** ⇒ 直接清锁，不再要求见证位。
 *  为什么必须这样（2026-10-04 主机测试抓到的真 bug）：
 *    X 是文档里写明的解锁手段（"发 X 或 L 0 + R 0"）。如果 X 也走
 *    "两个见证位"那条路，那么**刚上锁、还没收到过任何中位命令**的时候，
 *    X 会解锁失败 —— 车就锁死了，只能断电。*/
void failsafe_clear_lock(void) {
  g_safe_lock  = 0U;
  g_wd_tripped = 0U;
  s_neutral_l  = 0U;
  s_neutral_r  = 0U;
  g_last_cmd_ms = HAL_GetTick();
  printf("OK  已解锁（X = 两轮同时回中位）—— 可以继续操作\r\n");
}

/* 上锁（看门狗 / 链路守护都走这里）。已经在锁上就什么都不做，避免刷屏。*/
void failsafe_lock(void) {
  if (g_safe_lock)
    return;
  g_safe_lock = 1U;
  s_neutral_l = 0U;
  s_neutral_r = 0U;
  printf("[保护] 已上锁：现在只认中位（`X` 或 `L 0` + `R 0`），其余动力命令一律拒绝\r\n");
}

uint8_t failsafe_locked(void) { return g_safe_lock; }

/* 喂狗：把"最后收到给动力命令的时刻"刷新到当前。
 *  🔴 为什么必须显式调用它（2026-10-04 上车实测抓到的真 bug）：
 *     `V <m/s>` 从**静止**起步时，命令执行**之前**是"占空比 0 + 速度环关"，
 *     所以 `wd_feed_if_power()` 那种"看当前状态决定要不要喂"的写法会**不喂** ⇒
 *     第一次给动力就被自己的看门狗在 2 ms 后打掉（实测日志：
 *     `OK 速度环 ON: 目标 0.500 m/s` 紧跟一行 `[看门狗] … 停车中`）。
 *     ⇒ 规则改成：**这条命令确实把动力打出去了**，就在它自己的分支里显式喂一次。*/

/* 当前有没有"动力在输出"（开环占空比 或 速度环开着）。
 *  ⚠️ 速度环开着就算"有动力路径"：它每 10 ms 都会 motor_drive()，
 *     哪怕目标刚好是 0。*/
static uint8_t wd_power_on(void) {
  return (uint8_t)((g_duty_l != 0.0f) || (g_duty_r != 0.0f) || speed_enabled());
}

/* 当前这条命令是从哪条线来的（`CMD_SRC_WIFI` / `CMD_SRC_SER`）。
 * 🔴 2026-10-05 加。为什么需要：**看门狗只认串口**（用户决定：串口是唯一驾驶链路，
 *    WiFi 只管调试、一刀切死）。所以每个喂狗点都要问一句"这条命令是从哪来的"。
 * ⚠️ 它是"这一条命令"的上下文，`cmd_handle()` 入口赋值、函数返回即失效。*/
static uint8_t s_cmd_src = CMD_SRC_WIFI;

/* 通用喂狗：只在"确实有动力在输出" **且 命令来自串口** 时才喂。
 *  查询 / 中位 / 被拒绝的命令都不会走到这里 ⇒ 不喂。
 *  🔴 2026-10-06 **分割开**（用户定的）：看门狗**只管串口**。
 *     · 串口发动力 ⇒ g_power_src=1 ⇒ 受管（1 秒没命令 ⇒ 斜坡停车+上锁）
 *     · WiFi 发动力 ⇒ g_power_src=2 ⇒ **完全不受管**，想跑多久跑多久
 *       （链路断了由网页侧兜底：5 秒没遥测 ⇒ 整页锁死）*/
static void wd_feed_if_power(void) {
  g_power_src = (s_cmd_src == CMD_SRC_SER) ? 1U : 2U;
  if ((s_cmd_src == CMD_SRC_SER) && wd_power_on())
    g_last_cmd_ms = HAL_GetTick();
}

/* 速度环/自主模式类命令（V / U / G 1 / A 1）在**执行之后**调这个：
 *  它们的公共特征是"如果命令被接受了，速度环就该是开的 / 目标非零"。
 *  · 被接受 ⇒ feed=1 ⇒ 喂狗（哪怕命令执行前车是静止的）
 *  · 被拒绝 / 参数是 0 / 没开起来 ⇒ feed=0 ⇒ 不喂（该停就停）
 *  🔴 2026-10-05：同样只认**串口**来源。*/
static void wd_feed_after(uint8_t feed) {
  if (feed) g_power_src = (s_cmd_src == CMD_SRC_SER) ? 1U : 2U;
  if (feed && (s_cmd_src == CMD_SRC_SER))
    g_last_cmd_ms = HAL_GetTick();
}

/* ---------------------------------------------------------------- 参数解析小工具
 * 🔴 别用 sscanf("%f")！newlib-nano 默认**不支持 scanf 的浮点转换**，
 *    需要链接选项 `-u _scanf_float` 才生效 —— 不加的话它**静默失败**（返回 0 个转换），
 *    表现为"命令没反应/落进用法提示"。踩过一次：A S / G S / G K / P / U 全部失效。
 *    atof() 不受影响（它走 strtod，nano 里是完整的），所以这里手工切词。*/

/* 解析 " <字母> <浮点> [<浮点>]"；返回大写后的字母（没有则 0），a/b 为后续数值 */
static char parse_sub(const char *s, float *a, float *b) {
  const char *p = s;
  char c;

  if (a)
    *a = 0.0f;
  if (b)
    *b = 0.0f;

  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (*p == '\0')
    return 0;

  c = *p++;
  if ((c >= 'a') && (c <= 'z'))
    c = (char)(c - 'a' + 'A');

  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (a && (*p != '\0'))
    *a = (float)atof(p);
  while ((*p != '\0') && (*p != ' ') && (*p != '\t'))
    p++; /* 跳过第一个数 */
  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (b && (*p != '\0'))
    *b = (float)atof(p);

  return c;
}

/* 解析最多 n 个浮点数（用于 P <kp> <ki> [kd]）；返回实际解析到的个数 */
static int parse_floats(const char *s, float *v, int n) {
  const char *p = s;
  int cnt = 0;

  while (cnt < n) {
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if (*p == '\0')
      break;
    v[cnt++] = (float)atof(p);
    while ((*p != '\0') && (*p != ' ') && (*p != '\t'))
      p++;
  }
  return cnt;
}

/* 🔴 2026-10-04 加：数一下"子命令字母后面到底有没有数字"。
 *
 *  为什么需要：parse_sub() **分不清"参数缺省"和"参数 = 0"** ——
 *  它没解析到数字时把 *a / *b 留成 0.0f，而 0 正好是很多参数的合法值。
 *  后果（都是实测踩过的）：
 *      `F P` 无参 → 不是查询，是把 PWM 设成 ARR 上限（1525 Hz）
 *      `Q B` 无参 → 不是查询，是把蓝牙波特率切成 9600（链路立刻失联）
 *      `A W` 无参 → 不是查询，是把防撞保护**关掉**
 *      `G K` 无参 → kp/kd 双双清零（历史上真发生过两次，调好的参数没了）
 *      `G S` / `A S` 无参 → 基础速度/绕行速度被写成 0.05 m/s
 *      `A P` / `A T` 无参 → 阈值被写成 50 mm
 *  ⇒ 有了它，上面这些无参形式才能安全地变成**真查询**。
 *
 *  返回：子命令字母后面出现的"数字字段"个数（0 = 只有字母、没有数字）。*/
static int parse_count(const char *s) {
  const char *p = s;
  int n = 0;

  while ((*p == ' ') || (*p == '\t'))
    p++;
  if (*p == '\0')
    return 0;
  p++;                                    /* 跳过子命令字母 */
  while (1) {
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if (*p == '\0')
      break;
    if (((*p >= '0') && (*p <= '9')) || (*p == '+') || (*p == '-') || (*p == '.'))
      n++;
    while ((*p != '\0') && (*p != ' ') && (*p != '\t'))
      p++;
  }
  return n;
}

static void cmd_help(void) {
  printf("---- 命令 ----\r\n");
  printf("  L <v>   左轮占空比 (%+.1f ~ %+.1f)\r\n", -CMD_DUTY_MAX, CMD_DUTY_MAX);
  printf("  R <v>   右轮占空比\r\n");
  printf("  D <l> <r>  🔴 原子双轮占空比（一行给两轮，不会出现\"L 到了 R 没到\"）\r\n");
  printf("  X       急停（清零；🔴 保护停车后用它解锁）\r\n");
  printf("  N L/R/0 诊断：该轮 IN2 输出 100%% 静态（万用表才好量）\r\n");
  printf("  K       读一次按键（打印原始 ADC + 判键）\r\n");
  printf("  C r g b 设置 WS2812B 颜色，例：C 255 0 0\r\n");
  printf("  S       TFT 测试图样（红绿蓝白黑 + 彩条）\r\n");
  printf("  F       查看赛用档位 · F T 2 原冲刺 · F T 3 全速巡线 · F S 1 保存稳妥档\r\n");
  printf("  F H 1 <摆角>  停车后单独修改稳妥档的左右摆角\r\n");
  printf("  F W 1   停车后单独关闭稳妥档的独立防撞\r\n");
  printf("  B <ms>  蜂鸣器响一下（软 PWM，音量/音色可调）\r\n");
  printf("  B P [斩波Hz] [占空%%]  蜂鸣器 PWM：无参查询 · 有参设置（200~8000Hz / 1~100%%）\r\n");
  printf("  W 0/1   诊断：把 WS2812B 数据线钉在低/释放（万用表量 LED1 脚4）\r\n");
  printf("  W 2     强制退出 ESP 透传（模块卡在透传、AT 指令被吞时用）\r\n");
  printf("  E       调度器体检：各环周期/抖动/耗时 + WiFi 诊断（调参必看）\r\n");
  printf("  E R     清零调度统计（调参前后对比）\r\n");
  printf("  M 0/1   调参模式：每 20 ms 打目标/实测/输出/偏差/航向（配 tools\\tune.py）\r\n");
  printf("  M D     死区自测（⚠️ 轮子会转，先架空）；M ? = 全部子命令（可运行时改限幅/斜坡/转向环）\r\n");
  printf("  D       测一次距离（mm）+ I2C 总线扫描\r\n");
  printf("  I       查看 IMU（姿态/航向/标定状态）· J C 标定 · J R 航向清零\r\n");
  printf("  D M [0|1]  查/设 ToF 测距模式：长距 / 短距快测（停车后设置）\r\n");
  printf("  Y <度>  定角度原地转弯（正=左转），例：Y 90 / Y -90；只发 Y 查航向\r\n");
  printf("  ---- 自动避障（依赖 TOF + 速度环）----\r\n");
  printf("  A 1/0   开/关自动避障（前进→遇障停车→后退→转向→继续）\r\n");
  printf("  A S <m/s> / A T <mm>   设避障绕行速度 / 障碍阈值\r\n");
  printf("  ---- 8 路灰度巡线（依赖速度环）----\r\n");
  printf("  G       读一次 8 路灰度 + 偏差\r\n");
  printf("  G 1/0   开/关巡线；G S <m/s> 基础速度；G K <kp> <kd> 转向参数\r\n");
  printf("  ---- 速度环 S3（闭环，会覆盖 L/R）----\r\n");
  printf("  V <m/s> 两轮按这个速度闭环，例：V 0.5\r\n");
  printf("  V D <左 m/s> <右 m/s>  串口双轮闭环遥控（各轮 ±%.2f m/s）\r\n", MANUAL_DRIVE_MAX_MPS);
  printf("  U L|R|B <counts/s>  原始目标（调参用），例：U B 3000\r\n");
  printf("  P <kp> <ki> [kd]    设 PID 参数，例：P 0.0002 0.002\r\n");
  printf("  Q       一次打印三环全部参数（对账用）/ Z 退出速度环 / Z C 清堵转标志\r\n");
  printf("  T       遥测开关\r\n");
  printf("  ?       本帮助\r\n");
  printf("  ---- 🔴 保护停车与解锁（neutral-first）----\r\n");
  printf("  看门狗/链路守护停车后**上锁**：L/R 非零 · D · V · U · G 1 · A 1 · N 全被拒绝。\r\n");
  printf("  解锁只有一条路：回中位 —— 发 X，或 L 0 + R 0（两轮都要）。\r\n");
  printf("  超时 M W <ms>（默认 1000，只认串口）· 斜坡 M Z <ms>（默认 150）· 查状态 Q\r\n");
  printf("  ---- 🔴 连接重同步（自动，不用手发）----\r\n");
  printf("  每次新 TCP 连接，车会先清空接收环：WiFi 抖动时积压在模块里的**残留半行**\r\n");
  printf("  不会被当成命令执行（完整行的回放挡不住，那种靠 1000 ms 看门狗收掉）。\r\n");
  printf("--------------\r\n");
}

/* ================================================================ 重同步字符 `-`
 *  🔴 2026-10-04 第五轮加。**起因是一次实测事故**（用户报"刚连上就又执行了上一次的
 *     命令，转了一会"）：
 *
 *     WiFi 信号时有时无的时候，上位机发的命令会**积压在 ESP 模块的 TCP 缓冲里**，
 *     重连后**一次性灌进 MCU**。实测日志：
 *        23:20:02 / 23:20:11  TX D -0.60 0.60 · X …（没有回执 ⇒ 当时并没到车）
 *        23:20:32             *** 小车断开 ***（TCP 自己超时，WinError 10060）
 *        23:23:00             *** 小车已连接 ***
 *        23:23:00.968         OK  急停              ← 2 分 49 秒前的命令，现在才执行
 *        23:23:00.973         OK  D L=+0.60 R=-0.60 ← 于是车原地转了一下
 *
 *     注意：**neutral-first 当时是生效的**（回放的第一条恰好是 X，锁是它解的；
 *     否则第一条 D 就直接跑起来了），但"命令回放"本身是个新漏洞。
 *
 *  ⇒ **真正的修法在桥接**（`tools/pc_web.py` 的 `link_liveness`）：
 *     命令和遥测走**同一条链路** ⇒ 车不吭声了就说明命令也到不了 ⇒
 *     连续 500 ms 没收到车的任何一行就**停止下发**。这样"往积压队列里继续塞命令"
 *     从源头被掐断，**回放窗口从 2 分 49 秒缩到 ~0.5 秒**。
 *
 *  ⚠️ 我一开始想在 MCU 侧"清接收环"挡它 —— **那是错的，已经删掉**：
 *     ① ESP 的命令走 **USART6**（`esp_get_line`），而我当时清的是蓝牙那条 USART1；
 *     ② 更要紧的是**清了也没用**：回放的命令是模块**实时吐出来**的，
 *        不是攒在 MCU 的环里 —— 清一次，它下一毫秒接着吐。
 *     ⇒ 车端能做的只有"**把它收掉**"：1000 ms 看门狗（只认串口来的命令）
 *        （实测最多跑 1 秒就斜坡停车 + 上锁）。
 *
 *  这个 `-` 是**静默 no-op**：留给"连接刚建立"时做标记/分帧用（没有副作用、不打印）。*/

void cmd_handle(char *s, uint8_t src) {
  float v;
  char c;

  s_cmd_src = src;   /* 🔴 这一条命令的来源 —— 决定它能不能喂看门狗（见上面的说明）*/

  /* 🔴 2026-10-06 修：**"最后一条命令"从哪条线来，就在这里盖章**。
   *    原来 `g_power_src` 只在 `wd_feed_if_power()` / `wd_feed_after()` 里写 ——
   *    也就是**只有那 8 条会喂狗的命令**（L/R/D/V/U/G 1/A 1/G W）才更新它。
   *    `X` / `Y` / `Q` / `M` / `J` 这些不写 ⇒ 它一直是"某条旧动力命令"留下的值。
   *    后果（实测）：更早有一条命令把 `g_power_src` 留成 1（串口），
   *    之后**走 WiFi 发 `Y 90`**，看门狗仍以为"这是串口在开" ⇒ 转弯 1 秒后被掐。
   *    现在每来一条命令就更新 ⇒ WiFi 发任何命令（含 `Y`）都让车进入"WiFi 在开"，
   *    看门狗立刻不管；串口发的动力照旧受管（遥控掉线的保护不变）。*/
  g_power_src = (src == CMD_SRC_SER) ? 1U : 2U;

  /* 🔴 2026-10-04：命令计数（两条路 USART1 串口 / USART6 WiFi 都走这里）。
   *  ⚠️ 这里**不再无条件喂狗、也不再清 g_wd_tripped** ——
   *     那是旧的"收到任意命令就能把车重新点着"的洞，见 app.h 的 g_safe_lock 说明。
   *     现在：动力真打出去了、**且命令来自串口**，才在各自分支里调 wd_feed_if_power()。*/
  g_cmd_count++;

  while ((*s == ' ') || (*s == '\t'))
    s++;
  if (*s == '\0')
    return;

  c = *s;
  if ((c >= 'a') && (c <= 'z'))
    c = (char)(c - 'a' + 'A');

  /* 🔴 上锁期间先做一次"中位见证"：`X` 一行给两轮作证，`L 0` / `R 0` 各作各的证。
   *    放在 switch 之前，是因为它要区分"给动力的 L"和"回中位的 L"。*/
  if (g_safe_lock) {
    if (c == 'X') {
      s_neutral_l = 1U;
      s_neutral_r = 1U;
    } else if (c == 'L') {
      if (clampf((float)atof(s + 1), -CMD_DUTY_MAX, CMD_DUTY_MAX) == 0.0f)
        s_neutral_l = 1U;
    } else if (c == 'R') {
      if (clampf((float)atof(s + 1), -CMD_DUTY_MAX, CMD_DUTY_MAX) == 0.0f)
        s_neutral_r = 1U;
    }
  }

  switch (c) {
  case 'N': /* 电机静态诊断：N L/R/0（万用表量 IN2 电平；轮子必须架空！）
             * ⚠️ 2026-10-02 从 'M' 改成 'N'：'M' 让给"调参模式"了。*/
  {
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if (g_safe_lock) { /* N L/R 把该轮 IN2 钉在 100% —— 也是给动力，一样拦 */
      if (lock_gate("N 诊断")) break;
    }
    if ((*p == 'L') || (*p == 'l')) {
      g_duty_l = 1.0f;
      g_duty_r = 0.0f;
      motor_apply();
      printf("OK  诊断: 左轮 IN2 = 100%% 静态\r\n");
    } else if ((*p == 'R') || (*p == 'r')) {
      g_duty_r = 1.0f;
      g_duty_l = 0.0f;
      motor_apply();
      printf("OK  诊断: 右轮 IN2 = 100%% 静态\r\n");
    } else {
      g_duty_l = 0.0f;
      g_duty_r = 0.0f;
      motor_stop();
      printf("OK  诊断结束（已停）\r\n");
    }
    break;
  }

  case 'L':
    v = clampf((float)atof(s + 1), -CMD_DUTY_MAX, CMD_DUTY_MAX);
    if (g_safe_lock && (v != 0.0f)) { /* 上锁：非零一律拒绝（中位放行，见上面的见证逻辑）*/
      if (lock_gate("L 非零")) break;
    }
    speed_enable(0); /* 开环命令 -> 自动退出速度环（否则会被立刻覆盖）*/
    g_duty_l = v;
    motor_apply();
    printf("OK  L=%+.2f  R=%+.2f\r\n", g_duty_l, g_duty_r);
    if (g_safe_lock) {   /* 走到这里 v 必然是 0（非零上面已经拦掉了）*/
      failsafe_unlock_if_neutral(); /* 左轮已回中位；右轮还没到就继续锁着 —— 由它决定 */
      break;             /* ⚠️ 解锁这一步不喂狗：中位不是"给动力" */
    }
    wd_feed_if_power();
    break;

  case 'R':
    v = clampf((float)atof(s + 1), -CMD_DUTY_MAX, CMD_DUTY_MAX);
    if (g_safe_lock && (v != 0.0f)) {
      if (lock_gate("R 非零")) break;
    }
    speed_enable(0);
    g_duty_r = v;
    motor_apply();
    printf("OK  L=%+.2f  R=%+.2f\r\n", g_duty_l, g_duty_r);
    if (g_safe_lock) {
      failsafe_unlock_if_neutral();
      break;
    }
    wd_feed_if_power();
    break;

  case 'D': /* 🔴 2026-10-04 第二轮新增：`D <l> <r>` —— **原子**同时给两轮。
             *
             *  为什么需要它（实测踩到）：上位机发的是两条独立命令（`L 0.60`，15 ms 后
             *  `R 0.60`），只要丢一条、或被别的命令插队，车就会**单轮转**
             *  （实测日志 `OK L=+0.60 R=+0.00` —— 车原地画圈）。
             *  这一条把两轮写在同一行、同一次 motor_apply()：**要么都生效、要么都不生效**。
             *
             *  ⚠️ 它和 `D`（测距）/ `D R`（重扫 I2C）共用字母，所以按"数到几个数字"分派：
             *     0 个数字 = 测距 · 只有 `R` = 重扫 I2C · **2 个数字 = 驾驶**。*/
  {
    const char *args = s + 1;
    float g2[2];
    while (*args == ' ' || *args == '\t') args++;
    /* 数值解析会把字母当成 0，先分派测距模式命令。 */
    if (*args == 'M' || *args == 'm') goto do_diag;
    int n = parse_floats(args, g2, 2);

    if (n >= 2) { /* ---- D <l> <r> 驾驶 ---- */
      float dl = clampf(g2[0], -CMD_DUTY_MAX, CMD_DUTY_MAX);
      float dr = clampf(g2[1], -CMD_DUTY_MAX, CMD_DUTY_MAX);

      if (g_safe_lock && ((dl != 0.0f) || (dr != 0.0f))) {
        if (lock_gate("D 非零")) break;
      }
      speed_enable(0); /* 与 L/R 一致：开环驾驶要退出速度环 */
      g_duty_l = dl;
      g_duty_r = dr;
      motor_apply(); /* ← 唯一一次写寄存器：两轮之间的窗口比"两条命令"小三个数量级 */
      printf("OK  D  L=%+.2f  R=%+.2f（原子双轮）\r\n", g_duty_l, g_duty_r);
      if ((dl == 0.0f) && (dr == 0.0f)) { /* `D 0 0` = 一次原子中位 */
        s_neutral_l = 1U;
        s_neutral_r = 1U;
      }
      if (g_safe_lock) {
        failsafe_unlock_if_neutral(); /* D 0 0 已经给两轮都作了证 */
        break;
      }
      wd_feed_if_power();
      break;
    }
    goto do_diag; /* 0 / 1 个数字：保持 D（测距）与 D R（重扫 I2C）的老行为 */
  }

  case 'X':
    race_note_stop(src == CMD_SRC_SER ? RACE_STOP_SERIAL_X : RACE_STOP_WIFI_X);
    auto_enable(0);  /* 急停也要关自动避障 */
    track_follow(0); /* 以及巡线 */
    turn_stop();     /* 以及定角转弯 */
    speed_enable(0); /* 以及退出速度环 */
    g_duty_l = 0.0f;
    g_duty_r = 0.0f;
    motor_stop();
    printf("OK  急停 L=0.00 R=0.00\r\n");
    if (g_safe_lock)
      failsafe_release(); /* 🔴 一行同时清两轮 = 一次原子中位 ⇒ 立即解锁（不要求见证位）*/
    break;

  case 'K': /* 读一次按键 */
  {
    uint16_t raw = hmi_key_raw();
    uint8_t k = hmi_key_from_adc(raw);
    printf("OK  按键 raw=%u (%.3f V) -> KEY=%u %s\r\n", (unsigned)raw, (double)raw * 3.3 / 4096.0,
           (unsigned)k, k ? "<- 按下" : "(无)");
    break;
  }

  case 'C': /* C <r> <g> <b>  设置 WS2812B */
  {
    int r = 0, g = 0, b = 0;
    if (sscanf(s + 1, "%d %d %d", &r, &g, &b) == 3) {
      if (r < 0)
        r = 0;
      if (r > 255)
        r = 255;
      if (g < 0)
        g = 0;
      if (g > 255)
        g = 255;
      if (b < 0)
        b = 0;
      if (b > 255)
        b = 255;
      hmi_led_set((uint8_t)r, (uint8_t)g, (uint8_t)b);
      printf("OK  LED R=%d G=%d B=%d\r\n", r, g, b);
    } else {
      printf("ERR 用法: C <r> <g> <b>   例: C 255 0 0\r\n");
    }
    break;
  }

  case 'F': {
    const char *arg = s + 1;
    while (*arg == ' ' || *arg == '\t') ++arg;
    if (*arg == '\0') {
      race_profile_command(0, 0U, 0);
      break;
    }
    char sub = (char)toupper((unsigned char)*arg);
    if (sub == 'S' || sub == 'H' || sub == 'W' || sub == 'T') {
      ++arg;
      while (*arg == ' ' || *arg == '\t') ++arg;
      if (sub == 'T' ? (*arg == '2' || *arg == '3') : *arg == '1') {
        uint8_t slot = (uint8_t)(*arg++ - '0');
        if (sub != 'H') {
          while (*arg == ' ' || *arg == '\t') ++arg;
          if (*arg == '\0') {
            race_profile_command(sub, slot, 0);
            break;
          }
        } else if (*arg == ' ' || *arg == '\t') {
          char *end;
          long angle_deg = strtol(arg, &end, 10);
          if (end != arg) {
            while (*end == ' ' || *end == '\t') ++end;
            if (*end == '\0') {
              race_profile_command(sub, slot, angle_deg);
              break;
            }
          }
        }
      }
    }
    printf("ERR F | F T 2/3 | F S 1 | F H 1 <摆角> | F W 1\r\n");
    break;
  }

  case 'S': /* TFT 简单测试 */
    printf("OK  TFT 测试中（红/绿/蓝/白/黑 + 彩条）…\r\n");
    hmi_tft_test();
    hmi_tft_fill(C_BLACK);
    race_display_invalidate();
    printf("OK  TFT 测试完成\r\n");
    break;

  case 'B': /* B          → **读电池电压**（无参 = 纯查询）
             *           B <ms>     → 蜂鸣器响一下
             * 🔴 2026-10-05：无参形式改成"读电池电压"。为什么：
             *    网页和桥接在"链路判死"时只放行**一条**命令，用来问"车还活着吗"。
             *    那条命令必须在**任何状态下都可用**（不能像 `T` 那样自己把链路弄哑），
             *    而且要说人话 —— "读到多少伏"就是这个答案（也顺手知道电池还有没有电）。
             *    ⚠️ 带数字的 `B <ms>` 行为**没变**（蜂鸣器），老的用法不会断。
             * 🔴 2026-10-04：蜂鸣器改成**非阻塞** —— 原来 `bsp_delay_ms(ms)` 最长把主循环卡 10 秒，
             *    那期间调度器停摆、黑匣子出现大空洞（调参时最怕这个）。
             *    现在只设一个到期时间，由 `task_enc()`（1 ms）负责关掉。*/
  {
    /* 🔴 2026-10-07 加：`B P [斩波Hz] [占空%]` —— 蜂鸣器软件 PWM（音量可调，见 buzz.h）
     *     · 无参 = 查询（顺带回自检计数：响一次后看 高电平拍/总拍 就是真实占空比）
     *     · 有参 = 设置（斩波 200~8000 Hz · 占空 1~100%）
     *     ⚠️ 必须在"parse_count == 0 就去读电池"**之前**拦掉，否则 `B P` 会被当成读电池。*/
    const char *bp = s + 1;
    while ((*bp == ' ') || (*bp == '\t')) bp++;
    if ((*bp == 'P') || (*bp == 'p')) {
      float v[2];
      int nv = parse_floats(bp + 1, v, 2);
      if (nv >= 2) {
        buzz_set((uint32_t)v[0], (uint8_t)v[1]);
      } else if (nv == 1) {
        uint32_t hz0; uint8_t du0;
        buzz_get(&hz0, &du0);
        buzz_set((uint32_t)v[0], du0);
      }
      uint32_t hz, tk, on;
      uint8_t du;
      buzz_get(&hz, &du);
      buzz_stats(&tk, &on);
      printf("OK  蜂鸣器软 PWM：斩波 %lu Hz · 占空 %u%%（8 拍/周期）· %s\r\n",
             (unsigned long)hz, (unsigned)du, buzz_active() ? "正在响" : "空闲");
      printf("    自检计数：ISR 拍=%lu  高电平拍=%lu（占空比 = 后者/前者，应为 %u%%）\r\n",
             (unsigned long)tk, (unsigned long)on, (unsigned)du);
      printf("    用法：B P <斩波Hz 200~8000> <占空%% 1~100> · B <ms> 响一下\r\n");
      break;
    }

    if (parse_count(s + 1) == 0) {
      printf("OK  电池 %.2f V（B 无参 = 读电压；B <ms> = 蜂鸣器；B P = 蜂鸣器 PWM 设置）\r\n",
             (double)battery_volts());
      break;
    }
    int ms = atoi(s + 1);
    if (ms <= 0)
      ms = 100;
    if (ms > 10000)
      ms = 10000;
    buzz_ms((uint32_t)ms);   /* 🔴 2026-10-07：改走软件 PWM（占空比可调 ⇒ 能变小声）*/
    printf("OK  蜂鸣器 %d ms（软 PWM %s）\r\n", ms, buzz_active() ? "响" : "立刻结束");
    break;
  }

  case 'V': /* V <m/s>  闭环：两轮按这个速度走 */
  {
    const char *args = s + 1;
    while (isspace((unsigned char)*args)) args++;
    if (*args == 'D' || *args == 'd') {
      char *end;
      double left, right;
      if (src != CMD_SRC_SER) {
        printf("ERR V D 仅供串口遥控\r\n");
        break;
      }
      if (!isspace((unsigned char)args[1])) goto bad_drive_speed;
      args++;
      left = strtod(args, &end);
      if (end == args || !isspace((unsigned char)*end)) goto bad_drive_speed;
      args = end;
      right = strtod(args, &end);
      if (end == args) goto bad_drive_speed;
      while (isspace((unsigned char)*end)) end++;
      if (*end || !(left >= -MANUAL_DRIVE_MAX_MPS && left <= MANUAL_DRIVE_MAX_MPS &&
                   right >= -MANUAL_DRIVE_MAX_MPS && right <= MANUAL_DRIVE_MAX_MPS))
        goto bad_drive_speed;
      if (left == 0.0 && right == 0.0) {
        /* 换向过零不解锁，也不打断车端正在执行的保护停车。 */
        if (speed_manual_active() && !g_safe_lock && !failsafe_ramp_active())
          speed_enable(0);
      } else {
        if (lock_gate("V D 非零")) break;
        if (track_following() || auto_enabled() || turn_busy() || failsafe_ramp_active()) {
          printf("ERR V D 当前控制模式忙，请停车后再试\r\n");
          break;
        }
        g_duty_l = 0.0f;
        g_duty_r = 0.0f;
        speed_set_manual_mps((float)left, (float)right);
        wd_feed_after(1U);
      }
      printf("OK  V D L=%+.3f R=%+.3f m/s\r\n", left, right);
      break;
    bad_drive_speed:
      printf("ERR 用法: V D <左 m/s> <右 m/s>（各轮 ±%.2f）\r\n", MANUAL_DRIVE_MAX_MPS);
      break;
    }
    if (g_safe_lock && ((float)atof(s + 1) != 0.0f)) { /* 闭环给速度 = 给动力 */
      if (lock_gate("V 非零")) break;
    }
    float mps = (float)atof(s + 1);
    if (mps > 3.0f)
      mps = 3.0f;
    if (mps < -3.0f)
      mps = -3.0f;
    speed_set_mps(mps);
    speed_enable(1);
    printf("OK  速度环 ON：目标 %.3f m/s（%+.0f counts/s = %+.0f rpm）\r\n", (double)mps,
           (double)(mps * SPD_COUNTS_PER_MPS), (double)(mps * SPD_COUNTS_PER_MPS / SPD_COUNTS_PER_RPM));
    /* 🔴 执行**之后**喂狗：非零目标 = 马上就有动力在输出。
     *    （不能靠 wd_feed_if_power() —— 它看的是命令执行**前**的状态，
     *      从静止起步时那种状态是"没动力"，会漏喂 ⇒ 见 wd_feed 上面的说明。）*/
    wd_feed_after((uint8_t)(mps != 0.0f));
    break;
  }

  case 'U': /* U L|R|B <counts/s>  原始目标（调参用）*/
  {
    char w = 'B';
    float cps = 0.0f;
    /* 🔴 上锁拦截：U 是"原始 counts/s 目标"，一样是给动力。
     *    s+1 先跳到子命令字母，再看它后面那个数（w 的字母本身不是数字）。*/
    {
      const char *q = s + 1;
      while ((*q == ' ') || (*q == '\t'))
        q++;
      q++; /* 跳过 L|R|B */
      if (g_safe_lock && (atof(q) != 0.0)) {
        if (lock_gate("U 非零")) break;
      }
    }
    if (parse_sub(s + 1, &cps, 0) != 0) { /* 解析 "L|R|B <counts/s>" */
      const char *p = s + 1;
      while ((*p == ' ') || (*p == '\t'))
        p++;
      w = *p;
      if ((w >= 'a') && (w <= 'z'))
        w = (char)(w - 'a' + 'A');
      if ((w == 'L') || (w == 'R')) { /* 保持 */
      } else {
        w = 'B';
      }
      if (w == 'L')
        speed_set_target(SPD_WHEEL_L, cps);
      else if (w == 'R')
        speed_set_target(SPD_WHEEL_R, cps);
      else
        speed_set_both(cps);
      speed_enable(1);
      printf("OK  %c 目标 %+.0f counts/s（%+.0f rpm / %+.3f m/s）\r\n", w, (double)cps,
             (double)(cps / SPD_COUNTS_PER_RPM), (double)(cps / SPD_COUNTS_PER_MPS));
      wd_feed_after((uint8_t)(cps != 0.0f)); /* 🔴 执行后喂狗（同 V 命令的说明）*/
    } else {
      printf("ERR 用法: U L|R|B <counts/s>   例: U B 3000\r\n");
    }
    break;
  }

  case 'P': /* P <kp> <ki> [kd]  设 PID 参数 */
  {
    float kp = 0.0f, ki = 0.0f, kd = 0.0f;
    float g[3];
    int n = parse_floats(s + 1, g, 3);
    if (n >= 2) {
      kp = g[0];
      ki = g[1];
      kd = (n >= 3) ? g[2] : 0.0f;
      speed_set_gains(kp, ki, kd);
      printf("OK  PID  kp=%.6f  ki=%.6f  kd=%.6f\r\n", (double)kp, (double)ki, (double)kd);
    } else {
      printf("ERR 用法: P <kp> <ki> [kd]   例: P 0.0002 0.002\r\n");
    }
    break;
  }

  case 'Q': /* Q  查看速度环状态 · Q B [0/1] 蓝牙波特率 */
  {
    char qsub = 0;
    float qval = 0.0f;

    qsub = parse_sub(s + 1, &qval, 0);

    /* 🔴 2026-10-04 加：蓝牙 JDY-31 波特率切换。
     *    为什么需要：JDY-31 **出厂默认 9600**（手册第 7 页 AT 指令表），
     *    而 `board.h` 的 `BT_BAUD` 是**可配置**的 —— **2026-10-05 定：115200**，
     *    和 `硬件/硬件手册.md §5.7`（"模块已改成 115200、MCU 侧 115200"）对齐。
     *    ⚠️ 出厂默认是 9600，两边不一致时**两个方向一个字节都过不去**（不是乱码，
     *       是完全静默 —— 极像"线没接/没配对/模块坏"，当天为此排查了一整轮）。
     *    手上的模块哪个是哪个说不准 ⇒ 做成**运行时可切**，两个模块都能用、不用重烧。
     *
     *    用法：
     *      Q B      查询当前蓝牙波特率
     *      Q B 0    切成 9600  （模块出厂默认，没改过的那个用这个）
     *      Q B 1    切成 115200（改过的模块 / 新默认）
     *    ⚠️ 切了之后**蓝牙要重连**才生效（PC 那边也要按新波特率开串口）。
     *    ⚠️ 切之前在 WiFi 上发这条命令，否则你切完就联系不上车了。*/
    if (qsub == 'B') {
      uint32_t cur = bsp_bt_baud();
      /* 🔴 2026-10-04 修：`Q B` 原来是"无参 = 切成 9600"（把 qval==0 当成参数），
       *    想查询反而把蓝牙链路切走 ⇒ 现在无参 = 纯查询，要切必须带 0 / 1。*/
      if (parse_count(s + 1) == 0) {
        printf("OK  蓝牙波特率 = %lu  （Q B 0 = 9600 / Q B 1 = 115200）\r\n", (unsigned long)cur);
        printf("    ⚠️ JDY-31 出厂默认 9600；本固件默认 %lu\r\n", (unsigned long)BT_BAUD);
        printf("    ⚠️ 切换后蓝牙要重连才生效\r\n");
        break;
      }
      if ((qval == 0.0f) || (qval == 1.0f)) {
        uint32_t want = (qval == 0.0f) ? 9600U : 115200U;
        bsp_bt_set_baud(want);
        printf("OK  蓝牙波特率 → %lu（⚠️ 需要重连蓝牙；PC 串口也要改成这个）\r\n",
               (unsigned long)bsp_bt_baud());
      } else {
        printf("ERR Q B 只认 0(9600) / 1(115200)；查询请发不带参数的 Q B\r\n");
      }
      break;
    }

    float kp, ki, kd;
    speed_get_gains(&kp, &ki, &kd);
    printf("OK  速度环 %s | kp=%.6f ki=%.6f kd=%.6f | 堵转标志=%u\r\n", speed_enabled() ? "ON" : "OFF",
           (double)kp, (double)ki, (double)kd, (unsigned)speed_stalled());
    printf("    L 目标%+7.0f 实测%+7.0f 输出%+.3f | R 目标%+7.0f 实测%+7.0f 输出%+.3f\r\n",
           (double)speed_target(0), (double)speed_actual(0), (double)speed_output(0), (double)speed_target(1),
           (double)speed_actual(1), (double)speed_output(1));
    printf("    转弯: %s", turn_busy() ? "进行中" : "空闲");
    if (turn_busy())
      printf("（当前误差 %+.1f°）", (double)turn_last_error());
    printf(" | 蓝牙 %lu bps\r\n", (unsigned long)bsp_bt_baud());
    /* 🔴 2026-10-04 加：**一次把三环参数全打出来** —— 网页"一键对账"靠的就是这一段。
     *    以前这些值散在编译期宏里和各条命令的回显里，网页想确认"我设的生效了吗"只能靠猜。*/
    {
      float kp, kd, base, ff, imax, ramp, dmax, smax, slew, t_cps, t_tol, t_pred;
      uint32_t t_to, lost;
      track_get_gains(&kp, &kd);
      base = track_speed();
      track_get_limits(&smax, &slew, &lost);
      printf("    巡线 kp=%.3f kd=%.3f base=%.2f | 限幅=%.3f 斜率=%.2f 丢线停=%lums | 数到第 %u 条停\r\n",
             (double)kp, (double)kd, (double)base, (double)smax, (double)slew,
             (unsigned long)lost, (unsigned)track_cross_stop());
      {
        float yk; uint8_t yon;
        track_get_yaw(&yk, &yon);
        printf("    陀螺领弯 %s K=%.5f（M Y <K> 调 / M Y 0 关）\r\n",
               yon ? "ON" : "OFF", (double)yk);
      }
      speed_get_limits(&ff, &imax, &ramp, &dmax);
      printf("    速度环 FF=%.3f 积分限幅=%.3f 斜坡=%.0f 输出上限=%.2f\r\n",
             (double)ff, (double)imax, (double)ramp, (double)dmax);
      turn_get_cfg(&t_cps, &t_tol, &t_to, &t_pred);
      printf("    转向环 CPS=%.0f 容差=%.1f度 超时=%lums 预测=%.3f\r\n",
             (double)t_cps, (double)t_tol, (unsigned long)t_to, (double)t_pred);
      printf("    防撞 %s 阈值=%umm | 避障 %s 绕行=%.2f 阈值=%umm | PWM=%luHz\r\n",
             wall_guard_on() ? "ON" : "OFF", (unsigned)wall_guard_mm(),
             auto_enabled() ? "ON" : "OFF", (double)auto_speed(), (unsigned)auto_threshold(),
             (unsigned long)(100000000UL / (unsigned long)(g_pwm_arr + 1U)));
      printf("    避障绕行 转 %.0f° · 斜行 %.0f mm · 平行 %.0f mm · 往%s · 护栏 %u 次 · 状态 %s\r\n",
             (double)auto_turn_deg(), (double)auto_diag_mm(), (double)auto_para_mm(),
             auto_dir_right() ? "右" : "左", (unsigned)auto_redo_max(), auto_state_name());
      {
        /* 🔴 2026-10-07：P4（脱线找回）以前**一行都没有** —— 参数改不了、找回次数也看不见。
         *   这一行同时喂 `tools/laplog.py` 的 q_p4()（它要 `找到=` / `失败=`）。*/
        float p4s, p4s1, p4deg; uint8_t p4n; uint32_t p4ok, p4fail;
        track_loss_mode_t loss_mode = track_loss_mode();
        const char *spin_status = loss_mode == TRK_LOSS_SPIN ? "ON" : "OFF";
        if (loss_mode == TRK_LOSS_AUTO) spin_status = "AUTO";
        track_p4_get(&p4s, &p4s1, &p4n, &p4deg);
        track_p4_stats(&p4ok, &p4fail);
        printf("    P4 脱线找回 找到=%lu 失败=%lu | 自旋=%.2f 一级=%.2f 阻尼=%u拍 上限=%.0f° | 自旋找线=%s | 丢线策略=%u\r\n",
               (unsigned long)p4ok, (unsigned long)p4fail,
               (double)p4s, (double)p4s1, (unsigned)p4n, (double)p4deg,
               spin_status, (unsigned)loss_mode);
      }
      printf("    里程 %ld/%ldmm | 堵转 标志=%u 累计=%lu（清标志 Z C）\r\n",
             (long)odom_left_mm(), (long)odom_right_mm(),
             (unsigned)speed_stalled(), (unsigned long)speed_stall_count());
      /* 🔴 2026-10-04 第二轮加：**保护状态**。
       *    为什么必须在 Q 里（而不是只靠那条出错回执）：
       *    上位机走**蓝牙**时是只写的（WiFi 在线 ⇒ 车的 printf 全走 TCP），
       *    看不到 ERR/看门狗那几行 ⇒ 只能靠主动问。
       *    `tools/bt_drive.py` 就是每 1 s 问一次 Q 来判断"车锁着没有"。
       *    🔴 2026-10-10 更正：上面这句**早已不成立** —— `bt_drive.py` 的 `--q` **默认 0 = 不问**
       *       （要问得显式给秒数）。原因见该文件与 `交接/命令速查.md`：
       *       `Q` 一次回 **13 行**，拿它做轮询会把命令台刷爆。*/
      printf("    保护 锁=%s 看门狗=%lums 已触发=%u 斜坡=%lums | 收到命令=%lu 条\r\n",
             failsafe_locked() ? "ON（只认中位：X 或 L0+R0）" : "OFF",
             (unsigned long)g_wd_ms, (unsigned)g_wd_tripped,
             (unsigned long)g_ramp_stop_ms, (unsigned long)g_cmd_count);
      /* 🔴 2026-10-06 加的**版本指纹**（B 标识 = 倒挡式真刹车 speed_brake_hold）。
       *   为什么必须加：今晚反复出现"改了代码、烧了、现象一模一样"——
       *   而**看不到车上到底跑的哪一版**，只能猜。有了这行，发一条 Q 就知道：
       *     有 `B=hold` ⇒ 车上是我最新的（含倒挡式刹车）
       *     没有      ⇒ 烧进去的是旧固件（编译缓存/EIDE 产物不一致）
       *   ⚠️ 以后每次"改了却看不出区别"，先读这一行。*/
      printf("    版本指纹 B=hold（倒挡式真刹车 speed_brake_hold；没有这三个字=旧固件）\r\n");
    }
    break;
  }

  case 'Z': /* Z 退出速度环（回开环）· Z C 清堵转标志 */
    /* 🔴 2026-10-04：堵转标志改成"读不清零"，所以要给它一个显式的清法。
     * ⚠️ 这里必须用 parse_sub() 取**字母**子命令 —— 不能像别的分支那样用 parse_count()：
     *    `Z C` 后面跟的是字母不是数字，parse_count() 会返回 0，
     *    结果落进下面"关速度环"的分支（2026-10-04 上车验收时抓到的真 bug）。*/
    if (parse_sub(s + 1, 0, 0) == 'C') {
      speed_stall_clear();
      printf("OK  堵转标志已清除（累计 %lu 次）\r\n", (unsigned long)speed_stall_count());
      break;
    }
    race_note_stop(RACE_STOP_SPEED_COMMAND);
    speed_enable(0);
    printf("OK  速度环 OFF（占空比已归零，可用 L/R 直接给）\r\n");
    break;

  case 'W': /* W 0/1 诊断 WS 数据线 / W 2 退出透传 */
  {
    int v = atoi(s + 1);
    if (v == 1) {
      hmi_led_dbg(1);
      printf("OK  WS 数据线 = 释放（开漏；若已焊 5V 上拉应量到 ~5V，否则悬空 ~0V）\r\n");
    } else if (v == 0) {
      hmi_led_dbg(0);
      printf("OK  WS 数据线 = 拉低（应量到 ~0V）\r\n");
    } else if (v == 2) {
      /* 手动退出透传：ESP 卡在透传模式时，AT 指令会被当数据吞掉，
       * 用这个强制回 AT 模式（"+++" 的时序由驱动内部处理）。*/
      esp_exit_passthrough();
      printf("OK  已请求退出透传（约 1 秒后自动重连）\r\n");
    } else {
      printf("ERR 用法: W 0 = WS 拉低 / W 1 = WS 释放 / W 2 = 退出 ESP 透传\r\n");
    }
    break;
  }

  case 'A': /* A 0/1 | A S <m/s> | A T <mm>   自动避障 */
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == '0' || sub == '1') {
      if (sub == '1') {
        if (lock_gate("A 1")) /* 🔴 上锁拦截（A 0 关避障永远放行）*/
          break;
        if (wall_stopped()) {
          printf("ERR 防撞停车未复位，请移开障碍后发 A C\r\n");
          break;
        }
        if (!tof_online()) {
          printf("ERR TOF 未就绪，不能开自动避障（先发 D 看距离）\r\n");
          break;
        }
        auto_enable(1);
        printf("OK  自动避障 ON（七段绕行）：绕行 %.2f m/s · 障碍阈值 %u mm · "
               "转 %.0f° · 斜行 %.0f mm · 平行 %.0f mm · 往%s\r\n",
               (double)auto_speed(), (unsigned)auto_threshold(),
               (double)auto_turn_deg(), (double)auto_diag_mm(), (double)auto_para_mm(),
               auto_dir_right() ? "右" : "左");
        /* 🔴 执行后喂狗：`A 1` 的内部会 speed_enable(1)，命令执行**前**看不出来 */
        wd_feed_after(1U);
      } else {
        race_note_stop(RACE_STOP_AVOID_COMMAND);
        auto_enable(0);
        printf("OK  自动避障 OFF（已停车）\r\n");
      }
    } else if (sub == 'S') {
      /* 🔴 2026-10-04：无参 = 查询（原来无参会把巡航速度写成 0.05 m/s）*/
      if (parse_count(s + 1) != 0)
        auto_set_speed(val);
      printf("OK  避障绕行速度 = %.2f m/s\r\n", (double)auto_speed());
    } else if (sub == 'T') {
      if (parse_count(s + 1) != 0)
        auto_set_threshold((uint16_t)val);
      printf("OK  避障状态机的障碍阈值 = %u mm\r\n", (unsigned)auto_threshold());
    } else if (sub == 'I') {
      int count = parse_count(s + 1);
      if (count > 1 || (count == 1 && val != 0.0f && val != 1.0f)) {
        printf("ERR 用法: A I [0|1]\r\n");
      } else {
        if (count == 1) tof_set_roi_scan_enabled(val == 1.0f);
        printf("OK  ToF ROI 记录 %s%s\r\n", tof_roi_scan_enabled() ? "ON" : "OFF",
               wall_guard_on() ? "（独立防撞开启，暂不分区扫描）" : "");
      }
    } else if (sub == 'D') {
      /* A D <deg>：绕行转角（①转出 / ③转回）。✅ 无参 = 查询 */
      if (parse_count(s + 1) != 0)
        auto_set_turn_deg(val);
      printf("OK  避障绕行转角 = %.0f°（②转出 / ④⑥转回）\r\n", (double)auto_turn_deg());
    } else if (sub == 'E') {
      /* A E <mm>：③ 斜行段长度（横移 = 斜行 × sinθ）。✅ 无参 = 查询 */
      if (parse_count(s + 1) != 0)
        auto_set_diag_mm(val);
      printf("OK  避障斜行段 = %.0f mm（横移 %.0f mm）\r\n",
             (double)auto_diag_mm(), (double)auto_diag_mm() * 0.7071);
    } else if (sub == 'B') {
      if (parse_count(s + 1) != 0) auto_set_reserve_mm(val);
      printf("OK  斜行前方余量 = %.0f mm\r\n", (double)auto_reserve_mm());
    } else if (sub == 'F') {
      /* A F <mm>：在 A T 阈值处触发时的平行段基准。无参查询。 */
      if (parse_count(s + 1) != 0)
        auto_set_para_mm(val);
      printf("OK  避障平行过障段 = %.0f mm\r\n", (double)auto_para_mm());
    } else if (sub == 'H') {
      if (parse_count(s + 1) != 0) {
        if (!(val >= 300.0f && val <= 3000.0f) || val != (float)(uint32_t)val) {
          printf("ERR A H 参数须为 300–3000 ms 的整数\r\n");
          break;
        }
        if (track_following()) {
          printf("ERR 请先停止巡线，再调整回线提速时间\r\n");
          break;
        }
        auto_set_handoff_ramp_ms((uint32_t)val);
      }
      printf("OK  回线提速时间 = %lu ms\r\n", (unsigned long)auto_handoff_ramp_ms());
    } else if (sub == 'J') {
      if (parse_count(s + 1) != 0) auto_set_exit_clearance_mm(val);
      printf("OK  拐回前过障余量 = %.0f mm（0 = 沿用 A F 规划）\r\n",
             (double)auto_exit_clearance_override_mm());
    } else if (sub == 'L') {
      if (parse_count(s + 1) != 0) auto_set_rejoin_limit(val);
      printf("OK  回线搜索上限 = %.0f mm（0 = 沿用 A E）\r\n", (double)auto_rejoin_limit());
    } else if (sub == 'R') {
      /* 🔴 2026-10-07：`A R <n>` = 连续绕行 n 次仍被堵 ⇒ 停车（0 = 关护栏 = 无限绕）。
       *   ✅ 无参 = 查询 */
      if (parse_count(s + 1) != 0)
        auto_set_redo_max((uint8_t)val);
      printf("OK  避障护栏：连续绕行 %u 次仍被堵就停车（0 = 关）\r\n", (unsigned)auto_redo_max());
    } else if (sub == 'X') {
      /* A X 1/0：绕行方向（1 = 往右绕 / 0 = 往左绕）。✅ 无参 = 查询 */
      if (parse_count(s + 1) != 0)
        auto_set_dir((val >= 0.5f) ? 1U : 0U);
      printf("OK  避障绕行方向 = 往%s\r\n", auto_dir_right() ? "右" : "左");
    } else if (sub == 'C') {
      /* A C：清除防撞停车标志（被防撞停住之后靠它复位）*/
      wall_clear();
    } else if (sub == 'W') {
      /* A W 0/1：独立防撞停车开关（默认关闭）。
       * ⚠️ 关掉它车就会一路跑到贴墙 —— 除非明确要测这个，否则别关。
       * 🔴 2026-10-04：无参 = **查询**（原来无参是把防撞**关掉**，这一条最危险）*/
      if (parse_count(s + 1) != 0)
        wall_guard_set((val >= 0.5f) ? 1U : 0U);
      printf("OK  防撞保护 %s（阈值 %u mm）\r\n", wall_guard_on() ? "ON" : "OFF", (unsigned)wall_guard_mm());
    } else if (sub == 'P') {
      /* A P <mm>：防撞阈值（与避障状态机的阈值是两回事）；🔴 无参 = 查询 */
      if (parse_count(s + 1) != 0)
        wall_guard_set_mm((uint16_t)val);
      printf("OK  防撞阈值 = %u mm\r\n", (unsigned)wall_guard_mm());
    } else {
      printf("---- A 命令 ----\r\n");
      printf("  A 1 / A 0   自动避障 开/关（七段：制动→转出→斜行→转回→过障→拐回→斜行→交回）\r\n");
      printf("  A S <m/s>   绕行及回线速度（当前 %.2f）\r\n", (double)auto_speed());
      printf("  A T <mm>    障碍阈值（当前 %u）\r\n", (unsigned)auto_threshold());
      printf("  A I [0|1]  避障触发时记录 ToF 分区（默认 OFF，O 1 录制）\r\n");
      printf("  A D <deg>   绕行转角（当前 %.0f°）\r\n", (double)auto_turn_deg());
      printf("  A E <mm>    斜行段长度（当前 %.0f mm ⇒ 横移 %.0f mm）\r\n",
             (double)auto_diag_mm(), (double)auto_diag_mm() * 0.7071);
      printf("  A F <mm>    平行过障段基准（当前 %.0f mm）\r\n", (double)auto_para_mm());
      printf("  A H [ms]    回线后恢复巡线速度用时（当前 %lu ms）\r\n", (unsigned long)auto_handoff_ramp_ms());
      printf("  A J [mm]    拐回前过障余量（当前 %.0f mm，0 = 沿用 A F 规划）\r\n",
             (double)auto_exit_clearance_override_mm());
      printf("  A B <mm>    斜行前方余量（当前 %.0f mm）\r\n", (double)auto_reserve_mm());
      printf("  A L [mm]    查询或设置回线搜索上限（当前 %.0f mm，0 = 沿用 A E）\r\n", (double)auto_rejoin_limit());
      printf("  A X 1/0     绕行方向（当前往%s）\r\n", auto_dir_right() ? "右" : "左");
      printf("  A R <n>     连续绕行几次仍被堵就停车（当前 %u；0 = 关护栏）\r\n", (unsigned)auto_redo_max());
      printf("  A W 0/1     独立防撞停车 关/开（默认 OFF）\r\n");
      printf("  A P <mm>    防撞阈值（默认 %u mm）\r\n", (unsigned)WALL_GUARD_MM);
      printf("  A C         清除防撞停车标志\r\n");
      printf("---------------\r\n");
    }
    break;
  }

  case 'G': /* 8 路灰度：G=读数 · G 1|0=巡线开关 · G S=速度 · G K=参数 */
  {
    char sub;
    float a = 0.0f, b = 0.0f;
    sub = parse_sub(s + 1, &a, &b);

    /* ⚠️ 空字符串时 sscanf 返回 EOF，所以这里用"没解析到字母"判断 */
    if (sub == 0) { /* 只发 G：读一次 8 路 */
      uint16_t v[TRK_CHANNELS];
      track_read_all(v);
      printf("OK  灰度 X1..X8:");
      for (int i = 0; i < TRK_CHANNELS; i++)
        printf(" %4u", (unsigned)v[i]);
      printf("\r\n");
      printf("    偏差 = %+.3f %s压线通道数 = %u\r\n", (double)track_error(v),
             track_line_lost() ? "【丢线】" : "", (unsigned)track_channel_count());
    } else if (sub == '0' || sub == '1') {
      /* 🔴 上锁拦截：`G 1` 是"让车自己跑"，最典型的给动力命令。
       *    `G 0`（关巡线）**不拦** —— "关"永远是安全方向。*/
      if ((sub == '1') && lock_gate("G 1"))
        break;
      if (sub == '0') race_note_stop(RACE_STOP_TRACK_COMMAND);
      track_follow((uint8_t)(sub - '0'));
      printf("OK  巡线 %s（基础速度 %.2f m/s）\r\n", track_following() ? "ON" : "OFF", (double)track_speed());
      if (sub == '1')
        wd_feed_after(1U); /* 🔴 执行后喂狗：`G 1` 会让巡线每 10 ms 写轮速目标 */
    } else if (sub == 'S') {
      /* 🔴 2026-10-04：无参 = 查询（原来无参会把基础速度写成 0.05 m/s）*/
      if (parse_count(s + 1) != 0)
        track_set_speed(a);
      printf("OK  巡线基础速度 = %.2f m/s\r\n", (double)track_speed());
    } else if (sub == 'K') {
      float kp, kd;
      /* 🔴 2026-10-04：无参 = 查询（原来无参会把 kp/kd **双双清零** —— 历史上真踩过两次）*/
      if (parse_count(s + 1) != 0)
        track_set_gains(a, b);
      track_get_gains(&kp, &kd);
      printf("OK  巡线 kp=%.3f kd=%.3f\r\n", (double)kp, (double)kd);
    } else if (sub == 'W') {
      /* 🔴 上车自动扫参（治"烧录5分钟、写代码10秒"的反馈环）：
       *    固件自己按顺序跑 5 组 kp，每组 4 秒，靠黑匣子 tag 分组，
       *    事后**一次倾倒**就能对比所有组 —— 一轮扫描只发两条命令（G W + O D），
       *    不用"改一次参数、等一次串口"。
       *  🔴 2026-10-05（审计发现）：它**也会让车自己跑**（`track_sweep_start()` 里
       *    就是 `track_follow(1)`，5 组 × 4 秒 ≈ 20 秒），但原来**没走 lock_gate**
       *    ⇒ 上锁之后照样能发。现在补上（和 `G 1` 同类）。*/
      if (lock_gate("G W 扫参"))
        break;
      track_sweep_start();
      wd_feed_after(1U); /* 扫参期间车在自己跑，和 `G 1` 一样要喂狗 */
    } else {
      printf("ERR 用法: G=读数 / G 1|0=开关 / G S <m/s> / G K <kp> <kd> / G W=上车自动扫参\r\n");
      printf("    ⚠️ G W 会让车自己巡线约 20 秒（5 组 × 4 秒）—— 先架空或留足净空\r\n");
    }
    break;
  }

  case 'E': /* E [R]  调度器体检 / 清零统计 */
  {
    /* E      → 打印各环周期/抖动/耗时 + WiFi 诊断
     * E R    → 清零统计（调参前后对比用）*/
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;
    if ((*p == 'R') || (*p == 'r')) {
      sched_reset();
      break;
    }

    sched_dump();
    printf("---- WiFi 诊断 ----\r\n");
    printf("  %s  IP=%s  err=%s\r\n", esp_online() ? "在线" : "离线", esp_local_ip(), esp_last_error());
    printf("  接收溢出=%lu  busy=%lu  AT 条数=%lu\r\n", (unsigned long)esp_stat_rx_ovf(),
           (unsigned long)esp_stat_busy(), (unsigned long)esp_stat_cmds());
    printf("  最后原始应答: [%s]\r\n", esp_last_rsp());
    /* 🔴 串口发送缓冲丢字节数。>0 说明打印速度快过串口带宽、日志被丢过 ——
     *    诊断"黑匣子倾倒不全"这类问题的关键指标（踩过：307 条只收到 97 条）。*/
    printf("  日志丢字节=%lu\r\n", (unsigned long)bsp_tx_drop());
    printf("-------------------\r\n");
    break;
  }

  do_diag: /* ← `D <l> <r>`（原子驾驶）与 `D`（测距）/ `D R`（重扫 I2C）共用字母：
            *    没有"两个数字"就落到这里，老行为一字不改。
            *    ⚠️ 这里是**落点**、不再是 case 标签（那个 case 'D' 在上面）。*/
  {
    uint16_t mm;
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;

    if (*p == 'M' || *p == 'm') {
      do { p++; } while (*p == ' ' || *p == '\t');
      if (*p != '\0') {
        char mode = *p++;
        while (*p == ' ' || *p == '\t') p++;
        if ((mode != '0' && mode != '1') || *p != '\0') {
          printf("ERR 用法: D M [0|1]\r\n");
          break;
        }
        if (wd_power_on() || track_following() || auto_enabled() || turn_busy()) {
          printf("ERR 请先停车并关闭自动避障，再切换 ToF 测距模式\r\n");
          break;
        }
        if (!tof_set_short_mode(mode == '1')) {
          printf("ERR ToF 测距模式切换失败（模块%s）\r\n", tof_online() ? "在线" : "未就绪");
          break;
        }
      }
      printf("OK  ToF 测距模式 %s（模块%s）\r\n", tof_short_mode() ? "SHORT" : "LONG",
             tof_online() ? "在线" : "未就绪");
      break;
    }

    /* ----------------------------------------------------------------
     * D R：重新初始化 IMU + TOF
     *
     * 🔴 为什么需要它（2026-10-02 实测）：
     *    IMU 会突然从 OK 变成 IMU=ERR(-1)（I2C 无应答）—— 传感器脱线、
     *    接触不良、或者总线被拉死都会这样。而 IMU 是**定角转弯的唯一反馈**，
     *    它一掉线转弯功能直接瘫痪。
     *    原来唯一的恢复办法是**断电重启**，但车已经装好、还接着电池，
     *    每次都要拆/断电非常麻烦。
     *    有了这条命令：不重启、不拆机，发一次就能重新初始化。
     *
     * ⚠️ 顺序必须是 **TOF 先、IMU 后**：
     *    I2C1 外设（PB8/PB9）是在 tof_init() 里配好的，imu.c 只是拿它的句柄用
     *    （见 imu.c 顶部注释 + tof.h 的 board_i2c1()）。
     *    顺序反过来 IMU 会因为没有 I2C 外设而初始化失败。
     * ⚠️ 重新初始化期间传感器有几毫秒不可用，所以**车必须停着**。*/
    if ((*p == 'R') || (*p == 'r')) {
      printf("OK  重新初始化 I2C 传感器（顺序：TOF 先配 I2C，再 IMU）…\r\n");
      tof_init(); /* 第一：配好 I2C1 外设 */
      imu_init(); /* 第二：IMU 用同一条总线 */
      printf("    TOF %s   IMU %s\r\n", tof_online() ? "OK" : "失败", imu_online() ? "OK" : "失败");
      if (!imu_online()) {
        printf("    ⚠️ IMU 还是不行 —— 它掉线会让**定角转弯失效**。检查：\r\n");
        printf("       1) IMU 模块在排母上是否插紧（共 10 个针脚）\r\n");
        printf("       2) 发 E 看调度表、发 I 看错误码\r\n");
        printf("       3) 都不行就断电重插模块\r\n");
      } else {
        printf("    ⚠️ IMU 刚初始化完，航向是无效的 —— 请发 J C 做零偏标定（车保持静止）\r\n");
      }
      break;
    }

    /* ---------- D T / D I：读 I2C 模块的 ID（2026-10-07 加，排查"认没认到传感器"）---------- */
    if ((*p == 'T') || (*p == 't')) {
      uint16_t id = 0;
      if (tof_read_model_id(&id))
        printf("OK  TOF 模块 ID = 0x%04X（VL53L1X 正常是 0xEACC）\r\n", (unsigned)id);
      else
        printf("ERR TOF 读不到 ID（模块没应答）—— 发 D R 重新初始化，或发 D R 看总线扫描\r\n");
      break;
    }
    if ((*p == 'I') || (*p == 'i')) {
      uint8_t id = 0;
      if (imu_read_chip_id(&id))
        printf("OK  IMU 模块 ID = 0x%02X（BMI270 正常是 0x24）\r\n", (unsigned)id);
      else
        printf("ERR IMU 读不到 ID（I2C 无应答）—— 发 D R 重新初始化，或发 I 看错误码\r\n");
      break;
    }

    /* ---------- D：单次测距 ---------- */
    if (!tof_online()) {
      printf("ERR TOF 未就绪（初始化失败或掉线）—— 发 D R 重新初始化试试\r\n");
      tof_dump_bus();
      break;
    }
    mm = tof_read_mm();
    if (mm == TOF_MM_INVALID) {
      printf("OK  TOF 无效 (RangeStatus=%u) —— 太远/太近/反光太弱/正在测下一帧\r\n",
             (unsigned)tof_range_status());
    } else {
      printf("OK  TOF %u mm (RangeStatus=%u)\r\n", (unsigned)mm, (unsigned)tof_range_status());
    }
    break;
  }

  case 'I': /* I  查看 IMU：姿态 / 航向 / 标定 / 清零 */
  {
    float ax, ay, az, gx, gy, gz;
    if (!imu_online()) {
      printf("ERR IMU 未就绪（先看开机日志或发 D 扫 I2C 总线）\r\n");
      break;
    }
    imu_accel(&ax, &ay, &az);
    imu_gyro(&gx, &gy, &gz);
    printf("OK  IMU accel 前%+.2f 右%+.2f 上%+.2f m/s² | gyro 前%+.1f 右%+.1f 上%+.1f °/s\r\n", (double)ax,
           (double)ay, (double)az, (double)gx, (double)gy, (double)gz);
    printf("    航向 %+.1f°  偏航率 %+.1f°/s  %s\r\n", (double)imu_heading(), (double)imu_yaw_rate(),
           imu_calibrated() ? "（已标定）" : "（未标定：发 J C 做零偏标定）");
    break;
  }

  case 'O': /* O 1/0/D/S  控制环黑匣子（100 Hz 记录，事后倾倒）
             *
             * 🔴 给"调参抓数"用：控制环跑 100 Hz，而调参模式只能 50 Hz 打、
             *    常规遥测 1 Hz —— 低采样率看控制环会**混叠**，波形是假的。
             *    黑匣子在 RAM 里按 100 Hz 记满 20 秒，事后整批倒出，
             *    既能看到每一个控制周期，又不占串口、不影响控制。*/
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == '1')
      bb_start_manual();
    else if (sub == '0')
      bb_stop();
    else if (sub == 'D' || sub == 'd')
      bb_dump();
    else if (sub == 'S' || sub == 's')
      bb_status();
    /* 🔴 P1 里程（挂在 `O` 下面而不是新建字母 —— 26 个字母已全占满，
     *    而且黑匣子和里程本来就是配套用的：清零 → 推车 → 倒数据）。*/
    else if (sub == 'M' || sub == 'm') {
      odom_reset();
      race_odom_reset();
      printf("OK  里程已清零（L=0 R=0）—— 现在推车，推完发 O S 或 O D\r\n");
    } else if (sub == 'P' || sub == 'p') {
      printf("OK  里程 L=%ld mm  R=%ld mm  平均=%ld mm\r\n", (long)odom_left_mm(), (long)odom_right_mm(),
             (long)odom_avg_mm());
      printf("    原始 counts  L=%ld  R=%ld\r\n", (long)odom_left_counts(), (long)odom_right_counts());
      printf("    标称 1 m = %.0f counts（换算 %.4f mm/count）\r\n", (double)SPD_COUNTS_PER_MPS,
             (double)(1000.0f / SPD_COUNTS_PER_MPS));
    } else {
      printf("---- 黑匣子（控制环 100 Hz 记录）----\r\n");
      printf("  O 1     开始记录（清空，可记 20 秒）\r\n");
      printf("  O 0     停止记录\r\n");
      printf("  O D     倾倒数据（每行 B,t_ms,tgt,act,out,err,actR,outR,...）\r\n");
      printf("  O S     看状态\r\n");
      printf("  O M     里程清零（🔴 P1 测距前必须做）\r\n");
      printf("  O P     看当前里程（mm，不用倒数据）\r\n");
      printf("  用途   抓 10 ms 级的真实波形，避免低采样率混叠\r\n");
      printf("--------------------------------------\r\n");
    }
    break;
  }

  case 'M': /* M 0/1 调参模式 · M D 死区自测 · M ? 说明 */
  {
    char sub;
    float val = 0.0f;
    sub = parse_sub(s + 1, &val, 0);

    if (sub == '0' || sub == '1') {
      g_tune = (uint8_t)(sub - '0');
      printf("OK  调参模式 %s（%u ms 一条，用 PC 脚本抓更好读）\r\n", g_tune ? "ON" : "OFF",
             (unsigned)TUNE_PERIOD_MS);
    } else if (sub == 'D') {
      /* 死区自测：轮子会被驱动，必须架空（见 §调参撞墙检查表 ②）*/
      start_deadzone_sweep();
    } else if (sub == 'W') {
      /* M W <ms>：指令看门狗超时（0 = 关）。没参数 = 查询 */
      if (parse_count(s + 1) != 0) {
        uint32_t ms = (uint32_t)val;
        if (ms != 0U && ms < 300U) ms = 300U;
        if (ms > 10000U) ms = 10000U;
        g_wd_ms = ms;
      }
      printf("OK  指令看门狗 = %lu ms（0 = 关；默认 1000 = 1 秒。"
             "⚠️ 只管**串口**：串口发的动力掉线会斜坡停车+上锁；WiFi 发的动力**不受管**）\r\n",
             (unsigned long)g_wd_ms);
      if (failsafe_locked())
        printf("    ⚠️ 当前**已上锁**：只认中位（X 或 L0 + R0），动力命令一律拒绝\r\n");
    } else if (sub == 'Z') {
      /* 🔴 M Z <ms>：保护停车的**斜坡时长**（默认 150 ms）。
       *    为什么不是硬停：硬停会点头、啃齿轮，而且丢链路时车往往正在跑。
       *    ⚠️ `X` 急停**始终是硬停**，安全动作不跟着变软。*/
      if (parse_count(s + 1) != 0) {
        uint32_t ms = (uint32_t)val;
        if (ms != 0U && ms < 30U) ms = 30U;
        if (ms > 2000U) ms = 2000U;
        g_ramp_stop_ms = ms;
      }
      printf("OK  保护停车斜坡 = %lu ms（0 = 硬停；X 急停始终硬停）\r\n", (unsigned long)g_ramp_stop_ms);
    } else if ((sub == 'F') || (sub == 'I') || (sub == 'R')) {
      /* 🔴 2026-10-04 加：速度环那几个"原本是宏"的参数改成运行时可调（省掉重烧）。
       *      M F <前馈>      默认 0.41（死区 0.42 略下方）
       *      M I <积分限幅>  默认 0.85
       *      M R <目标斜坡>  默认 20000 counts/s² */
      float ff, imax, ramp, dmax;
      speed_get_limits(&ff, &imax, &ramp, &dmax);
      if (parse_count(s + 1) != 0) {
        if (sub == 'F') ff = val;
        if (sub == 'I') imax = val;
        if (sub == 'R') ramp = val;
        speed_set_limits(ff, imax, ramp, dmax);
        speed_get_limits(&ff, &imax, &ramp, &dmax);
      }
      printf("OK  速度环 FF=%.3f 积分限幅=%.3f 斜坡=%.0f 输出上限=%.2f\r\n",
             (double)ff, (double)imax, (double)ramp, (double)dmax);
    } else if ((sub == 'L') || (sub == 'S')) {
      /* 循迹环限幅 / 斜率 / **丢线停**：`M L <m/s> [m/s2] [丢线停ms]` · `M S <m/s2>`
       *   🔴 2026-10-07（用户："现在网页可调参数挺少的 / 写死了吗"）：丢线停原来是**只读**的
       *   （track_set_limits() 每次都把读回来的值原样传回去）⇒ 现在 `M L` 能带第三个数字一起设。*/
      float smax, slew, v[3];
      uint32_t lost;
      int ng;
      track_get_limits(&smax, &slew, &lost);
      if (parse_count(s + 1) != 0) {
        /* ⚠️ 先跳过子命令字母再解析数字（parse_floats 会把字母当成一个数，见 M G 的教训）*/
        const char *pnum = s + 1;
        while ((*pnum == ' ') || (*pnum == '\t')) pnum++;
        if (*pnum != '\0') pnum++;
        ng = parse_floats(pnum, v, 3);
        if (sub == 'L') {
          if (ng >= 1) smax = v[0];
          if (ng >= 2) slew = v[1];
          if (ng >= 3) lost = (uint32_t)v[2];
        } else {
          if (ng >= 1) slew = v[0];
        }
        track_set_limits(smax, slew, lost);
        track_get_limits(&smax, &slew, &lost);
      }
      printf("OK  巡线限幅=%.3f m/s 斜率=%.2f m/s2 丢线停=%lums\r\n",
             (double)smax, (double)slew, (unsigned long)lost);
    } else if (sub == 'Y') {
      /* 🔴 P2.5 陀螺领弯：M Y <K> 设增益 / M Y 0 关闭 / M Y 无参 = 查询
       *    K 是"舵(m/s) per 横摆率(度/秒)"，默认 0.0007。*/
      float K; uint8_t on;
      track_get_yaw(&K, &on);
      if (parse_count(s + 1) != 0) {
        track_set_yaw(val, (uint8_t)(val > 0.0f));
        track_get_yaw(&K, &on);
      }
      printf("OK  陀螺领弯 %s K=%.5f（0 = 关；调大＝压得更狠）\r\n",
             on ? "ON" : "OFF", (double)K);
    } else if (sub == 'X') {
      int count = parse_count(s + 1);
      if (count != 0) {
        if (count != 1 || !(val >= 0.0f && val <= 9.0f) || val != (float)(uint8_t)val) {
          printf("ERR M X 须为 0–9 的整数（0 = 关闭终点停车）\r\n");
          break;
        }
        track_set_cross_stop((uint8_t)val);
      }
      if (track_cross_stop() == 0U)
        printf("OK  横带继续计数，终点停车已关闭（M X 0）\r\n");
      else
        printf("OK  跑完一圈的判据：数到第 %u 条黑横带就停（M X <n>）\r\n",
               (unsigned)track_cross_stop());
    } else if (sub == 'N') {
      int count = parse_count(s + 1);
      if (count != 0) {
        if (val != 0.0f && val != 1.0f && val != 2.0f && val != 3.0f) {
          printf("ERR M N 参数须为 0、1、2 或 3\r\n");
          break;
        }
        if (track_following()) {
          printf("ERR 请先停止巡线，再切换丢线策略\r\n");
          break;
        }
        if (count > 1) {
          float ticks;
          parse_sub(s + 1, &val, &ticks);
          if (count != 2 || val != 1.0f || !(ticks >= 1.0f && ticks <= 20.0f) || ticks != (float)(uint8_t)ticks) {
            printf("ERR 用 M N 1 <1–20 的整数> 设置自旋确认拍数\r\n");
            break;
          }
          track_set_spin_lost_ticks((uint8_t)ticks);
        }
        track_set_loss_mode((track_loss_mode_t)val);
      }
      printf("OK  丢线策略=%u（0 停车，1 自旋，2 摆动，3 按场景；自旋确认 %u 拍，摆动 %u 拍，停车 %u 拍）\r\n",
             (unsigned)track_loss_mode(), (unsigned)track_spin_lost_ticks(),
             (unsigned)TRK_SWAY_LOST_TICKS, (unsigned)TRK_NO_SPIN_LOST_TICKS);
    } else if (sub == 'H') {
      float angle, ratio, requested_ratio;
      track_get_sway(&angle, &ratio);
      int count = parse_count(s + 1);
      if (count != 0) {
        if (track_following()) {
          printf("ERR 请先停止巡线，再调整摆动参数\r\n");
          break;
        }
        parse_sub(s + 1, &angle, &requested_ratio);
        track_set_sway(angle, count >= 2 ? requested_ratio : ratio);
        track_get_sway(&angle, &ratio);
      }
      printf("OK  摆动找线：最大摆角 ±%.1f°，速度比例 %.2f（0.50 为标准，低于 0.50 进一步降速）\r\n",
             (double)angle, (double)ratio);
    } else if (sub == 'G') {
      /* 🔴 2026-10-07：`M G [自旋] [一级] [阻尼拍数] [上限度]` —— P4（脱线找回）参数。
       *   为什么用 G：`M` 里 A/B/E/H/J/K/N/Q/U/V 都空着，G 与"巡线 G"不冲突（这是 M 的子命令）。
       *   无参 = 只查询；给了几个就改几个（后面没给的不动）。*/
      float spin, spin1, maxdeg, v[4];
      uint8_t damp;
      int ng;
      track_p4_get(&spin, &spin1, &damp, &maxdeg);
      /* ⚠️ 必须先用 parse_count() 判断"到底有没有给数字"：
       *   parse_floats() 对 "M G" 这种**只有字母**的输入也会返回 1（atof("G") = 0）
       *   ⇒ 会把自旋写成 0（被钳到 0.05）。实测当场踩过一次：发 `M G` 查询，回来 自旋=0.05。*/
      if (parse_count(s + 1) != 0) {
        /* ⚠️⚠️ 必须**跳过子命令字母**再解析数字：parse_floats() 是"见 token 就 atof"，
         *   从 s+1（" G 0.13 …"）开始的话，会把字母 G 当成第一个数（atof("G")=0）
         *   ⇒ 整体错位一格 ⇒ 四个值全变成钳位后的最小值（实测：发 0.13/0.11/3/100
         *     回来是 0.05/0.05/1拍/30°）。*/
        const char *pnum = s + 1;
        while ((*pnum == ' ') || (*pnum == '\t')) pnum++;
        if (*pnum != '\0') pnum++;              /* 跳过 'G' */
        ng = parse_floats(pnum, v, 4);
        if (ng >= 1) spin   = v[0];
        if (ng >= 2) spin1  = v[1];
        if (ng >= 3) damp   = (uint8_t)v[2];
        if (ng >= 4) maxdeg = v[3];
        track_p4_set(spin, spin1, damp, maxdeg);
        track_p4_get(&spin, &spin1, &damp, &maxdeg);
      }
      printf("OK  P4 脱线找回：自旋=%.2f 一级=%.2f 阻尼=%u拍 上限=%.0f°"
             "（M G <自旋> <一级> <阻尼拍> <上限>）\r\n",
             (double)spin, (double)spin1, (unsigned)damp, (double)maxdeg);
    } else if ((sub == 'C') || (sub == 'T') || (sub == 'O') || (sub == 'P')) {
      /* 转向环：M C <CPS> · M T <容差度> · M O <超时ms> · M P <预测系数> */
      float cps, tol, pred;
      uint32_t to;
      turn_get_cfg(&cps, &tol, &to, &pred);
      if (parse_count(s + 1) != 0) {
        if (sub == 'C') cps = val;
        if (sub == 'T') tol = val;
        if (sub == 'O') to = (uint32_t)val;
        if (sub == 'P') pred = val;
        turn_set_cfg(cps, tol, to, pred);
        turn_get_cfg(&cps, &tol, &to, &pred);
      }
      printf("OK  转向环 CPS=%.0f 容差=%.1f度 超时=%lums 预测=%.3f\r\n",
             (double)cps, (double)tol, (unsigned long)to, (double)pred);
    } else {
      printf("---- 调参模式说明 ----\r\n");
      printf("  M 1 / M 0   调参模式 开/关（每 %u ms 一条）\r\n", (unsigned)TUNE_PERIOD_MS);
      printf("  M D         死区自测（⚠️ 轮子会转，必须先架空！）\r\n");
      printf("  M W <ms>    指令看门狗超时（默认 1000；占空比非零却没命令就停车+上锁）\r\n");
      printf("              ⚠️ 只管**串口**：WiFi 发的动力不受看门狗管（一直做）\r\n");
      printf("  M Z <ms>    保护停车的斜坡时长（默认 150；0 = 硬停。X 急停始终硬停）\r\n");
      printf("  ---- 运行时改参数（不用重烧）----\r\n");
      printf("  M F <ff>    速度环前馈（默认 0.41）\r\n");
      printf("  M I <int>   速度环积分限幅（默认 0.85）\r\n");
      printf("  M R <ramp>  速度环目标斜坡 counts/s2（默认 20000）\r\n");
      printf("  M L <m/s>   巡线转向限幅（**默认自动 = 0.9xbase**；手设过才固定）\r\n");
      /* 🔴 2026-10-07 加：**P4 参数**这次一并进 M 的帮助，别让"看不见"的东西继续看不见。*/
      printf("  M N [0|1|2|3] 丢线策略：停车 / 自旋 / 摆动 / 按场景（默认 2）\r\n");
      printf("  M N 1 [拍数]  设置 P4 自旋进入确认（当前 %u 拍）\r\n", (unsigned)track_spin_lost_ticks());
      printf("  M H [最大摆角] [速度比例]   查询或调整摆动找线参数\r\n");
      printf("  M G [自旋][一级][阻尼拍][上限度]  P4 脱线找回（默认 0.13 / 0.11 / 3 拍 / 100°）\r\n");
      printf("  M S <m/s2>  巡线转向斜率（**默认自动 = 36xbase**；手设过才固定）\r\n");
      printf("  M C <cps>   转向环轮速（默认 1200）\r\n");
      printf("  M T <deg>   转向环到位容差（默认 2.0）\r\n");
      printf("  M O <ms>    转向环超时（默认 6000）\r\n");
      printf("  M P <k>     转向环预测系数（默认 %.2f）\r\n", (double)TURN_PRED_K_DEF);
      printf("  建议   配合 tools/tune.py 抓数据，自动算超调/上升时间\r\n");
      printf("----------------------\r\n");
    }
    break;
  }

  case 'J': /* J C = 零偏标定 / J R = 航向清零 */
  {
    char sub = 0;
    const char *p = s + 1;
    while ((*p == ' ') || (*p == '\t'))
      p++;
    sub = *p;
    if ((sub == 'C') || (sub == 'c')) {
      if (wd_power_on() || track_following() || auto_avoid_active() ||
          turn_busy() || failsafe_ramp_active()) {
        printf("ERR 请先停车再标定 IMU\r\n");
        break;
      }
      printf("IMU: 标定中…请保持小车静止\r\n");
      imu_calibrate();
      if (!imu_calibrated()) printf("ERR IMU 标定未完成\r\n");
    } else if ((sub == 'R') || (sub == 'r')) {
      imu_reset_heading();
      printf("OK  航向已清零\r\n");
    } else {
      printf("ERR 用法: J C = 零偏标定（车要静止）/ J R = 航向清零\r\n");
    }
    break;
  }

  case 'Y': /* Y <度>  定角度原地转弯（正 = 左转）*/
  {
    const char *p = s + 1;
    float deg;

    while ((*p == ' ') || (*p == '\t'))
      p++;
    /* 🔴 2026-10-04 删除 `Y H`（高频航向输出）—— 它的用途已被两样东西完全覆盖：
     *    · 事后分析：`Y` 转弯时自动 `bb_start()`，黑匣子 100 Hz 记了
     *      航向/偏航率/转弯中（第 8/9/10 列）+ 目标/实测/输出 → `tools/turntest.py` 分析的是它；
     *    · 实时观察：`M 1` 调参模式每 20 ms 一行，也带航向。
     *  留着这一小段只为给旧习惯一个明确回复（而不是静默变成"转 0 度"）。*/
    if ((*p == 'H') || (*p == 'h')) {
      printf("ERR Y H 已删除（2026-10-04）：实时看用 M 1；事后分析用黑匣子 O D（转弯会自动记录）\r\n");
      break;
    }
    if (*p == '\0') { /* 只发 Y：查当前航向 */
      printf("OK  航向 %+.1f°  转弯%s\r\n", (double)imu_heading(), turn_busy() ? "进行中" : "空闲");
      break;
    }
    if (!imu_online()) {
      printf("ERR IMU 未就绪\r\n");
      break;
    }
    if (!imu_calibrated()) {
      printf("ERR 先做零偏标定：J C（车必须静止）\r\n");
      break;
    }

    deg = (float)atof(p);
    if (turn_to(deg))
      printf("OK  开始转弯：当前 %+.1f° → 目标 %+.1f°（误差容差 ±2°）\r\n", (double)imu_heading(),
             (double)(imu_heading() + deg));
    else
      printf("ERR 无法启动（IMU 未就绪/未标定）\r\n");
    break;
  }

  case 'T':
    g_telemetry = (uint8_t)(g_telemetry ? 0U : 1U);
    printf("OK  遥测 %s\r\n", g_telemetry ? "开" : "关");
    break;

  case '?':
  case 'H': /* H = 帮助的别名（历史习惯），真正的帮助就是 ? */
    cmd_help();
    break;

  case '-': /* 🔴 静默 no-op / 分帧标记（见文件头"重同步字符"的说明）。
             * ⚠️ 必须**什么都不做、什么都不打** —— 它可能被自动发送，
             *    一串回执会把命令台刷满（这正是这一轮反复踩的坑）。*/
    break;

  default:
    printf("ERR 不认识的命令: %s\r\n", s);
    break;
  }
}

/* ================================================================ 主循环任务
 * 🔴 每个任务都必须是**非阻塞**的：sched_run() 按周期调用它们，
 *    任何一个卡住都会把整张表的时序拖垮（调度器会记 miss，用 `E` 能看出来）。
 * ------------------------------------------------------------------------- */
