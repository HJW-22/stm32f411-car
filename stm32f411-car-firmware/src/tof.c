/**
 * @file    tof.c
 * @brief   VL53L1X 驱动封装（ST 官方 ULD + 本板 I2C1/XSHUT）
 *
 *  初始化顺序照抄 ST 官方 SimpleRanging 例程：
 *    WaitDeviceBooted → DataInit → StaticInit → SetDistanceMode(LONG)
 *    → 配置短距或长距测量周期 → StartMeasurement
 *
 *  ⚠️ 之后每次取完数据必须 ClearInterruptAndStartMeasurement()，否则不会出下一帧。
 *  ⚠️ 全部用**非阻塞**接口（GetMeasurementDataReady），测距期间不阻塞主循环。
 */
#include "tof.h"
#include "blackbox.h"
#include "bsp.h"
#include "vl53l1_api.h"
#include "vl53l1_platform.h"
#include <stdio.h>

/* board.h 里只定义了 VL53_XSHUT_PIN（PB3），端口在这里补上 */
#define TOF_XSHUT_PORT      GPIOB
#define TOF_XSHUT_L()       HAL_GPIO_WritePin(TOF_XSHUT_PORT, VL53_XSHUT_PIN, GPIO_PIN_RESET)
#define TOF_XSHUT_H()       HAL_GPIO_WritePin(TOF_XSHUT_PORT, VL53_XSHUT_PIN, GPIO_PIN_SET)

#define TOF_SHORT_BUDGET_US  20000U
#define TOF_SHORT_PERIOD_MS  30U
#define TOF_LONG_BUDGET_US   33000U
#define TOF_LONG_PERIOD_MS   40U

#define TOF_I2C_SCL_PIN     GPIO_PIN_8      /* PB8 */
#define TOF_I2C_SDA_PIN     GPIO_PIN_9      /* PB9 */

static I2C_HandleTypeDef hi2c1;
static VL53L1_Dev_t      s_dev;
static VL53L1_DEV        s_Dev = &s_dev;
static uint8_t           s_online = 0;
static uint8_t           s_status = 0xFF;
static uint16_t          s_last_mm = TOF_MM_INVALID;
static uint32_t          s_frame_seq;
static uint8_t           s_short_mode = 1U;
static uint8_t           s_roi_scan_enabled;

enum { ROI_FULL, ROI_LEFT, ROI_CENTER, ROI_RIGHT, ROI_UNKNOWN };
static uint8_t s_current_roi = ROI_FULL;
static uint8_t s_next_roi = ROI_FULL;

static VL53L1_Error set_roi(uint8_t region)
{
  /* 坐标是接收阵列列号，车体上的左右方向由安装方向决定。 */
  static const uint8_t left_column[] = {0U, 0U, 4U, 8U};
  const uint8_t x = left_column[region];
  VL53L1_UserRoi_t roi = {
    .TopLeftX = x,
    .TopLeftY = 15U,
    .BotRightX = (region == ROI_FULL) ? 15U : (uint8_t)(x + 7U),
    .BotRightY = 0U
  };
  return VL53L1_SetUserROI(s_Dev, &roi);
}

static void reset_ranging_cache(void)
{
  s_current_roi = ROI_FULL;
  s_next_roi = ROI_FULL;
  s_status = 0xFFU;
  s_last_mm = TOF_MM_INVALID;
}

static VL53L1_Error start_ranging(uint8_t short_mode)
{
  const uint32_t budget = short_mode ? TOF_SHORT_BUDGET_US : TOF_LONG_BUDGET_US;
  const uint32_t period = short_mode ? TOF_SHORT_PERIOD_MS : TOF_LONG_PERIOD_MS;
  VL53L1_Error st = VL53L1_SetDistanceMode(s_Dev, short_mode ? VL53L1_DISTANCEMODE_SHORT
                                                           : VL53L1_DISTANCEMODE_LONG);
  if (st == VL53L1_ERROR_NONE) st = VL53L1_SetMeasurementTimingBudgetMicroSeconds(s_Dev, budget);
  if (st == VL53L1_ERROR_NONE) st = VL53L1_SetInterMeasurementPeriodMilliSeconds(s_Dev, period);
  if (st == VL53L1_ERROR_NONE) st = set_roi(ROI_FULL);
  if (st == VL53L1_ERROR_NONE) st = VL53L1_StartMeasurement(s_Dev);
  if (st == VL53L1_ERROR_NONE)
    printf("TOF: VL53L1X 就绪（%s 模式 / %lu ms 预算 / %lu ms 周期）\r\n",
           short_mode ? "SHORT" : "LONG", (unsigned long)(budget / 1000U), (unsigned long)period);
  return st;
}

/* ---------------------------------------------------------------- I2C 总线恢复
 * 🔴 2026-10-02 加。解决的问题：**每次烧录固件（MCU 复位）之后传感器就掉线**，
 *    必须给整台车断电才能恢复 —— 调参期间要反复烧录，这个代价无法接受。
 *
 *  机理（I2C 规范里的经典问题，不是模块坏）：
 *    MCU 在一次 I2C 传输**进行到一半时复位**，从机（传感器）会停在
 *    "等下一个 SCL 时钟"的状态，并把 **SDA 一直拉低**不撒手。
 *    主机之后无论怎么发地址都得不到应答 ⇒ 扫总线"一个都没有"。
 *    本板 IMU 与 TOF **共用同一条总线**，所以一个拉死 = 两个一起消失
 *    （这正好解释"两个同时挂、单看却都没坏"）。
 *
 *  解法（NXP I2C 规范 / AN10216 官方推荐）：
 *    在正式配置 I2C 之前，把 SCL 当**普通开漏 GPIO** 手动发 9 个时钟脉冲，
 *    让卡住的从机把剩下的位发完、释放 SDA；再补一个 STOP 时序（SCL 高时 SDA 低→高）。
 *    然后才交给 HAL_I2C_Init()。
 *
 *  ⚠️ 只在检测到 **SDA 被拉低**时才动手（总线正常时一个脉冲都不发），
 *     对正常启动是**零影响**。
 *  ⚠️ 引脚最终会被下面的 tof_i2c_init() 覆盖成 AF4，这里只是临时借用。
 */
static void tof_i2c_bus_recover(void)
{
  GPIO_InitTypeDef g = {0};
  uint8_t i;

  /* 借用成开漏 GPIO 输出（先输出高 = 释放）*/
  g.Pin       = TOF_I2C_SCL_PIN | TOF_I2C_SDA_PIN;
  g.Mode      = GPIO_MODE_OUTPUT_OD;
  g.Pull      = GPIO_PULLUP;
  g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(GPIOB, &g);

  HAL_GPIO_WritePin(GPIOB, TOF_I2C_SCL_PIN | TOF_I2C_SDA_PIN, GPIO_PIN_SET);
  bsp_delay_ms(1);

  /* 只有 SDA 被从机拉住（低）才需要恢复 */
  if (HAL_GPIO_ReadPin(GPIOB, TOF_I2C_SDA_PIN) == GPIO_PIN_SET) {
    return;                                  /* 总线正常，直接返回 */
  }

  printf("I2C: SDA 被拉低（上次复位卡住），发 9 个时钟恢复…\r\n");
  for (i = 0U; i < 9U; i++) {
    HAL_GPIO_WritePin(GPIOB, TOF_I2C_SCL_PIN, GPIO_PIN_RESET);
    bsp_delay_us(5);
    HAL_GPIO_WritePin(GPIOB, TOF_I2C_SCL_PIN, GPIO_PIN_SET);
    bsp_delay_us(5);
  }
  /* STOP 时序：SCL 高时，SDA 由低变高 */
  HAL_GPIO_WritePin(GPIOB, TOF_I2C_SDA_PIN, GPIO_PIN_RESET);
  bsp_delay_us(5);
  HAL_GPIO_WritePin(GPIOB, TOF_I2C_SCL_PIN, GPIO_PIN_SET);
  bsp_delay_us(5);
  HAL_GPIO_WritePin(GPIOB, TOF_I2C_SDA_PIN, GPIO_PIN_SET);
  bsp_delay_us(5);

  if (HAL_GPIO_ReadPin(GPIOB, TOF_I2C_SDA_PIN) == GPIO_PIN_SET) {
    printf("I2C: 恢复成功（SDA 已释放）\r\n");
  } else {
    printf("I2C: ⚠️ SDA 仍被拉低 —— 可能真有短路，查接线\r\n");
  }
}

/* ---------------------------------------------------------------- I2C1 + XSHUT */
static void tof_i2c_init(void)
{
  GPIO_InitTypeDef g = {0};

  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_I2C1_CLK_ENABLE();

  tof_i2c_bus_recover();       /* 🔴 必须在配 AF4 之前：先把可能卡死的总线解锁 */

  g.Pin       = TOF_I2C_SCL_PIN | TOF_I2C_SDA_PIN;
  g.Mode      = GPIO_MODE_AF_OD;              /* I2C 必须开漏 */
  g.Pull      = GPIO_PULLUP;                  /* 板上 R17/R18 = 4.7K，模块另有 10K */
  g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF4_I2C1;
  HAL_GPIO_Init(GPIOB, &g);

  hi2c1.Instance             = I2C_PORT;
  hi2c1.Init.ClockSpeed      = 400000;        /* 400 kHz Fast Mode */
  hi2c1.Init.DutyCycle       = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1     = 0;
  hi2c1.Init.AddressingMode  = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2     = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode   = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK) Error_Handler();
}

static void tof_xshut_init(void)
{
  GPIO_InitTypeDef g = {0};

  g.Pin   = VL53_XSHUT_PIN;
  g.Mode  = GPIO_MODE_OUTPUT_PP;
  g.Pull  = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(TOF_XSHUT_PORT, &g);
  TOF_XSHUT_L();
}

/* ---------------------------------------------------------------- 总线扫描（排查接线）*/
/* 🔴 2026-10-07（用户："加入读取俩个 I2C 模块的 ID"）：读 TOF 的模块 ID。
 *   为什么要做进固件：模块**认没认到**只能靠"在线/掉线"间接判断，地址不对、插错、买到别的型号
 *   都只表现为"读不到距离"。ID 一读就知道：VL53L1X 的 model ID 在寄存器 0x010F，正常 0xEACC。
 *   返回 1 = 读到了，0 = 没应答/离线。*/
uint8_t tof_read_model_id(uint16_t *id)
{
  uint16_t v = 0;
  if (!s_online) return 0;
  if (VL53L1_RdWord(s_Dev, 0x010F, &v) != VL53L1_ERROR_NONE) return 0;
  if (id) *id = v;
  return 1;
}

void tof_dump_bus(void)
{
  uint8_t found = 0;

  printf("I2C1 扫描：");
  for (uint8_t a = 0x08; a <= 0x77; a++) {
    if (HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(a << 1), 2, 5) == HAL_OK) {
      printf(" 0x%02X", a);
      found++;
    }
  }
  if (!found) {
    printf(" 一个都没找到 ⚠️");
  } else {
    printf("  （共 %u 个）", (unsigned)found);
  }
  printf("\r\n");
  if (found == 0) {
    printf("  查：CN2 的 1=3.3V 2=GND 是否接对；SCL/SDA 是否接反；"
           "模块 VIN 是否按名字接（不是按排线顺序！）\r\n");
  }
}

/* ---------------------------------------------------------------- 初始化 */
void tof_init(void)
{
  VL53L1_Error st;

  s_online = 0U;
  reset_ranging_cache();
  tof_xshut_init();
  tof_i2c_init();

  /* 硬件复位：XSHUT 拉低 >10 ms（手册要求 >100 µs），再拉高等内部启动完成 */
  TOF_XSHUT_L();
  bsp_delay_ms(10);
  TOF_XSHUT_H();
  bsp_delay_ms(10);

  s_dev.I2cHandle  = &hi2c1;
  s_dev.I2cDevAddr = VL53L1X_ADDR;            /* 0x29 << 1 = 0x52 */

  st = VL53L1_WaitDeviceBooted(s_Dev);
  if (st != VL53L1_ERROR_NONE) {
    printf("TOF: 启动等待失败 (err=%d) —— 先查接线\r\n", (int)st);
    tof_dump_bus();
    return;
  }

  st = VL53L1_DataInit(s_Dev);
  if (st == VL53L1_ERROR_NONE) st = VL53L1_StaticInit(s_Dev);
  if (st == VL53L1_ERROR_NONE) st = start_ranging(s_short_mode);

  if (st != VL53L1_ERROR_NONE) {
    printf("TOF: 初始化失败 (err=%d)\r\n", (int)st);
    tof_dump_bus();
    return;
  }

  s_online = 1;
}

uint8_t tof_online(void) { return s_online; }
uint8_t tof_short_mode(void) { return s_short_mode; }
uint32_t tof_frame_seq(void) { return s_frame_seq; }

uint8_t tof_set_short_mode(uint8_t enabled)
{
  uint8_t short_mode = enabled != 0U;
  if (!s_online) {
    s_short_mode = short_mode;
    tof_init();
    return s_online;
  }
  if (short_mode == s_short_mode) return 1U;
  if (VL53L1_StopMeasurement(s_Dev) != VL53L1_ERROR_NONE) return 0U;
  reset_ranging_cache();
  if (start_ranging(short_mode) != VL53L1_ERROR_NONE) {
    tof_init();  /* 恢复切换前的模式 */
    return 0U;
  }
  s_short_mode = short_mode;
  return 1U;
}

/* 任务每 10 ms 检查一次就绪标志。只有传感器完成一帧才读结果，
 * 控制环和 D 命令从缓存取最近一次结果。 */
void tof_poll(void)
{
  VL53L1_RangingMeasurementData_t d;
  uint8_t ready = 0;

  if (!s_online) return;

  if (VL53L1_GetMeasurementDataReady(s_Dev, &ready) != VL53L1_ERROR_NONE) return;
  if (!ready) return;                         /* 还没测完：保留上一次的结果 */

  if (VL53L1_GetRangingMeasurementData(s_Dev, &d) != VL53L1_ERROR_NONE) return;
  if (s_current_roi == ROI_FULL) {
    s_frame_seq++;
    s_status = (uint8_t)d.RangeStatus;
    bb_record_tof(d.RangeMilliMeter, s_status);
    s_last_mm = (d.RangeStatus == 0) ? (uint16_t)d.RangeMilliMeter : TOF_MM_INVALID;
  } else if (s_current_roi != ROI_UNKNOWN) {
    bb_record_tof_roi(s_current_roi, d.RangeMilliMeter, (uint8_t)d.RangeStatus);
  }

  /* 本帧使用原 ROI。ST API 在清中断并启动下一帧时提交新窗口。 */
  uint8_t next = s_next_roi;
  if (next != s_current_roi && set_roi(next) != VL53L1_ERROR_NONE) {
    next = ROI_FULL;
    s_next_roi = ROI_FULL;
    if (set_roi(next) != VL53L1_ERROR_NONE) return;
  }
  if (VL53L1_ClearInterruptAndStartMeasurement(s_Dev) != VL53L1_ERROR_NONE) {
    s_current_roi = ROI_UNKNOWN;
    s_next_roi = ROI_FULL;
    s_last_mm = TOF_MM_INVALID;
    s_status = 0xFFU;
    return;
  }
  s_current_roi = next;
  s_next_roi = (next == ROI_LEFT || next == ROI_CENTER) ? (uint8_t)(next + 1U) : ROI_FULL;
  if (next != ROI_FULL) {
    /* 防撞、避障触发和遥测只消费全视野数据。 */
    s_last_mm = TOF_MM_INVALID;
    s_status = 0xFFU;
  }
}

uint16_t tof_read_mm(void)
{
  return s_online ? s_last_mm : TOF_MM_INVALID;      /* 纯缓存，无 I2C */
}

uint8_t tof_range_status(void) { return s_status; }

/* 🔴 2026-10-04：立刻 poll 一次再取（给 `D` 命令和人工排查用）*/
uint16_t tof_read_mm_force(void)
{
  tof_poll();
  return tof_read_mm();
}

/* BMI270（imu.c）要借用同一条 I2C1 */
I2C_HandleTypeDef *board_i2c1(void) { return &hi2c1; }

void tof_set_roi_scan_enabled(uint8_t enabled)
{
  s_roi_scan_enabled = enabled != 0U;
  if (!s_roi_scan_enabled) tof_cancel_roi_scan();
}

uint8_t tof_roi_scan_enabled(void) { return s_roi_scan_enabled; }

void tof_start_roi_scan(void)
{
  if (s_online && s_roi_scan_enabled && bb_recording() && s_current_roi == ROI_FULL)
    s_next_roi = ROI_LEFT;
}

void tof_cancel_roi_scan(void) { s_next_roi = ROI_FULL; }
