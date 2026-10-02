/**
 * @file    esp8266.h
 * @brief   ATK-MW8266D (ESP8266) AT 驱动接口
 *
 *  移植自正点原子官方驱动：
 *    资料\【正点原子】WIFI模块ATK-ESP8266资料（新资料）\
 *    2，程序源码\ATK-ESP8266模块TCP透传实验\MiniSTM32F103开发板\
 *    Drivers\BSP\ATK_MW8266D\atk_mw8266d.c
 *
 *  本板接线：PA11=USART6_TX / PA12=USART6_RX / PA15=模块 REST(低有效)
 */
#ifndef __ESP8266_H
#define __ESP8266_H

#include "board.h"
#include <stdint.h>

extern UART_HandleTypeDef huart6;

/* 状态 */
#define ESP_ST_OFFLINE      0   /* 未连上（会在 WIFI_RETRY_MS 后自动重试）*/
#define ESP_ST_ONLINE       1   /* 透传中：printf 会走 TCP */

uint8_t     esp_hw_init(uint32_t baud);     /* 初始化 USART6 + 中断（不连接）*/
void        esp_task(void);                 /* 主循环里调用：维护/重连 */
uint8_t     esp_online(void);               /* 1 = 透传中 */
void        esp_uart_write(const uint8_t *buf, uint16_t len);   /* 透传发送 */
int         esp_get_line(char *out, int maxlen);   /* 取一行命令（成功返回 1）*/
void        esp_exit_passthrough(void);     /* 发 +++ 退出透传（模块卡住时手动救命用）*/

/* ---------------------------------------------------------------- 诊断
 * 都接到 `E` 命令里显示（见 main.c 的 case 'E'）。*/
const char *esp_last_error(void);           /* 最近一次失败的原因标签 */
const char *esp_local_ip(void);             /* 本机 IP（没连上时是 0.0.0.0）*/
uint32_t    esp_stat_rx_ovf(void);          /* 接收缓冲溢出次数（>0 说明主循环取数据太慢）*/
uint32_t    esp_stat_busy(void);            /* 模块回 busy 的次数（指令发太快了）*/
uint32_t    esp_stat_cmds(void);            /* 累计发出的 AT 指令条数 */

#endif /* __ESP8266_H */
