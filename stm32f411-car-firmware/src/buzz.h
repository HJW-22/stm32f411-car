/**
 * @file    buzz.h
 * @brief   蜂鸣器软件 PWM（音量/音色可调）
 *
 * 🔴 2026-10-07（用户："蜂鸣器你之前说可以 pwm 调的声音低一些（软件 pwm），可行性高吗"）
 *
 * 硬件：**有源**蜂鸣器（自带 2.7 kHz 振荡），PB10 → R15 220R → **Q2 栅极**（MOSFET 开关）。
 *   · 有源蜂鸣器的音调由它自己决定，**PWM 改不了音调**，只能改**响度**（平均驱动）
 *     和音色（斩波频率）。
 *   · PB10 **没有可用的定时器 PWM 复用**：它唯一的 PWM 复用是 TIM2_CH3，
 *     而 TIM2 四路通道全被电机占用（每个电机 IN1/IN2 两路）⇒ 只能**软件斩波**。
 *   · 想做"真正换音调"要换**无源蜂鸣器** + 用 PWM 频率定音（那时占空比就是音量）。
 *
 * 实现：TIM5 更新中断（默认 16 kHz）里按占空比翻 PB10，8 拍一个斩波周期
 *   ⇒ 斩波频率 = 中断频率 / 8，占空比 = 高电平拍数 / 8（12.5% 一档）。
 *   · ISR 极短（读相位 → 写一个 GPIO），16 kHz 下 CPU 占用 < 1%
 *   · 只在"要响"的时候启动 TIM5，响完自动停 ⇒ 平时零开销
 */
#ifndef __BUZZ_H
#define __BUZZ_H

#include <stdint.h>

void    buzz_init(void);                      /* 配 TIM5（先不启动；引脚由 bsp_init 配好）*/
void    buzz_ms(uint32_t ms);                 /* 非阻塞响 ms 毫秒（用当前斩波/占空比）*/
void    buzz_off(void);
uint8_t buzz_active(void);                    /* 1 = 正在响 */

/* 斩波频率 200~8000 Hz · 占空比 1~100% */
void    buzz_set(uint32_t chop_hz, uint8_t duty_pct);
void    buzz_get(uint32_t *chop_hz, uint8_t *duty_pct);

/* 自检用：累计 ISR 拍数 / 其中"高电平"拍数 ⇒ 响一次就能算出真实占空比 */
void    buzz_stats(uint32_t *ticks, uint32_t *on_ticks);

void    buzz_isr(void);                       /* TIM5 更新中断里调用 */

#endif /* __BUZZ_H */
