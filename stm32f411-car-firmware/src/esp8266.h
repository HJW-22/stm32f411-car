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
uint8_t     esp_take_link_lost(void);       /* 取走"TCP 刚断"事件（取走即清零）
                                             * 用途：链路一断必须把电机停掉 —— 否则最后那条
                                             * 开环 L/R 会一直生效，车自己跑（见 esp8266.c）。*/
void        esp_uart_write(const uint8_t *buf, uint16_t len);   /* 透传发送 */
int         esp_get_line(char *out, int maxlen);   /* 取一行命令（成功返回 1）*/
void        esp_exit_passthrough(void);     /* 发 +++ 退出透传 */
const char *esp_last_error(void);
const char *esp_err_text(void);             /* 错误码对应的中文说明 */
const char *esp_step_name(uint8_t i);       /* 连接流程第 i 步是哪条 AT 指令 */
uint8_t     esp_step_index(void);           /* 当前卡在第几步 */
uint8_t     esp_connecting(void);           /* 1 = 正在连接（非阻塞状态机在跑）*/
/* 🔴 2026-10-04 补：`esp_last_rsp()` 在 esp8266.c 的"诊断"段**一直就有定义**，
 *    但头文件从来没声明它 —— 原版就漏了。
 *    用途：`E` 诊断打"MCU 从 ESP 收到的最后一段原始字节"。
 *    模块不应答时它是唯一能定性的证据（空=真没回 / 乱码=波特率错 / ERROR=指令错）。*/
const char *esp_last_rsp(void);
const char *esp_local_ip(void);
uint32_t    esp_stat_rx_ovf(void);
/* 🔴 2026-10-04 加：把"收不到"和"收到了但丢了"分开 —— 见 esp8266.c 的 ISR 注释。
 *   err_cnt  > 0 ⇒ 字节到了但被硬件丢了（ORE）⇒ 查波特率/中断优先级
 *   rx_total = 0 ⇒ RX 线上真没数据 ⇒ 查线/模块 */
uint32_t    esp_stat_err(void);
uint32_t    esp_stat_rx_total(void);
/* 🔴 2026-10-04 加：把接收缓冲的原始字节 dump 成 hex（`E R` 用）。
 *   `收到字节>0` 只说明"线上有数据"，**不知道是什么** —— 启动噪声 / OK / 别的
 *   波特率的垃圾，只有看一眼原始字节才能定性。 */
void        esp_dump_rx(char *out, int maxlen);
void        esp_reset_diag(void);          /* 清零所有诊断计数 + 接收缓冲 */
/* ⚠️ 下面两个在 esp8266.c 里**本来就有定义**，只是原版头文件漏了声明。
 *    2026-10-02 补上，供 `E` 命令显示；没有改动 .c 的任何逻辑。*/
uint32_t    esp_stat_busy(void);            /* 模块回 busy 的次数 */
uint32_t    esp_stat_cmds(void);            /* 累计发出的 AT 指令条数 */

#endif /* __ESP8266_H */
