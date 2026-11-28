/**
 * @file    tof.h
 * @brief   VL53L1X 激光测距（ToF）—— I2C1: PB8=SCL / PB9=SDA，XSHUT = PB3
 *
 *  硬件（硬件手册 §4.3 / §5.4）：
 *    CN2  XH2.54-6P：1=3.3V 2=GND 3=SCL 4=SDA 5=GPIO1(未接) 6=XSHUT
 *    ⚠️ GY-530 模块侧的丝印顺序与 CN2 **不同**（模块是 VIN/SDA/SCL/GND + XSHUT/GPIO1），
 *       必须按**信号名**一根根接，不能照排线顺序插！
 *    ⚠️ 中断脚没接 → 只能**轮询**（本驱动用非阻塞的 GetMeasurementDataReady）
 *
 *  驱动：ST 官方 ULD（drivers/BSP/vl53l1x/），不是自己写的
 */
#ifndef __TOF_H
#define __TOF_H

#include "board.h"
#include <stdint.h>

#define TOF_MM_INVALID   0xFFFFU     /* 测距无效（RangeStatus != 0）*/

void     tof_init(void);             /* I2C1 + XSHUT 复位 + ULD 初始化；失败不影响启动 */
uint8_t  tof_online(void);           /* 1 = 初始化成功 */
/* poll 由独立 ToF 任务执行，控制环只读缓存。 */
void     tof_poll(void);
uint16_t tof_read_mm(void);          /* 取最近一次有效距离（mm）；无效返回 TOF_MM_INVALID */
uint32_t tof_frame_seq(void);       /* 全视野帧序号，包括无效帧 */
uint8_t  tof_short_mode(void);
uint8_t  tof_set_short_mode(uint8_t enabled);  /* 车静止时切换；失败返回 0 */
uint16_t tof_read_mm_force(void);    /* 立刻 poll 一次再取。⚠️ 2026-10-10：**本项目里没有调用点**
                                      *    —— `D` 命令读的是 tof_read_mm() 的缓存，不是这个。留着备用。*/
uint8_t  tof_range_status(void);     /* 最近一次的 RangeStatus（0 = 有效）*/
void     tof_dump_bus(void);         /* 扫 I2C1 总线并打印发现的地址（排查接线用）*/
uint8_t  tof_read_model_id(uint16_t *id); /* 🔴 `D T`：读模块 ID（正常 0xEACC）*/
void     tof_set_roi_scan_enabled(uint8_t enabled);
uint8_t  tof_roi_scan_enabled(void);
void     tof_start_roi_scan(void);   /* 单次左、中、右采样，由 tof_poll 推进 */
void     tof_cancel_roi_scan(void);  /* 当前帧结束后恢复全视野 */

/* I2C1 句柄对外暴露：BMI270（imu.c）和 VL53L1X 共用同一条总线，
 * I2C 外设是在 tof_init() 里配好的，所以 imu_init() 必须在 tof_init() 之后调用 */
I2C_HandleTypeDef *board_i2c1(void);

#endif /* __TOF_H */
