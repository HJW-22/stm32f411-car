/**
 * @file    app.h
 * @brief   🔴 2026-10-05 新增：main.c 拆分后，**跨文件共享的内部符号**都声明在这里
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
extern uint8_t  g_yaw_fast;      /* 1 = 高频航向输出（每 10 ms 一行，Y H 1）*/
extern uint16_t g_pwm_arr;       /* TIM2 的 ARR（PWM 频率 = 100 MHz/(ARR+1)）*/
extern uint32_t g_buzz_until;    /* 蜂鸣器到期时刻（0 = 没在响）；由 task_enc 负责关 */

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
#define YAW_FAST_MS 10U

/* ---- 电机输出（实现在 main.c）---- */
void    motor_set(uint32_t ch_fwd, uint32_t ch_rev, float duty);
void    motor_stop(void);
void    motor_drive(float duty_l, float duty_r);

#endif /* __APP_H */
