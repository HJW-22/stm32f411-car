/**
 * @file    auto.h
 * @brief   避障（"绕过去、继续沿黑线跑"）—— **横向避让**，不接管整车
 *
 *  🔴🔴 2026-10-06 晚**重写**：原来的"180° 掉头状态机"已删除（用户决定）。
 *    原因：本赛道是**闭环** ⇒ 掉头 = 往回跑、永远跑不完；两侧都有障碍时
 *    还会在两条障碍之间无限来回转（实测：柜子 + 电阻包）。
 *    新设计：`auto_avoid_offset()` 给巡线叠加一个**横向避让量**，巡线一直在跑 ⇒
 *    不掉头、不脱线，障碍过去后避让量归零、自动回线。
 *
 *  ⚠️ 本模块**不再自己写轮子目标**（除了"避让超时 ⇒ 停车"那一条）。
 *     横向控制的唯一出口仍然是 `task_steer()` → `track_tick()`。
 */
#ifndef __AUTO_H
#define __AUTO_H

#include "board.h"
#include <stdint.h>

void        auto_init(void);
void        auto_enable(uint8_t on);
uint8_t     auto_enabled(void);
int8_t      auto_stage(void);                /* -1 关闭，0 守候，1–9 绕行阶段 */
void        auto_set_speed(float mps);        /* A S：绕行和回线各前进段设定速度 */
float       auto_speed(void);
void        auto_set_threshold(uint16_t mm);  /* 避障阈值，默认 400 mm（实测量程 ≥800）*/
uint16_t    auto_threshold(void);
void        auto_tick(void);                  /* 主循环里反复调用（`auto` 任务 20 ms）*/
const char *auto_state_name(void);            /* "关"/"守候"/"避让"/"回线" */
float       auto_avoid_offset(void);          /* 🔴 给巡线的横向避让量（m/s，带符号，正=往左）*/
float      auto_track_speed(float base_mps, uint32_t now);
float      auto_approach_speed_limit(float sprint_mps, float entry_mps, uint32_t now, const char **reason);
float      auto_track_steer(float steer, float base_mps, uint32_t now);
uint8_t    auto_avoid_active(void);          /* 🔴 1 = 正在转向/直行段（巡线需冻结横向控制）*/

/* 🔴 2026-10-06 深夜：绕行几何**运行时可改**（原来全是编译期宏 ⇒ 改一次要重烧一次）*/
void        auto_set_turn_deg(float deg);    /* ②④⑥ 转角（`A D <deg>`）；正 = 左转，往右由方向定 */
float       auto_turn_deg(void);
void        auto_set_diag_mm(float mm);      /* ③ 斜行段长度（`A E <mm>`，横移 = 斜行 × sinθ）*/
float       auto_diag_mm(void);
void        auto_set_rejoin_limit(float mm);  /* A L，0 = 使用 A E 的距离 */
float       auto_rejoin_limit(void);
float       auto_rejoin_limit_override_mm(void);
void        auto_set_para_mm(float mm);      /* A F：在 A T 处触发时的平行段基准 */
float       auto_para_mm(void);
void        auto_set_exit_clearance_mm(float mm); /* A J，0 = 沿用原平行段规划 */
float       auto_exit_clearance_override_mm(void);
void        auto_set_handoff_ramp_ms(uint32_t ms);
uint32_t    auto_handoff_ramp_ms(void);
void        auto_set_reserve_mm(float mm);   /* A B：斜行时保留的前方余量 */
float       auto_reserve_mm(void);
void        auto_set_dir(uint8_t right);     /* 绕行方向：1 = 往右绕（`A X 1/0`）*/
uint8_t     auto_dir_right(void);
void        auto_set_redo_max(uint8_t n);    /* 连续绕行护栏次数（`A R <n>`；0 = 关）*/
uint8_t     auto_redo_max(void);

#endif /* __AUTO_H */
