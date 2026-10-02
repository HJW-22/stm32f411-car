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

/* ---- 累计器 API（给"多个使用者"共享，例如速度环 10 ms + 遥测 1 s）----
 * 🔴 enc_left_delta() 是"读了就清零"的，两个使用者同时用会互相偷数据。
 *    所以在主循环里尽量频繁地调 enc_poll() 做累加，
 *    谁要数据就 enc_take_xxx() 取走"自己那一份"。*/
void    enc_poll(void);
int32_t enc_take_left(void);
int32_t enc_take_right(void);

#endif /* __ENCODER_H */
