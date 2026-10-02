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
uint32_t bsp_millis(void);          /* 1 ms 时基（HAL_GetTick）*/

/* ---------------------------------------------------------------- 心跳灯
 * ⚠️ 现状（2026-10-02）：**在主循环里翻转**，主循环一卡灯就冻住 ——
 *    这样"主循环死了"和"只是网不通"就分不出来（这次排查吃过亏）。
 *    交接单 §2 要求挪进 SysTick 中断，代码随一次驱动还原被撤掉了，
 *    待办见 进度看板.md（S3 顺手做）。改之前**不要**删这个函数。
 */
void     bsp_heartbeat(void);       /* ⚠️ 必须在主循环反复调用 */

/* ---------------------------------------------------------------- 微秒计时
 * DWT 周期计数器，用来量"某个环跑了多少微秒"（调度器的时间预算监控）。
 * ⚠️ 返回的是"开机以来的微秒"，只在同一处做两次差才有意义。*/
void     dwt_init(void);
uint32_t dwt_us(void);

#endif /* __BSP_H */
