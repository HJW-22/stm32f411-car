#ifndef __BSP_H
#define __BSP_H
#include "board.h"

/* Error_Handler / htim2 / hadc1 / huart1 的声明已统一放在 board.h */

void bsp_init(void);                       /* 时钟 + GPIO + USART1(调试/蓝牙) + SysTick */
void bsp_uart_init(uint32_t baud);
int  bsp_putchar(int c);                   /* 供 printf 重定向 */
void bsp_delay_ms(uint32_t ms);

/* 心跳：主循环里周期性调用，非阻塞 */
void bsp_heartbeat(void);
uint32_t bsp_millis(void);

#endif
