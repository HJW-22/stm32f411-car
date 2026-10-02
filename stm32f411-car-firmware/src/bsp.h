/**
 * @file    bsp.h
 * @brief   板级支持接口（时钟/GPIO/串口/时基/printf 重定向）
 *
 *  Error_Handler / htim2 / hadc1 / huart1 的声明统一放在 board.h。
 *
 *  🔴 printf 走哪条串口是动态的（见 bsp.c 文件头）：
 *     已连 WiFi 走 TCP，没连走 USART1（蓝牙座）。
 */
#ifndef __BSP_H
#define __BSP_H

#include "board.h"

void     bsp_init(void);            /* 时钟 + GPIO + USART1(调试/蓝牙) + DWT 计时 */
void     bsp_uart_init(uint32_t baud);
int      bsp_putchar(int c);        /* 供 printf 重定向（不直接调用）*/
void     bsp_delay_ms(uint32_t ms); /* ⚠️ 阻塞！只在初始化/非控制路径用 */
void     bsp_delay_us(uint32_t us); /* ⚠️ 阻塞（忙等）！只给 I2C 总线恢复这类位级时序用 */
uint32_t bsp_millis(void);          /* 1 ms 时基（HAL_GetTick）*/

/* ---------------------------------------------------------------- 串口发送（非阻塞）
 * 🔴 printf 走**环形缓冲 + TXE 中断**，主循环只负责塞缓冲，绝不阻塞。
 *    原因：原来 HAL_UART_Transmit 阻塞发送，一行 60 字节日志卡 5.2 ms，
 *    而控制周期只有 10 ms —— 日志把控制环堵死，表现为转弯超调/抖动。
 *    缓冲满时**丢字符**（绝不阻塞），丢弃数可用 `E` 命令看。*/
void     bsp_tx1_write(const uint8_t *p, uint16_t len);   /* 塞进 USART1 发送缓冲 */
void     bsp_tx6_write(const uint8_t *p, uint16_t len);   /* 塞进 USART6 发送缓冲 */
void     bsp_tx1_isr(void);                               /* USART1 TXE 中断里调 */
void     bsp_tx6_isr(void);                               /* USART6 TXE 中断里调（在 esp8266.c）*/
uint32_t bsp_tx_drop(void);                               /* 缓冲满丢掉的字节总数 */
uint32_t bsp_tx6_pending(void);                           /* USART6 缓冲里还没发出去的字节数 */

/* ---------------------------------------------------------------- 心跳灯
 * 🔴 已搬进 SysTick 中断（heartbeat.h），主循环版的 bsp_heartbeat() 已删除。
 *    现在：灯还在闪 = 中断活着 = MCU 没死；灯完全不闪 = 真死机。
 *    节奏由 WiFi 状态决定（heartbeat_set_mode），见 esp8266.c。*/

/* ---------------------------------------------------------------- 微秒计时
 * DWT 周期计数器，用来量"某个环跑了多少微秒"（调度器的时间预算监控）。
 * ⚠️ 返回的是"开机以来的微秒"，只在同一处做两次差才有意义。*/
void     dwt_init(void);
uint32_t dwt_us(void);

#endif /* __BSP_H */
