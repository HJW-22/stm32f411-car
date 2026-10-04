/**
 * board.h —— 🔴 主机测试桩（tools/hosttest/include/board.h）
 *
 * 为什么有这个文件：我们要在 PC 上把 `src/cmd.c` **原封不动**编进来，
 * 验证"neutral-first 上锁 / 原子 D 命令 / 看门狗喂狗规则 / 斜坡停车"这套状态机 ——
 * 这些是纯逻辑，不该等到烧录上车才发现漏了一条分支。
 *
 * 做法：把 src/ 镜像一份，用本文件**覆盖**镜像里的 board.h（见 run.py）。
 *   ⚠️ 为什么不能只靠 `-I` 顺序：C 的 `#include "xxx.h"` 会**先找包含者所在目录**，
 *      所以只要 cmd.c 在 src/ 里，任何 -I 桩都盖不住 src/board.h。
 *
 * ⚠️ 这里**只放 HAL 的最小替身**，不重复声明各模块自己的函数 ——
 *    那些由真的 `auto.h` / `track.h` / `esp8266.h` … 声明（返回类型以它们为准，
 *    重复声明会因类型不一致而编译失败，这个坑已经踩过一次）。
 *    ⇒ 本文件是"最小集"，缺什么再加什么。
 */
#ifndef __HOSTTEST_BOARD_H
#define __HOSTTEST_BOARD_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

/* ---- HAL 的最小替身 ---- */
typedef struct { int dummy; } GPIO_TypeDef;
typedef struct { int dummy; } TIM_HandleTypeDef;
typedef struct { int dummy; } UART_HandleTypeDef;
typedef struct { int dummy; } I2C_HandleTypeDef;
typedef struct { int dummy; } SPI_HandleTypeDef;
typedef struct { int dummy; } ADC_HandleTypeDef;

#define GPIO_PIN_SET   1
#define GPIO_PIN_RESET 0

uint32_t HAL_GetTick(void);
void     HAL_GPIO_WritePin(GPIO_TypeDef *port, uint16_t pin, int state);

/* ---- 板级时基 / 打印（cmd.c 直接用到的就这几个）---- */
void     bsp_delay_ms(uint32_t ms);

/* ---- cmd.c 直接引用的板级宏（固件那份在 src/board.h）---- */
extern GPIO_TypeDef *const BUZZER_PORT;
extern const uint16_t      BUZZER_PIN;

#endif /* __HOSTTEST_BOARD_H */
