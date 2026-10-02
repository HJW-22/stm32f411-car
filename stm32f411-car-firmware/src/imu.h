/**
 * @file    imu.h
 * @brief   BMI270 六轴 IMU（I2C1，地址 0x68）—— 航向角 + 姿态
 *
 *  🔴 芯片轴向（用户实测确认，**与车体不一致，必须换轴**）：
 *      传感器 X → 车尾方向   ⇒ 车头 = −X
 *      传感器 Y → 车右侧     ⇒ 车右 = +Y
 *      传感器 Z → 车底（向下）⇒ 车顶 = −Z   （右手系：X×Y = Z）
 *    ⇒ 绕"车顶轴"的角速度 = **−gz**，即**左转为正**的航向角 = −∫gz dt
 *    ⚠️ 这个符号是推出来的，**必须实测校正**：上电后原地左转 90°，
 *       若航向角变成负值，把 IMU_YAW_SIGN 改成 -1。
 */
#ifndef __IMU_H
#define __IMU_H

#include "board.h"
#include <stdint.h>

#define IMU_YAW_SIGN    (-1.0f)     /* 见文件头：实测校正用 */

void    imu_init(void);             /* I2C + 软复位 + 上传配置 + 使能；失败不阻塞启动 */
uint8_t imu_online(void);
int8_t  imu_last_error(void);       /* 最近一次失败的错误码（诊断用；0 = 没出错）*/

void    imu_read(void);             /* 读一次（主循环里按需调用，内部自限速 100 Hz）*/
float   imu_yaw_rate(void);         /* 偏航角速度 (度/秒)，**左转为正** */
float   imu_heading(void);          /* 航向角 (度)，累加值，左转为正 */
void    imu_reset_heading(void);

void    imu_calibrate(void);        /* 静止零偏标定（约 0.5 s，期间车必须静止）*/
uint8_t imu_calibrated(void);

void    imu_accel(float *x, float *y, float *z);   /* m/s²，车体坐标（x=前 y=右 z=上）*/
void    imu_gyro(float *x, float *y, float *z);    /* 度/秒，车体坐标 */

#endif /* __IMU_H */
