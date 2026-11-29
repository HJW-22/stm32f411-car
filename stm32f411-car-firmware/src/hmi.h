/**
 * @file    hmi.h
 * @brief   人机交互三件套：按键（PB0 梯田）/ TFT（SPI2 + ST7789）/ WS2812B（PB2）
 */
#ifndef __HMI_H
#define __HMI_H

#include "board.h"
#include <stdint.h>

/* ---------------------------------------------------------------- 按键（PB0 / ADC_KEY）
 * 板上**丝印 KEY1–KEY4（从左到右）**，对应原理图 SW2–SW5（四键 ADC 梯田，硬件手册 §5.9）
 * R9 = 10K 上拉，各键经不同电阻对地：
 *   KEY1 = SW2 = R11 10K  -> 1.650 V -> 2048 counts（实测 2052）
 *   KEY2 = SW3 = R12 5.1K -> 1.114 V -> 1383      （实测 1380）
 *   KEY3 = SW4 = R13 2.2K -> 0.595 V ->  738      （BOM 写 2K，实际贴 2.2K）
 *   KEY4 = SW5 = 直连      -> 0 V     ->    0      （实测 0）
 *   都不按                -> 3.3 V   -> 4095
 * ⚠️ 按不实时接触电阻会串进来，读数偏高（实测见过 1816 / 2213）—— 那是没按到底。
 */
#define KEY_NONE        0
#define KEY1            1
#define KEY2            2
#define KEY3            3
#define KEY4            4

uint8_t  hmi_key_from_adc(uint16_t adc);     /* 传 adc_read(ADC_CHANNEL_8) 的结果 */
uint16_t hmi_key_raw(void);                  /* 3 次采样取中值后的原始 counts */
uint8_t  hmi_key_poll(void);                 /* 自己读一次 ADC 并判键 */

/* ---------------------------------------------------------------- TFT（LCD1 / ST7789，SPI2）*/
#define TFT_W           320
#define TFT_H           240

#define RGB565(r,g,b)   ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define C_BLACK         0x0000
#define C_WHITE         0xFFFF
#define C_RED           0xF800
#define C_GREEN         0x07E0
#define C_BLUE          0x001F
#define C_YELLOW        0xFFE0
#define C_CYAN          0x07FF
#define C_MAGENTA       0xF81F

void hmi_tft_init(void);                     /* 复位 + 厂家初始化序列 */
void hmi_tft_fill(uint16_t color);           /* 整屏填色 */
void hmi_tft_bars(void);                     /* 简单测试图样：8 条彩条 */
void hmi_tft_test(void);                     /* 简单测试：红绿蓝白黑循环 */
uint8_t hmi_tft_row(uint16_t x, uint16_t y, const uint8_t *pixels, uint16_t width);

/* ---------------------------------------------------------------- WS2812B（LED1，PB2）
 * 🔴 LED1 是 **5V 供电**（网表 `LED1.1 = VCC_+5V`），灯珠手册 **VIH = 0.7×VDD = 3.5 V**，
 *    而 MCU 推挽只能给 3.3 V → 超规格。解决：PB2 开漏 + 外部上拉到 5V。*/
void hmi_led_init(void);
void hmi_led_set(uint8_t r, uint8_t g, uint8_t b);
void hmi_led_dbg(int level);                 /* 诊断：1 = 释放数据线（开漏，电平由外部上拉决定）0 = 拉低 */

#endif /* __HMI_H */
