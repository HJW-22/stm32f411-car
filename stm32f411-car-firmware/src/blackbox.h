/**
 * @file    blackbox.h
 * @brief   控制环黑匣子：每个控制周期记一条，事后整批倒出（见 blackbox.c 的说明）
 *
 *  为什么要有它：控制环跑 100 Hz（10 ms），而调参模式只能 50 Hz（20 ms）打，
 *  常规遥测 1 Hz —— 用低采样率看高频率控制环 = **混叠**，看到的波形是假的。
 *  黑匣子在 RAM 里按 100 Hz 记满，事后一次倒出，不占用串口、不影响控制。
 */
#ifndef __BLACKBOX_H
#define __BLACKBOX_H

#include <stdint.h>

void bb_start(void);         /* 清空后开始自动扫参等独立记录 */
void bb_start_manual(void);  /* O 1：开录并保护数据，直到停止后导出 */
void bb_start_turn(void);    /* 自动记录转向，保留尚未导出的手动记录 */
void bb_stop(void);     /* O 0：停止记录 */
uint8_t bb_recording(void);
void bb_status(void);   /* O S：状态 */
void bb_dump(void);     /* O D：整批倾倒 */

/* 挂在**速度环同一个周期**上调用（每个控制周期一次）。
 * ⚠️ 必须与 speed_tick 同频（10 ms），否则记录的就不是控制环的真实节奏。*/
void bb_record(void);
void bb_record_tof(int16_t distance_mm, uint8_t status);
void bb_record_tof_roi(uint8_t region, int16_t distance_mm, uint8_t status);
void bb_record_wall(uint16_t distance_mm);
void bb_clear_race_stop(void);
void bb_record_race_stop(uint32_t now, uint32_t elapsed_ms, int8_t stage, const char *reason);

typedef enum {
  BB_AVOID_TRIGGER_MM = 1,
  BB_AVOID_BRAKE_MM,
  BB_AVOID_ANGLE_TENTHS,
  BB_AVOID_DIAG_PLAN_MM,
  BB_AVOID_DIAG_ACTUAL_MM,
  BB_AVOID_PARALLEL_PLAN_MM,
  BB_AVOID_PARALLEL_ACTUAL_MM
} bb_avoid_measure_t;
void bb_record_avoidance(bb_avoid_measure_t kind, int16_t value);

/* ---- 标号：给"上车自动扫参"用 ----
 * 一次记录里会跑好几组参数，靠 tag 分组，事后才分得清哪段是哪组。
 * 约定：tag = 组号 × 1000 + kp×100（如第 2 组 kp=0.15 → 2015）。*/
void    bb_set_tag(int16_t tag);
int16_t bb_tag(void);

#endif /* __BLACKBOX_H */
