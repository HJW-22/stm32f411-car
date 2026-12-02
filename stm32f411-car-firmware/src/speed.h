/**
 * @file    speed.h
 * @brief   速度环（前馈 + PI + 可选 D）—— 阶段 S3
 *
 *  为什么需要它：开环（直接给占空比）时，左右轮**不可能一致** ——
 *  电机个体差异、减速箱摩擦不同、电池电压下降……同样的占空比两轮转速能差 5~10%。
 *  速度环让"给多少速度"变成"给多少 m/s"，两轮自动对齐。
 *
 *  控制周期 10 ms；被控量 = 编码器 counts/s；输出 = 占空比 [-1, 1]。
 *  单位换算（1456 counts/转，轮径 65 mm → 0.2042 m/转）：
 *      counts/s = m/s × 7130.3 = rpm × 24.267
 */
#ifndef __SPEED_H
#define __SPEED_H

#include <stdint.h>

#define SPD_WHEEL_L          0
#define SPD_WHEEL_R          1

#define SPD_COUNTS_PER_MPS   7130.3f    /* 1 m/s    = 7130 counts/s */
#define SPD_COUNTS_PER_RPM   24.267f    /* 1 rpm    = 24.27 counts/s */
#define SPD_COUNTS_MAX       12000.0f   /* 目标上限（≈1.68 m/s，超出无意义）*/

void    speed_init(void);
void    speed_enable(uint8_t on);           /* 关时会把占空比归 0（安全）*/
uint8_t speed_enabled(void);

void    speed_set_target(int wheel, float counts_per_s);
void    speed_set_targets_with_ramp(float left_cps, float right_cps, float scale);
void    speed_set_both(float counts_per_s);
void    speed_set_mps(float mps);           /* 直接按 m/s 设两轮目标 */
void    speed_set_manual_mps(float left, float right);
uint8_t speed_manual_active(void);

void    speed_set_gains(float kp, float ki, float kd);
void    speed_get_gains(float *kp, float *ki, float *kd);

void    speed_tick(void);                   /* 主循环里反复调用，内部按 10 ms 自定时 */

float   speed_target(int wheel);            /* counts/s */
float   speed_actual(int wheel);            /* counts/s */
float   speed_output(int wheel);            /* 占空比 */

uint8_t  speed_stalled(void);               /* 堵转标志（**读不清零**）*/
void     speed_stall_clear(void);           /* 清堵转标志（`Z C`）*/
uint32_t speed_stall_count(void);           /* 堵转累计次数（只增）*/

/* 🔴 2026-10-06：**动态制动**（真刹车，不是断电溜车）。
 *   实测依据：目标写 0 时 `tgt=+0/+0 act=+4800/+4400 d=+0.00/+0.00`
 *   —— 占空比 0、轮子还在 4800 counts/s 转 ⇒ 那是"滑行"。
 *   用法：speed_enable(1) → speed_set_both(0) → speed_brake(1) → 等 N ms → speed_brake(0)。*/
void    speed_brake(uint8_t on);
uint8_t speed_braking(void);
/* 🔴 2026-10-06：**真刹车**——把两轮目标改成"反向追一个反向速度"，等于挂倒挡顶住。
 *   比 speed_brake() 有力得多（后者只是 −0.0004×转速 的轻点）。
 *   用法：speed_enable(1) → speed_brake_hold(1) → 等 N ms → speed_brake_hold(0)。*/
void    speed_brake_hold(uint8_t on);

/* 🔴 2026-10-04 加：运行时调参（原来这些是编译期宏；默认值见 speed.c 的 *_DEF）*/
void    speed_set_limits(float ff_duty, float int_max, float ramp_cps, float duty_max);
void    speed_get_limits(float *ff_duty, float *int_max, float *ramp_cps, float *duty_max);

#endif /* __SPEED_H */
