/**
 * @file    track.h
 * @brief   8 路灰度循迹（CN1）—— 通道选择 + ADC 读灰度值
 *
 *  硬件（硬件手册 §4.2 / §5.3 / §8.9）：
 *    CN1（XH2.54-6P）：1=5V · 2=AD2 · 3=AD1 · 4=AD0 · 5=OUT · 6=GND
 *    本板：PA5=AD0 · PA6=AD1 · PA7=AD2（输出）· PA4=OUT（**ADC1_IN4**）
 *
 *  通道真值表（厂家，AD2/AD1/AD0 = bit2/1/0）：
 *    X1=000  X2=001  X3=010  X4=011  X5=100  X6=101  X7=110  X8=111
 *    丝印 X1→X8 就是**车头方向从左到右**。
 *
 *  读法：设地址 → 等 ~60 µs 稳定 → 读 PA4。
 *  我们配的是 **ADC**，所以拿到的是 0~4095 的连续灰度（比数字量强得多）；
 *  若模块只输出数字量，读出来就只有 0 / 4095 两个极端值，同样能用。
 *
 *  极性：**白 = 高、黑线 = 低**（模块 OUT 的逻辑）。
 */
#ifndef __TRACK_H
#define __TRACK_H

#include "board.h"
#include <stdint.h>

#define TRK_CHANNELS    8

/* 关闭自旋找线时的全白停车确认。控制拍为 10 ms，可由编译器 -D 覆盖。 */
#ifndef TRK_NO_SPIN_LOST_TICKS
#define TRK_NO_SPIN_LOST_TICKS 20U
#endif
#define TRK_SWAY_LOST_TICKS 5U
#define TRK_SWAY_MIN_DEG 4
#define TRK_SWAY_MAX_DEG 45
#if TRK_NO_SPIN_LOST_TICKS < 1U || TRK_NO_SPIN_LOST_TICKS > 255U
#error "TRK_NO_SPIN_LOST_TICKS must be between 1 and 255"
#endif

void   track_init(void);
void   track_read_all(uint16_t *v);          /* v[0..7] = X1..X8 的 ADC 值 (0~4095) */
uint16_t track_raw(uint8_t ch);              /* 上一次读数里第 ch 路的原始值（网页画图用）*/
uint8_t  track_bitmap(void);                 /* 8 路压线位图：bit0=X1 … bit7=X8 */
void     track_adc_snapshot(uint8_t *values); /* X1…X8：ADC / 16，供黑匣子记录 */
float  track_error(const uint16_t *v);       /* 偏差：-1.0(线在最左) ~ +1.0(最右)，0=居中 */

/* ---- 巡线闭环（叠加在速度环之上：基础速度 ± 转向量）---- */
void   track_resume_after_avoidance(float steer);
void   track_follow(uint8_t on);             /* 开/关巡线 */
uint8_t track_following(void);
uint8_t track_recovery_active(void);
uint8_t track_recovery_braking(void);
void   track_set_speed(float mps);           /* 基础速度 */
float  track_speed(void);
typedef enum { TRK_SPRINT_OFF, TRK_SPRINT_NORMAL, TRK_SPRINT_TEST } track_sprint_mode_t;
void   track_set_sprint(track_sprint_mode_t mode);
float  track_sprint_speed(void);
uint8_t track_sprint_test(void);
void   track_set_gains(float kp, float kd);  /* 转向 P / D */
void   track_get_gains(float *kp, float *kd);
/* 🔴 P2.5「陀螺领弯」：舵改成对横摆角速度的内环（`M Y <K>` / `M Y 0` 关）*/
void   track_set_yaw(float K, uint8_t on);
void   track_get_yaw(float *K, uint8_t *on);
/* 🔴 2026-10-04 加：运行时可变（原来 TRK_STEER_MAX / SLEW / LOST_STOP 是宏）*/
void   track_set_limits(float steer_max, float slew, uint32_t lost_stop_ms);
void   track_get_limits(float *steer_max, float *slew, uint32_t *lost_stop_ms);
/* 🔴 2026-10-07：P4（脱线找回）参数运行时可调 + 找回/放弃计数（`M G` 改、`Q` 读）*/
typedef enum {
  TRK_LOSS_STOP = 0,
  TRK_LOSS_SPIN = 1,
  TRK_LOSS_SWAY = 2,
  TRK_LOSS_AUTO = 3
} track_loss_mode_t;
void   track_set_loss_mode(track_loss_mode_t mode);
track_loss_mode_t track_loss_mode(void);
void   track_set_spin_lost_ticks(uint8_t ticks);
uint8_t track_spin_lost_ticks(void);
void   track_set_sway(float angle_deg, float speed_ratio);
void   track_get_sway(float *angle_deg, float *speed_ratio);
void   track_p4_set(float spin_mps, float spin_s1_mps, uint8_t damp_ticks, float max_deg);
void   track_p4_get(float *spin_mps, float *spin_s1_mps, uint8_t *damp_ticks, float *max_deg);
void   track_p4_stats(uint32_t *ok, uint32_t *fail);
void   track_tick(void);                     /* 主循环里反复调用（内部 5 ms 自定时）*/
float  track_last_error(void);
float  track_last_steer(void);

/* 上车自动扫参：固件自己跑几组 kp，用黑匣子 tag 分组，一次倾倒对比 */
void    track_sweep_start(void);
void    track_sweep_tick(void);
uint8_t track_sweep_busy(void);               /* 上一次的转向量（m/s）—— 黑匣子/自动调参用 */
uint8_t track_line_lost(void);               /* 8 路全白 = 丢线 */
uint8_t track_channel_count(void);           /* 上一次读数里"压线"的通道数 */
/* 🔴 2026-10-06：数到第几条黑横带停车（`M X <n>`）。
 *   一圈实际有 4 条（起始线/十字A/十字B/起始线）⇒ 数 4 才停在起始线。*/
void    track_set_cross_stop(uint8_t n);
uint8_t track_cross_stop(void);
uint16_t track_cross_count(void);
uint8_t track_finished(void);
uint16_t track_recovery_entries(track_loss_mode_t mode);

#endif /* __TRACK_H */
