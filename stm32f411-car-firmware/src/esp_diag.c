/**
 * @file    esp_diag.c
 * @brief   ESP8266 的诊断辅助 —— 单独放这里，**不碰驱动主体 esp8266.c**
 *
 *  为什么单独一个文件：
 *    esp8266.c 已经整体还原成**正点原子原版**（用于排除"是不是我改坏了"）。
 *    但 main.c 的 `W 3/4/5`（复位脚电平诊断）和 `E`（WiFi 诊断）需要几个小接口，
 *    所以把它们放在这个独立文件里，驱动主体保持原版不动。
 *
 *  ⚠️ 复位脚钉电平的用途：确认 `PA15 → 模块 RST` 这根线到底通不通。
 *     实测（2026-10-02）：本板 PA15 输出高、模块 RST 脚也量到 3.3 V
 *     ⇒ 复位线是通的，模块不理 `AT` 是**模块侧**的问题（固件/本体）。
 */
#include "esp_diag.h"
#include "board.h"
#include <stdio.h>      /* printf */

/* 被钉住时置 1（本文件只做记录，真正的复位由原版驱动做）*/
static uint8_t s_pinned;

void esp_rst_pin_force(int level)
{
  s_pinned = 1U;
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN,
                    (level == 0) ? GPIO_PIN_RESET : GPIO_PIN_SET);
  printf("OK  ESP 复位脚 PA15 已钉在 %s（约 %s）—— 用万用表量模块的 RST 脚\r\n",
         (level == 0) ? "低" : "高", (level == 0) ? "0 V" : "3.3 V");
}

void esp_rst_pin_release(void)
{
  s_pinned = 0U;
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);   /* 高 = 不复位 */
  printf("OK  ESP 复位脚交回驱动控制（高 = 不复位）\r\n");
}

uint8_t esp_rst_pin_pinned(void) { return s_pinned; }
