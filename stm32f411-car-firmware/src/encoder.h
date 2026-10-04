/**
 * @file    encoder.h
 * @brief   TIM3(左) / TIM4(右) 编码器接口 —— 硬件手册 §8.4
 */
#ifndef __ENCODER_H
#define __ENCODER_H

#include "board.h"
#include <stdint.h>

extern TIM_HandleTypeDef htim3;   /* 左编码器 PB4=A / PB5=B */
extern TIM_HandleTypeDef htim4;   /* 右编码器 PB6=A / PB7=B */

void    enc_init(void);
int32_t enc_left_delta(void);     /* 读取并清零：自上次调用以来的计数增量（独占式）*/
int32_t enc_right_delta(void);
void    enc_reset(void);

/* ---- 累计器 API：多个使用者各取各的一份 ----
 * 🔴 enc_left_delta() 是"读了就清零"的，两个使用者同时用会互相偷数据
 *    （踩过一次：速度环每 10 ms 取空一次，1 秒的遥测只能捡到 10 ms 的残留，
 *      网页上转速直接小 100 倍）。
 *    所以在主循环里尽量频繁地 enc_poll() 累加，各使用者用 enc_take(id, wheel) 取走自己那份。*/
#define ENC_C_SPEED   0     /* 速度环：10 ms 一次 */
#define ENC_C_TELEM   1     /* 遥测：1 s 一次 */
#define ENC_C_AUTO    2     /* 自动避障：转向里程 */
#define ENC_C_DIAG    3     /* 诊断：死区自测（开环扫占空比时看轮子转没转）*/
#define ENC_C_ODOM    4     /* 🔴 P1 里程积分：odom_tick() 每轮主循环取走 */
#define ENC_C_COUNT   5     /* ⚠️ 加通道时**必须**改这里，否则数组越界 */

void    enc_poll(void);
int32_t enc_take(int consumer, int wheel);   /* wheel: 0 = 左轮, 1 = 右轮 */

#endif /* __ENCODER_H */
