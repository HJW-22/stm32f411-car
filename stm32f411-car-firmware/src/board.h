/**
 * @file    board.h
 * @brief   扩展板引脚映射 —— 唯一真相源
 *
 * ⚠️ 本文件的值必须与 `硬件/硬件手册.md` §2.5 / §13.6 和
 *    `信号流图.md` 的 76 网络寄存器一致。改板后先改这里，再改代码。
 *
 * 主控：WeAct MiniSTM32F4x1 (STM32F411CEU6)  25 MHz HSE -> 100 MHz
 */
#ifndef __BOARD_H
#define __BOARD_H

#include "stm32f4xx_hal.h"

/* ---------------------------------------------------------------- 时钟 */
#define BOARD_HSE_HZ        25000000U   /* ⚠ 板上晶振是 25 MHz，不是 8 MHz */
#define BOARD_SYSCLK_HZ    100000000U
#define BOARD_APB1_HZ       50000000U   /* TIM2/3/4 计数时钟 = 100 MHz (x2) */
#define BOARD_APB2_HZ      100000000U   /* TIM1/9/10/11 = 200 MHz (x2) */

/* ---------------------------------------------------------------- 电机 (U6 左 / U7 右, A4950)
 * PA0/PA1 -> U7 右轮；PA2/PA3 -> U6 左轮   四路同属 TIM2
 * 🔴 PA0 = 右电机 IN2（WeAct 板载 KEY 已被物理拆除，key_check.c 已移除，见 记录/2026-10-01-装配.md）
 */
#define MOT_R_IN2_PIN       GPIO_PIN_0    /* PA0  TIM2_CH1  ⚠ 与 KEY 共用 */
#define MOT_R_IN1_PIN       GPIO_PIN_1    /* PA1  TIM2_CH2 */
#define MOT_L_IN2_PIN       GPIO_PIN_2    /* PA2  TIM2_CH3 */
#define MOT_L_IN1_PIN       GPIO_PIN_3    /* PA3  TIM2_CH4 */
#define MOT_GPIO_PORT       GPIOA
#define MOT_PWM_TIM         TIM2
#define MOT_PWM_ARR         4999U         /* 100 MHz / 5000 = 20 kHz */
#define MOT_L_FWD_CH        TIM_CHANNEL_3  /* PA2 = 左 IN2 */
#define MOT_L_REV_CH        TIM_CHANNEL_4  /* PA3 = 左 IN1 */
#define MOT_R_FWD_CH        TIM_CHANNEL_1  /* PA0 = 右 IN2 */
#define MOT_R_REV_CH        TIM_CHANNEL_2  /* PA1 = 右 IN1 */

/* ---------------------------------------------------------------- 编码器 */
#define ENC_L_TIM           TIM3          /* PB4=A TIM3_CH1 / PB5=B TIM3_CH2 */
#define ENC_R_TIM           TIM4          /* PB6=A TIM4_CH1 / PB7=B TIM4_CH2 */
#define ENC_PPR             13U           /* 霍尔 13 线 */
#define ENC_GEAR            28U           /* 减速比 1:28 */
#define ENC_CPR             (ENC_PPR * ENC_GEAR * 4U)   /* 1456 counts/转 */

/* ---------------------------------------------------------------- 循迹 CN1 */
#define TRK_OUT_PIN         GPIO_PIN_4    /* PA4  输入 ADC1_IN4 */
#define TRK_AD0_PIN         GPIO_PIN_5    /* PA5  输出 */
#define TRK_AD1_PIN         GPIO_PIN_6    /* PA6  输出 */
#define TRK_AD2_PIN         GPIO_PIN_7    /* PA7  输出 */
#define TRK_GPIO_PORT       GPIOA

/* ---------------------------------------------------------------- 蓝牙 U8 (JDY-31) USART1 */
#define BT_UART             USART1
#define BT_TX_PIN           GPIO_PIN_9    /* PA9  AF7 */
#define BT_RX_PIN           GPIO_PIN_10   /* PA10 AF7 */
#define BT_GPIO_PORT        GPIOA
/* 🔴 2026-10-04 调试中：115200 → 9600
 *
 *  为什么临时改成 9600：
 *    蓝牙链路已确认双向通（发 20 字节收回 10 字节），但**内容是固定映射的错位**
 *    （`A`→0x10、`T`→0x98、`S`→0x94 …）⇒ 两个 UART 波特率不一致。
 *    模块侧用户确认"改过 115200"，固件侧也一直是 115200，两边都说是 115200
 *    却对不上 ⇒ **只能改一边去试**，而改固件最快（模块那边要接线）。
 *
 *  ⚠️ JDY-31 **出厂默认就是 9600**（手册第 7 页）—— 9600 是"未改过"的值，
 *     所以如果两个模块都还是出厂值，这一改就通了。
 *
 *  ⚠️ 通了之后**要改回 115200**（用 `Q B 1` 运行时切，或把这里改回来）：
 *     9600 下走蓝牙的调试日志慢 12 倍。
 *  💡 运行时可切：`Q B 0` = 9600 / `Q B 1` = 115200（不用重烧）。*/
#define BT_BAUD             115200U   /* 2026-10-05：按 硬件手册 §5.7 —— 模块已改成 115200，两边必须一致 */

/* ---------------------------------------------------------------- WiFi U9 (ESP8266) USART6 */
#define ESP_UART            USART6
#define ESP_TX_PIN          GPIO_PIN_11   /* PA11 AF8 */
#define ESP_RX_PIN          GPIO_PIN_12   /* PA12 AF8 */
#define ESP_RST_PIN         GPIO_PIN_15   /* PA15 低有效 */
#define ESP_GPIO_PORT       GPIOA
#define ESP_BAUD            115200U

/* ---------------------------------------------------------------- TFT LCD1 (SPI2) */
#define LCD_SPI             SPI2
#define LCD_SCK_PIN         GPIO_PIN_13   /* PB13 AF5 */
#define LCD_MOSI_PIN        GPIO_PIN_15   /* PB15 AF5 */
#define LCD_CS_PIN          GPIO_PIN_12   /* PB12 */
#define LCD_DC_PIN          GPIO_PIN_14   /* PB14 */
#define LCD_RES_PIN         GPIO_PIN_8    /* PA8  */
#define LCD_GPIO_PORT       GPIOB
#define LCD_RES_PORT        GPIOA
#define LCD_BLK_PIN         GPIO_PIN_6    /* H1: 3V3 <-> TFT_BLK 跳线 */

/* ---------------------------------------------------------------- I2C1 : BMI270(U10) + VL53L1X(CN2) + H2 */
#define I2C_PORT            I2C1          /* PB8=SCL PB9=SDA  400 kHz */
#define BMI270_ADDR         (0x68 << 1)
#define VL53L1X_ADDR        (0x29 << 1)
#define VL53_XSHUT_PIN      GPIO_PIN_3    /* PB3 */

/* ---------------------------------------------------------------- 其它 */
#define WS2812_PIN          GPIO_PIN_2    /* PB2  单总线 RGB */
#define WS2812_PORT         GPIOB
#define BUZZER_PIN          GPIO_PIN_10   /* PB10 -> R15 220R -> Q2 栅极 */
#define BUZZER_PORT         GPIOB
#define KEY_ADC_PIN         GPIO_PIN_0    /* PB0  ADC1_IN8  四键梯田 */
#define BAT_ADC_PIN         GPIO_PIN_1    /* PB1  ADC1_IN9  12V÷5.5455 分压（实物 R8=22K）*/
#define ADC_GPIO_PORT       GPIOB

#define LED_PIN             GPIO_PIN_13   /* PC13 WeAct 板载 LED，低电平点亮 */
#define LED_PORT            GPIOC
#define LED_ON()            HAL_GPIO_WritePin(LED_PORT, LED_PIN, GPIO_PIN_RESET)
#define LED_OFF()           HAL_GPIO_WritePin(LED_PORT, LED_PIN, GPIO_PIN_SET)
#define LED_TOGGLE()        HAL_GPIO_TogglePin(LED_PORT, LED_PIN)

/* WeAct 板载按键 = PA0（与右电机 IN2 共用）*/
#define WEAK_KEY_PORT       GPIOA
#define WEAK_KEY_PIN        GPIO_PIN_0

/* ---------------------------------------------------------------- 电池
 * 🔴 2026-10-05：**实物是 22K，不是 20K**（用户焊备板时发现电阻包里"20K"那格
 *    装的其实是丝印 223 = 22K 的电阻）。
 *    设计值：VIN_12V — R7 100K — BAT_ADC(PB1) — R8 20K — GND ⇒ 分压比 1/6 ⇒ ×6
 *    实际值：R8 = **22K** ⇒ (100+22)/22 = **5.5455** ⇒ ×5.5455
 *    ⇒ 改之前读数**偏高 8.2%**（6 / 5.5455 = 1.082）。
 *    > 若哪天换了真正的 20K，把这里改回 6.0f 即可（一行）。*/
#define BAT_DIV_NUM         5.5455f       /* (100K+22K)/22K = 5.5455（实物 22K，见上）*/
#define VREF_V              3.3f
#define ADC_FULL            4095.0f
#define BAT_MV_PER_COUNT    (VREF_V * BAT_DIV_NUM * 1000.0f / (ADC_FULL + 1.0f))  /* ≈4.469 mV */

/* ---------------------------------------------------------------- 全局外设句柄
 * 定义在各自的 .c 里；这里统一 extern，避免每个文件重复声明。
 * （CubeMX 一般放在 main.h，这里放 board.h 更集中）
 */
extern TIM_HandleTypeDef  htim2;    /* TIM2 四路电机 PWM  */
extern ADC_HandleTypeDef  hadc1;    /* ADC1 按键梯田 + 电池 */
extern UART_HandleTypeDef huart1;   /* USART1 调试/蓝牙    */

void Error_Handler(void);

#endif /* __BOARD_H */
