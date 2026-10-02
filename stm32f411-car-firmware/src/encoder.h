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
int32_t enc_left_delta(void);     /* 读取并清零：自上次调用以来的计数增量 */
int32_t enc_right_delta(void);
void    enc_reset(void);

#endif /* __ENCODER_H */
