/**
 * @file    heartbeat.h
 * @brief   PC13 心跳灯 —— 在 **SysTick 中断**里翻转（不是主循环！）
 *
 *  为什么要放进中断（2026-10-02 血泪教训，这条被还原冲掉过一次，别再丢）：
 *    原来 bsp_heartbeat() 在主循环里调用。ESP8266 连接重试一卡住，主循环停摆，
 *    PC13 就冻住不动 —— 于是"灯不闪"既可能是主循环死了，也可能只是网没连上，
 *    完全分不出来，白白排查了很久。放进 SysTick 之后：
 *      · 灯在闪 = 中断活着 = MCU 没死，问题只可能出在主循环/外设
 *      · 灯不闪 = 中断都进不去 = 真死机（HardFault / 中断被长时间关闭）
 *
 *  节奏（每项都是 {灭 ms, 亮 ms}）：
 *    NORMAL     500 / 500            正常运行（WiFi 在线或还没开始连）
 *    CONNECTING 100 / 100            正在连 WiFi（快闪）
 *    OFFLINE    三短一长（50/50 ×3 + 900/500）   试过一轮没连上，退避中
 *    GIVEUP     三短一长，但"长"是 1200 ms        已放弃联网，只走 USART1
 *
 *  ⚠️ 本模块只写 GPIO 寄存器（BSRR），不调用任何 HAL 函数、不用浮点：
 *     中断里跑几十个周期，不影响时基精度。
 */
#ifndef __HEARTBEAT_H
#define __HEARTBEAT_H

#include <stdint.h>

typedef enum {
  HEART_NORMAL = 0,     /* 500 ms 均匀闪烁：系统正常 */
  HEART_CONNECTING,     /* 100 ms 快闪：WiFi 正在连/重连 */
  HEART_OFFLINE,        /* 三短一长：连不上（还在退避重试）*/
  HEART_GIVEUP          /* 三短一长（长音更长）：已放弃联网 */
} heartbeat_mode_t;

/* 在 bsp_init() 里调一次（GPIO 时钟打开之后）*/
void heartbeat_init(void);

/* 在 SysTick_Handler() 里每次中断调一次（1 kHz）*/
void heartbeat_tick_isr(void);

/* 主循环里设置节奏（只写一个 volatile 变量）*/
void heartbeat_set_mode(heartbeat_mode_t mode);

/* 当前节奏（诊断用）*/
heartbeat_mode_t heartbeat_mode(void);

/* 中断里累加的毫秒 —— 即使主循环卡死它也一直走。
 * 用它跟 bsp_millis() 对比，就能看出"主循环被卡了多久"。*/
uint32_t heartbeat_ms(void);

#endif /* __HEARTBEAT_H */
