/**
 * @file    imu.c
 * @brief   BMI270 驱动封装（Bosch 官方 SensorAPI + 本板 I2C1）
 *
 *  初始化链（照官方 bmi270_examples/accel_gyro）：
 *    bmi270_init()            ← 内部：软复位 → **上传 8KB 配置** → 校验（没有它传感器不出数据）
 *    bmi2_get_sensor_config() ← 取默认配置
 *    bmi2_set_sensor_config() ← 设量程/ODR
 *    bmi2_sensor_enable()     ← 使能 accel + gyro
 *    bmi2_get_sensor_data()   ← 读一次
 *
 *  ⚠️ I2C1 与 VL53L1X 共用（0x68 vs 0x29，不冲突），所以本模块**必须**在 tof_init() 之后初始化
 *     —— I2C 外设是 tof_init() 里配好的。
 */
#include "imu.h"
#include "bsp.h"
#include "tof.h"            /* board_i2c1()：共用的 I2C1 句柄 */
#include "bmi270.h"
#include "bmi2.h"
#include <math.h>

#define IMU_ADDR        0x68U       /* SDO 拉低 = 0x68；拉高 = 0x69 */
/* 读取周期。🔴 2026-10-02 从 20 Hz 提到 **100 Hz**：
 *    原来写"20 Hz 对航向角足够"，那是对**巡线**说的。对**原地定角度转弯**完全不够 ——
 *    原地转速约 200 °/s，50 ms 才更新一次航向 = **每次跳 10°**，
 *    转弯控制器大部分时间在看旧数据，抖动/超调的下限被这个采样率卡死。
 *    提到 10 ms 后每次只跳 2°，预测项（pred = err − 偏航率×0.15）才真正有意义。
 * 代价：每 10 ms 一次 bmi2_get_sensor_data()（十几笔 400 kHz 阻塞 I2C），
 *      实测单次 < 400 µs，占 10 ms 周期的 4%，可以接受。*/
#define IMU_PERIOD_MS   10U         /* 100 Hz */

static struct bmi2_dev s_bmi;
static uint8_t  s_addr     = IMU_ADDR;
static uint8_t  s_online   = 0;
static int8_t   s_lasterr  = 0;
static uint8_t  s_cal      = 0;
static float    s_gz_bias  = 0.0f;         /* dps */
static float    s_yaw_rate = 0.0f;
static float    s_heading  = 0.0f;
static float    s_acc[3]   = {0};          /* 车体坐标：前/右/上 */
static float    s_gyr[3]   = {0};
static uint32_t s_t_last   = 0;

/* 量程换算（下面 set_config 里设的就是这两个量程）*/
#define IMU_GYRO_RANGE  2000.0f            /* ±2000 dps */
#define IMU_ACC_RANGE   4.0f               /* ±4 g */
#define IMU_LSB_PER_DPS (32768.0f / IMU_GYRO_RANGE)   /* 16.384 */
#define IMU_LSB_PER_G   (32768.0f / IMU_ACC_RANGE)    /* 8192 */

/* ---------------------------------------------------------------- 平台层回调 */
static int8_t imu_i2c_read(uint8_t reg, uint8_t *data, uint32_t len, void *intf_ptr)
{
  uint8_t addr = *(uint8_t *)intf_ptr;

  if (HAL_I2C_Mem_Read(board_i2c1(), (uint16_t)(addr << 1), reg, I2C_MEMADD_SIZE_8BIT,
                       data, (uint16_t)len, 100) != HAL_OK) {
    return BMI2_E_COM_FAIL;
  }
  return BMI2_OK;
}

static int8_t imu_i2c_write(uint8_t reg, const uint8_t *data, uint32_t len, void *intf_ptr)
{
  uint8_t addr = *(uint8_t *)intf_ptr;

  if (HAL_I2C_Mem_Write(board_i2c1(), (uint16_t)(addr << 1), reg, I2C_MEMADD_SIZE_8BIT,
                        (uint8_t *)data, (uint16_t)len, 100) != HAL_OK) {
    return BMI2_E_COM_FAIL;
  }
  return BMI2_OK;
}

static void imu_delay_us(uint32_t period, void *intf_ptr)
{
  (void)intf_ptr;
  bsp_delay_ms((period + 999U) / 1000U);   /* 我们只有 ms 级延时，向上取整 */
}

/* ---------------------------------------------------------------- 初始化 */
void imu_init(void)
{
  int8_t rslt;
  struct bmi2_sens_config cfg[2];
  uint8_t sens_list[2] = { BMI2_ACCEL, BMI2_GYRO };
  uint8_t chip_id = 0;

  /* 先读 CHIP_ID（BMI270 = 0x24），不通就别往下走了 */
  if (HAL_I2C_Mem_Read(board_i2c1(), (uint16_t)(s_addr << 1), 0x00, I2C_MEMADD_SIZE_8BIT,
                       &chip_id, 1, 100) != HAL_OK) {
    s_lasterr = -1;
    printf("IMU: I2C 无应答（0x%02X）—— 先发 D 扫总线看看\n", IMU_ADDR);
    return;
  }
  if (chip_id != 0x24) {
    s_lasterr = -2;
    printf("IMU: CHIP_ID = 0x%02X（应为 0x24）—— 地址可能不对\n", chip_id);
    return;
  }
  printf("IMU: BMI270 已识别 (CHIP_ID=0x24)\n");

  s_bmi.intf     = BMI2_I2C_INTF;
  s_bmi.read     = imu_i2c_read;
  s_bmi.write    = imu_i2c_write;
  s_bmi.delay_us = imu_delay_us;
  s_bmi.intf_ptr = &s_addr;
  s_bmi.read_write_len = 32;               /* I2C 一次最多读 32 字节（Bosch 建议）*/
  s_bmi.config_file_ptr = NULL;

  rslt = bmi270_init(&s_bmi);              /* ← 内部会上传 8KB 配置 */
  if (rslt != BMI2_OK) {
    s_lasterr = rslt;
    printf("IMU: bmi270_init 失败 (rslt=%d)\n", (int)rslt);
    return;
  }

  cfg[0].type = BMI2_ACCEL;
  cfg[1].type = BMI2_GYRO;
  if (bmi2_get_sensor_config(cfg, 2, &s_bmi) != BMI2_OK) {
    printf("IMU: 取默认配置失败\n");
    return;
  }
  cfg[0].cfg.acc.odr   = BMI2_ACC_ODR_100HZ;
  cfg[0].cfg.acc.range = BMI2_ACC_RANGE_4G;
  cfg[1].cfg.gyr.odr   = BMI2_GYR_ODR_100HZ;
  cfg[1].cfg.gyr.range = BMI2_GYR_RANGE_2000;
  if (bmi2_set_sensor_config(cfg, 2, &s_bmi) != BMI2_OK) {
    printf("IMU: 设置量程/ODR 失败\n");
    return;
  }
  if (bmi2_sensor_enable(sens_list, 2, &s_bmi) != BMI2_OK) {
    printf("IMU: 使能传感器失败\n");
    return;
  }

  s_online = 1;
  s_t_last = bsp_millis();
  printf("IMU: 就绪（accel ±4g / gyro ±2000dps / 100Hz）\n");
}

uint8_t imu_online(void) { return s_online; }

/* 🔴 2026-10-07（用户："加入读取俩个 I2C 模块的 ID"）：读 BMI270 的 CHIP_ID（寄存器 0x00）。
 *   正常值 0x24。返回 1 = 读到了，0 = I2C 无应答。*/
uint8_t imu_read_chip_id(uint8_t *id)
{
  uint8_t c = 0;
  if (HAL_I2C_Mem_Read(board_i2c1(), (uint16_t)(s_addr << 1), 0x00, I2C_MEMADD_SIZE_8BIT,
                       &c, 1, 100) != HAL_OK) {
    return 0;
  }
  if (id) *id = c;
  return 1;
}
int8_t  imu_last_error(void) { return s_lasterr; }

/* ---------------------------------------------------------------- 读数 */
void imu_read(void)
{
  /* ⚠️ 用 `= {0}` 而不是逐字段写：bmi2_sens_data 有 5 个成员
   *    （acc / gyr / aux_data[9] / sens_time / status），
   *    逐字段写会随 Bosch 驱动版本变化而漏字段、触发 "missing initializer" 告警。*/
  struct bmi2_sens_data d = {0};
  uint32_t now;
  float dt;

  if (!s_online) return;
  now = bsp_millis();
  if ((uint32_t)(now - s_t_last) < IMU_PERIOD_MS) return;

  dt = (float)(now - s_t_last) * 0.001f;
  s_t_last = now;

  if (bmi2_get_sensor_data(&d, &s_bmi) != BMI2_OK) return;

  /* 原始值 → 物理量（传感器坐标）*/
  float ax = (float)d.acc.x / IMU_LSB_PER_G * 9.80665f;
  float ay = (float)d.acc.y / IMU_LSB_PER_G * 9.80665f;
  float az = (float)d.acc.z / IMU_LSB_PER_G * 9.80665f;
  float gx = (float)d.gyr.x / IMU_LSB_PER_DPS;
  float gy = (float)d.gyr.y / IMU_LSB_PER_DPS;
  float gz = (float)d.gyr.z / IMU_LSB_PER_DPS;

  /* 🔴 换轴到车体坐标（2026-10-02 实测修正）
   *    实测：传感器 **X=车尾、Y=车右、Z=车顶**（静止读 Z = +9.8，即"上=+9.8"）
   *    注意：老注释写的是"Z=车底"，那是推断值、**错的**；按它算出来的"上"是 −9.85。
   *    车体 (前, 右, 上) = (−ax, +ay, +az)、(−gx, +gy, −gz)
   *
   *    ⚠️ 这个修正**只影响姿态显示**（I 命令打印的"上"、以后的倾斜显示），
   *       **不影响航向**：航向走的是 s_yaw_rate = IMU_YAW_SIGN * (−gz)，
   *       而 IMU_YAW_SIGN 是**另一个**实测校出来的符号（= **−1**，
   *       2026-10-02 两次实测确认，见 imu.h 文件头 —— **别改成 +1**）。*/
  s_acc[0] = -ax;  s_acc[1] =  ay;  s_acc[2] =  az;
  s_gyr[0] = -gx;  s_gyr[1] =  gy;  s_gyr[2] = -gz;

  /* 航向：绕车顶轴（−Z_s）的角速度，左转为正 */
  s_yaw_rate = IMU_YAW_SIGN * (-gz);
  if (s_cal) {
    s_heading += s_yaw_rate * dt;
  } else {
    s_gz_bias = gz;                     /* 未标定时先跟着走，避免积分爆掉 */
  }
}

float imu_yaw_rate(void) { return s_yaw_rate; }
float imu_heading(void)  { return s_heading; }
void  imu_reset_heading(void) { s_heading = 0.0f; }
uint8_t imu_calibrated(void) { return s_cal; }

void imu_accel(float *x, float *y, float *z)
{
  if (x) *x = s_acc[0];
  if (y) *y = s_acc[1];
  if (z) *z = s_acc[2];
}

void imu_gyro(float *x, float *y, float *z)
{
  if (x) *x = s_gyr[0];
  if (y) *y = s_gyr[1];
  if (z) *z = s_gyr[2];
}

/* ---------------------------------------------------------------- 零偏标定
 * ⚠️ 期间车必须**完全静止**（人别碰、电机别转）。取 100 次平均。*/
void imu_calibrate(void)
{
  float sum = 0.0f;
  int   n   = 0;
  struct bmi2_sens_data d = {0};

  s_cal = 0U;
  if (!s_online) return;

  for (int i = 0; i < 100; i++) {
    if (bmi2_get_sensor_data(&d, &s_bmi) == BMI2_OK) {
      sum += (float)d.gyr.z / IMU_LSB_PER_DPS;
      n++;
    }
    bsp_delay_ms(5);
  }
  if (n == 0) return;

  s_gz_bias = sum / (float)n;
  s_heading = 0.0f;
  s_yaw_rate = 0.0f;
  s_t_last = bsp_millis();
  s_cal = 1U;
  printf("IMU: 零偏标定完成 gz_bias=%.3f dps（航向已清零）\n", (double)s_gz_bias);
}
