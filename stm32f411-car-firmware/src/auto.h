/**
 * @file    auto.h
 * @brief   自动避障巡航（"看到障碍就绕/掉头"）—— 依赖 速度环 + VL53L1X
 *
 *  状态机：前进 → 前方 < 阈值 → 停 → 后退一点 → 原地转向 → 继续前进 …
 *  每次转向方向**交替**（左、右、左…），避免在墙角反复卡同一侧。
 *
 *  ⚠️ 真跑之前请先架空确认方向；地面上第一次跑请把速度设小（A S 0.2）。
 */
#ifndef __AUTO_H
#define __AUTO_H

#include "board.h"
#include <stdint.h>

void        auto_init(void);
void        auto_enable(uint8_t on);
uint8_t     auto_enabled(void);
void        auto_set_speed(float mps);        /* 巡航速度，默认 0.30 m/s */
float       auto_speed(void);
void        auto_set_threshold(uint16_t mm);  /* 避障阈值，默认 250 mm */
uint16_t    auto_threshold(void);
void        auto_tick(void);                  /* 主循环里反复调用 */
const char *auto_state_name(void);            /* "停"/"前进"/"后退"/"转向" */

#endif /* __AUTO_H */
