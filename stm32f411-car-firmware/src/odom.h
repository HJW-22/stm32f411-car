/**
 * @file    odom.h
 * @brief   里程积分（吃双编码器）—— P1
 *
 *  换算：编码器 1456 counts/转、轮径 65 mm ⇒ 1 m = 7130.3 counts。
 *  直接复用 speed.h 的 SPD_COUNTS_PER_MPS，不在这里重写数字。
 *
 *  单独一个模块的原因：
 *    ① 编码器增量是"读了就清零"的，里程要占独立消费者 ENC_C_ODOM，
 *       否则会和速度环/遥测互相偷数据（见 encoder.h）。
 *    ② 内部用 int32 存 counts 累计，只在取值时换算成毫米 —— 避免长时间累加浮点掉精度。
 *    ③ 左右分开报：只报平均会把"有一轮没转"掩盖掉。
 *
 *  用法：O M 清零 → 推车 → O P 读里程（或 O D 倒黑匣子，含全程里程）。
 */
#ifndef __ODOM_H
#define __ODOM_H

#include <stdint.h>

void    odom_reset(void);           /* 清零（测距前必须调）*/
void    odom_tick(void);            /* 每轮主循环调一次，紧跟 enc_poll() */

int32_t odom_left_mm(void);         /* 累计里程（mm，带符号）*/
int32_t odom_right_mm(void);
int32_t odom_avg_mm(void);          /* 两轮平均；原地转圈时≈0 是对的（位移为零）*/

int32_t odom_left_counts(void);     /* 原始累计 counts（调试用）*/
int32_t odom_right_counts(void);

#endif /* __ODOM_H */
