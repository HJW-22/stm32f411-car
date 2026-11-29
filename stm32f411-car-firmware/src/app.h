/**
 * @file    app.h
 * @brief   🔴 2026-10-04 新增：main.c 拆分后，**跨文件共享的内部符号**都声明在这里
 *
 *  为什么需要它：拆分前这些全是 main.c 里的 `static`，拆分后 cmd.c / task.c 都要用：
 *    · 运行时状态：占空比命令、遥测开关、调参模式、高频航向开关、PWM 重载值、蜂鸣器到期时刻
 *    · 几个"谁都要用"的小函数：clampf / battery_volts / link_guard_stop / start_deadzone_sweep
 *    · 防撞保护（wall guard）的读写接口
 *
 *  🔴 2026-10-04（第二轮）新增：**保护停车之后要"先回中位才解锁"（neutral-first）**——
 *     见下面 g_safe_lock / failsafe_locked / failsafe_unlock 的说明。
 *
 *  ⚠️ 这里只放"工程内部"的东西；芯片/外设的声明在 board.h 和各模块自己的头里。
 */
#ifndef __APP_H
#define __APP_H

#include <stdint.h>

/* ---- 运行时状态（定义在 main.c，谁都可以读写）---- */
extern float    g_duty_l;        /* 左轮手动占空比命令 -1.0~+1.0（开环用）*/
extern float    g_duty_r;        /* 右轮手动占空比命令 */
extern uint8_t  g_telemetry;     /* 1 = 每秒打一行遥测（T 命令切换）*/
extern uint8_t  g_tune;          /* 1 = 调参模式（每 20 ms 一行，M 1）*/
extern const uint16_t g_pwm_arr; /* TIM2 的 ARR，固定 20 kHz（🔴 只读；改了要动 board.h）*/
extern uint32_t g_buzz_until;    /* 蜂鸣器到期时刻（0 = 没在响）；由 task_enc 负责关 */

/* ---- 🔴 2026-10-04 指令看门狗（"信号没了必须停"）----
 *  背景：`link_guard_stop()` 只在 ESP 模块吐出 `CLOSED` 时才触发；
 *        WiFi 干扰 / 模块沉默 / 桥接被杀 / 上位机崩溃时它**不动作** —— 而开环
 *        `L`/`R` 的占空比没人清 ⇒ 车会一直跑（实测三种现象：继续直行 / 自转 / 完全不动）。
 *  做法：`cmd_handle()` 收到**真正把动力打出去**的命令才刷新 g_last_cmd_ms；
 *        `task_enc()`（1 ms）里检查：占空比或速度环目标非零，却超过 g_wd_ms 没收到命令 ⇒ 停车。
 *  ⚠️ 上位机必须配合：只要占空比非零就要每 100 ms 发一条心跳（网页键盘/滑块已如此）。
 *  🔴 2026-10-04 第二轮改了两点（都是实测踩出来的）：
 *    ① **喂狗规则收紧**：原来是"收到任意命令就喂狗"⇒ `Q`/`T`/`E` 这些查询也在喂，
 *       车在跑、上位机在刷遥测，看门狗永远不响。现在只有"动力真的打出去了"才喂。
 *    ② **触发时斜坡停车**（默认 150 ms，`M Z <ms>` 可改），而不是原来的硬停 ——
 *       硬停会点头/啃齿轮；`X` 急停**仍然是硬停**，安全动作不变软。*/
extern uint32_t g_last_cmd_ms;   /* 最近一次"把动力打出去"的时刻（cmd_handle 里刷新）*/
/* 🔴 2026-10-06：**看门狗只管串口**。记录"最后一条动力命令从哪条线来"：
 *    1 = 串口（受看门狗管，掉线会斜坡停车+上锁）
 *    2 = WiFi（**完全不受管**：网页让车动多久就动多久，车不看它的脸色）
 *    0 = 已回中位/停车
 *  为什么这样分（用户定的）：串口是唯一驾驶链路 ⇒ 只有它需要"信号丢了必须停"；
 *  WiFi 那边只用来调试/调参，链路断了由**网页侧**（5 秒没遥测就把整页锁死）兜底。*/
extern uint8_t  g_power_src;
extern uint32_t g_cmd_count;     /* 收到的命令累计条数（给上位机看链路健康）*/
extern uint32_t g_wd_ms;         /* 看门狗超时 ms；0 = 关。默认 **1000**（🔴 2026-10-05：1500 → 1000），
                                  * `M W <ms>` 可改，钳位 300~10000。
                                  * ⚠️ **自驾模式不看门狗**：巡线 `G 1` / 避障 `A 1` / 定角转弯 `Y`
                                  *    进行中时由控制环自己喂狗（它们本来就没有命令流，见 task.c）。
                                  *    手动模式 L/R/D/U/V 照旧严格判死。*/
extern uint8_t  g_wd_tripped;    /* 1 = 看门狗已经触发过（解锁才复位）*/
extern uint32_t g_ramp_stop_ms;  /* 保护停车的斜坡时长 ms（默认 150，M Z <ms> 可改）*/
extern uint32_t g_link_stop_tick;/* 链路守护触发斜坡的时刻（0 = 没有在进行）*/

/* ---- 🔴 2026-10-04 第二轮：neutral-first 上锁 ----
 *  问题（实测日志）：看门狗停车后，`cmd_handle()` 开头**每条命令**都清 g_wd_tripped，
 *  而上位机每 100~200 ms 就有一条心跳 ⇒ 上锁状态活不过一个心跳周期，
 *  车"停一下又 L=+0.60 R=+0.60 全速转"。
 *  规则：看门狗或链路守护触发 ⇒ **上锁**：
 *    · 拒绝一切"给动力"的命令（L/R 非零 · D · V · U · N L/R · G 1 · A 1），回明确的 ERR；
 *    · **只有中位能解锁**：`L 0` 且 `R 0` 都到过，或者一行 `X`（它同时清两轮，算一次原子中位）。
 *  ⚠️ `Y`（定角转弯）和 `M D`（死区自测）是**故意不在拦截清单里**的：
 *     它们是"人在车边上、明确要测"的诊断动作，而且 IMU/死区测试本来就要人守着。
 *     ⇒ 上锁拦的是"远程误操作/失控"，不是"人在现场的调试"。*/
extern uint8_t  g_safe_lock;      /* 1 = 已上锁：只收中位，不收动力 */

/* ---- 谁都要用的小函数 ---- */
float   clampf(float v, float lo, float hi);
float   battery_volts(void);     /* 电池电压（V）：ADC × BAT_MV_PER_COUNT，实物分压 5.5455（R8=22K）*/
void    link_guard_stop(void);   /* TCP 断开时的停车保护（走上锁 + 斜坡）*/
void    failsafe_lock(void);     /* 上锁（看门狗/链路守护都走这里）*/
uint8_t failsafe_locked(void);   /* 读锁状态（Q / 遥测用）*/
/* 解锁有**两条**路，别混：
 *   ① 逐轮命令（`L 0` / `R 0`）：要**两轮都到过中位**才放行 ⇒ failsafe_unlock_if_neutral()
 *   ② 一行 `X`（或 `D 0 0`）：它本身就是"两轮同时回中位" ⇒ failsafe_release()
 *   ⚠️ 别让 X 走①：刚上锁、还没收到过任何中位命令时，①会解锁失败 ⇒
 *      车就锁死了、只能断电。（2026-10-04 主机测试 hosttest 抓到的真 bug。）*/
uint8_t failsafe_unlock_if_neutral(void);
void    failsafe_clear_lock(void);  /* 无条件清锁（只给 X / D 0 0 这条原子中位用）*/
void    watchdog_stop(void);     /* 看门狗触发：斜坡停车（默认 150 ms）→ 上锁，不硬停 */
void    failsafe_ramp_tick(void);   /* 斜坡推进：由 task_enc（1 ms）调用 */
void    failsafe_ramp_abort(void);  /* 立刻放弃斜坡 + 硬停（X 急停走这里）*/
uint8_t failsafe_ramp_active(void); /* 1 = 斜坡还在进行 */
void    failsafe_release(void);     /* 一行 X：放弃斜坡 + 无条件清锁 */
void    start_deadzone_sweep(void);
uint8_t deadzone_busy(void);
void    motor_apply(void);       /* 按 g_pwm_arr 把 PWM 重新写进寄存器 */

/* ---- 防撞保护（实现在 task.c）---- */
uint8_t  wall_guard_on(void);
uint16_t wall_guard_mm(void);
uint8_t  wall_stopped(void);
void     wall_guard_set(uint8_t on);
void     wall_guard_set_mm(uint16_t mm);
void     wall_clear(void);

/* ---- 命令层入口（实现在 cmd.c）---- */
/* 🔴 2026-10-05：**命令来源必须显式传进来** —— 看门狗只认串口那条线的命令。
 *   为什么：用户决定「串口 = 唯一驾驶链路（也喂狗）；WiFi = 只管调试，一刀切死」。
 *   ⇒ `cmd_handle()` 里所有喂狗点都要问一句"这条命令是从哪来的"。
 *   两条路的收命令代码见 main.c 的主循环。*/
#define CMD_SRC_WIFI 0U   /* 从 ESP8266 / TCP 来的（WiFi）—— **不喂狗** */
#define CMD_SRC_SER  1U   /* 从 USART1 / DAP 虚拟串口来的 —— **喂狗** */
void     cmd_handle(char *s, uint8_t src);


/* ---- 从 main.c 挪过来的周期/阈值宏（cmd.c 与 task.c 都要用）---- */
#define WALL_GUARD_MM 250U /* 默认：前方 25 cm 内停车 */
#define TUNE_PERIOD_MS 20U

/* ---- 电机输出（实现在 main.c）---- */
void    motor_set(uint32_t ch_fwd, uint32_t ch_rev, float duty);
void    motor_stop(void);
void    motor_drive(float duty_l, float duty_r);

#endif /* __APP_H */
