/**
 * @file    app.h
 * @brief   🔴 2026-10-04 新增：main.c 拆分后，**跨文件共享的内部符号**都声明在这里
 *
 *  为什么需要它：拆分前这些全是 main.c 里的 `static`，拆分后 cmd.c / task.c 都要用：
 *    · 运行时状态：占空比命令、遥测开关、调参模式、高频航向开关、PWM 重载值、蜂鸣器到期时刻
 *    · 几个"谁都要用"的小函数：clampf / battery_volts / link_guard_stop / start_deadzone_sweep
 *    · 防撞保护（wall guard）的读写接口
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
 *  做法：`cmd_handle()` 每收到一条命令就刷新 g_last_cmd_ms；
 *        `task_enc()`（1 ms）里检查：占空比或速度环目标非零，却超过 g_wd_ms 没收到命令 ⇒ 停车。
 *  ⚠️ 上位机必须配合：只要占空比非零就要每 200 ms 发一条心跳（网页键盘已如此，滑块已补）。*/
extern uint32_t g_last_cmd_ms;   /* 最近一次收到上位机命令的时刻（cmd_handle 里刷新）*/
extern uint32_t g_cmd_count;     /* 收到的命令累计条数（给上位机看链路健康）*/
extern uint32_t g_wd_ms;         /* 看门狗超时 ms；0 = 关。默认 1000，M W <ms> 可改 */
extern uint8_t  g_wd_tripped;    /* 1 = 已经因为看门狗停过（收到新命令才复位）*/

/* ---- 谁都要用的小函数 ---- */
float   clampf(float v, float lo, float hi);
float   battery_volts(void);     /* 电池电压（V），12V 分压 ×6 */
void    link_guard_stop(void);   /* TCP 断开时的停车保护 */
void    start_deadzone_sweep(void);
void    motor_apply(void);       /* 按 g_pwm_arr 把 PWM 重新写进寄存器（F 命令用）*/   /* 死区自测（⚠️ 轮子会转，先架空）*/

/* ---- 防撞保护（实现在 task.c）---- */
uint8_t  wall_guard_on(void);
uint16_t wall_guard_mm(void);
uint8_t  wall_stopped(void);
void     wall_guard_set(uint8_t on);
void     wall_guard_set_mm(uint16_t mm);
void     wall_clear(void);

/* ---- 命令层入口（实现在 cmd.c）---- */
void     cmd_handle(char *s);


/* ---- 从 main.c 挪过来的周期/阈值宏（cmd.c 与 task.c 都要用）---- */
#define WALL_GUARD_MM 250U /* 默认：前方 25 cm 内停车 */
#define TUNE_PERIOD_MS 20U

/* ---- 电机输出（实现在 main.c）---- */
void    motor_set(uint32_t ch_fwd, uint32_t ch_rev, float duty);
void    motor_stop(void);
void    motor_drive(float duty_l, float duty_r);

#endif /* __APP_H */
