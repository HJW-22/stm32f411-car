/**
 * @file    turn.h
 * @brief   定角度原地转弯（靠 BMI270 航向闭环）—— 阶段 S6 的基础
 *
 *  为什么不用"时间/编码器"：
 *    · 按时间转：电池电压一变，同样 700 ms 转出的角度就不一样
 *    · 按编码器转：轮子打滑（地毯、急停）时里程对不上角度
 *    · 按**航向角**转：陀螺直接测"转了多少度"，这才是物理量本身
 */
#ifndef __TURN_H
#define __TURN_H

#include "board.h"
#include <stdint.h>

#define TURN_PRED_K_DEF 0.08f   /* pred = 角度误差 − 偏航率 × k */

void    turn_init(void);
uint8_t turn_to(float delta_deg);   /* 相对当前航向转 delta_deg（正 = 左转）；1 = 已启动，0 = 条件不满足 */
uint8_t turn_to_with_profile(float delta_deg, float cruise_scale, float ramp_scale);
void    turn_tick(void);            /* 主循环里反复调用 */
uint8_t turn_busy(void);
uint8_t turn_reached(void);         /* 最近一次转向进入到位容差 */
void    turn_stop(void);
float   turn_last_error(void);      /* 最近一次的角度误差（度）*/

/* 🔴 2026-10-04 加：转向环参数运行时可变（原来 TURN_CPS/容差/超时/预测系数都是宏）*/
void    turn_set_cfg(float cps, float tol_deg, uint32_t timeout_ms, float pred_k);
void    turn_get_cfg(float *cps, float *tol_deg, uint32_t *timeout_ms, float *pred_k);

/* 🔴 2026-10-04 加：转向环参数运行时可变（原来 TURN_CPS/容差/超时/预测系数都是宏）*/
void    turn_set_cfg(float cps, float tol_deg, uint32_t timeout_ms, float pred_k);
void    turn_get_cfg(float *cps, float *tol_deg, uint32_t *timeout_ms, float *pred_k);

#endif /* __TURN_H */
