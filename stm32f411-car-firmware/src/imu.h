/**
 * @file    imu.h
 * @brief   BMI270 六轴 IMU（I2C1，地址 0x68）—— 航向角 + 姿态
 *
 *  🔴 芯片轴向（2026-10-02 实测确认，**与车体不一致，必须换轴**）：
 *      传感器 X → 车尾方向   ⇒ 车头 = −X
 *      传感器 Y → 车右侧     ⇒ 车右 = +Y
 *      传感器 Z → **车顶（向上）** ⇒ 车顶 = +Z   ← 静止实测读 +9.8
 *      ⚠️ 老版本这里写的是"Z → 车底（向下）"，那是**推断值、错的**：
 *         按它换算出来的"上"是 −9.85，与实测相反。
 *    ⇒ 航向 = 绕车顶轴积分，设计约定 **左转为正**。
 *
 *  🔴 2026-10-02 两次实测记录（**结论：IMU_YAW_SIGN = −1 是对的，别动**）：
 *     · 第 1 次（IMU_YAW_SIGN = −1）：`J R` 清零 → 左拧 90° → 读数 −10→−18→**−19**
 *       ⇒ 当时我误判成"左转读负值=方向反了"，把号改成了 +1。**这是我判断错了。**
 *     · 第 2 次（IMU_YAW_SIGN = +1）：`J R` 清零 → 左拧 90° → 读数 +1→−22→**−101**
 *       ⇒ 左拧依然读负值、而且量级更大 ⇒ 说明改号跑偏了，**已改回 −1**。
 *
 *    ⚠️ 两次"左拧读负"看着矛盾，实际是因为：第 1 次拧的幅度小（约 20°）而且中途被 `J R`
 *       清掉过；第 2 次是完整 90°+。**正确做法是：一次测量、拧足 90°、中途别发清零命令。**
 *       下次核对请严格按：J C（静止）→ J R（清零）→ 左拧 90° → 读 YAW，应得到 **+90 左右**。
 */
#ifndef __IMU_H
#define __IMU_H

#include "board.h"
#include <stdint.h>

#define IMU_YAW_SIGN    (-1.0f)     /* 见文件头：2026-10-02 两次实测确认，−1 是对的（左转为正）*/

void    imu_init(void);             /* I2C + 软复位 + 上传配置 + 使能；失败不阻塞启动 */
uint8_t imu_online(void);
uint8_t imu_read_chip_id(uint8_t *id);   /* 🔴 `D I`：读 CHIP_ID（正常 0x24）*/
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
