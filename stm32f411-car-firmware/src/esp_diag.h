/**
 * @file    esp_diag.h
 * @brief   ESP8266 诊断辅助接口（与驱动主体 esp8266.c 分开，见 .c 的说明）
 */
#ifndef __ESP_DIAG_H
#define __ESP_DIAG_H

#include <stdint.h>

/* 把 ESP 复位脚（PA15）钉在固定电平，方便用万用表确认"复位线通不通"。
 * level: 0 = 拉低, 1 = 拉高。量完必须调 release() 交回驱动。*/
void    esp_rst_pin_force(int level);
void    esp_rst_pin_release(void);
uint8_t esp_rst_pin_pinned(void);

#endif /* __ESP_DIAG_H */
