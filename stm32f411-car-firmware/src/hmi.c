/**
 * @file    hmi.c
 * @brief   人机交互三件套：按键梯田 / ST7789 TFT / WS2812B
 *
 *  TFT 初始化序列**照抄厂家参考代码**（不自己编）：
 *    资料/车架\2.4寸TFT模块8针-ST7789技术资料-GMT024-8pinSPI\
 *    03-参考代码\GMT024-8p10p-SPI-ST7789.c  →  TFT_init()
 */
#include "hmi.h"
#include "bsp.h"
#include <string.h>

extern ADC_HandleTypeDef hadc1;      /* 定义在 main.c */

/* ================================================================ 按键梯田 */
uint8_t hmi_key_from_adc(uint16_t adc)
{
  /* 四档电平（R9 = 10K 上拉；键号 = 板上丝印 KEY1–KEY4）
   *   KEY4 SW5 直连     -> 0     （实测 0）
   *   KEY3 SW4 R13 2.2K -> 738   （BOM 写 2K；实际 2.2K，差别可忽略）
   *   KEY2 SW3 R12 5.1K -> 1383  （实测 1380）
   *   KEY1 SW2 R11 10K  -> 2048  （实测 2052）
   *   都不按            -> 4095
   * ⚠️ 按"不实"时接触电阻串进来会让读数偏高（实测见过 1816 / 2213）——
   *    那是按键没按到底，不是器件错。边界取各档中点，余量 >300。
   */
  if (adc < 350U)  return KEY4;
  if (adc < 1050U) return KEY3;
  if (adc < 1717U) return KEY2;
  if (adc < 2300U) return KEY1;
  return KEY_NONE;
}

uint16_t hmi_key_raw(void)
{
  uint16_t v[3];
  ADC_ChannelConfTypeDef ch = {0};

  ch.Channel      = ADC_CHANNEL_8;     /* PB0 = ADC1_IN8 */
  ch.Rank         = 1;
  ch.SamplingTime = ADC_SAMPLETIME_84CYCLES;
  ch.Offset       = 0;
  if (HAL_ADC_ConfigChannel(&hadc1, &ch) != HAL_OK) return 4095U;

  for (int i = 0; i < 3; i++) {
    if (HAL_ADC_Start(&hadc1) != HAL_OK) return 4095U;
    if (HAL_ADC_PollForConversion(&hadc1, 10) != HAL_OK) {
      HAL_ADC_Stop(&hadc1);
      return 4095U;
    }
    v[i] = (uint16_t)HAL_ADC_GetValue(&hadc1);
    HAL_ADC_Stop(&hadc1);
  }
  /* 3 取中值，滤掉毛刺 */
  return (v[0] > v[1]) ? ((v[1] > v[2]) ? v[1] : ((v[0] > v[2]) ? v[2] : v[0]))
                       : ((v[0] > v[2]) ? v[0] : ((v[1] > v[2]) ? v[2] : v[1]));
}

uint8_t hmi_key_poll(void)
{
  return hmi_key_from_adc(hmi_key_raw());
}

/* ================================================================ TFT (SPI2 + ST7789) */
static SPI_HandleTypeDef hspi2;

#define TFT_CS_L()   HAL_GPIO_WritePin(LCD_GPIO_PORT, LCD_CS_PIN, GPIO_PIN_RESET)
#define TFT_CS_H()   HAL_GPIO_WritePin(LCD_GPIO_PORT, LCD_CS_PIN, GPIO_PIN_SET)
#define TFT_DC_L()   HAL_GPIO_WritePin(LCD_GPIO_PORT, LCD_DC_PIN, GPIO_PIN_RESET)
#define TFT_DC_H()   HAL_GPIO_WritePin(LCD_GPIO_PORT, LCD_DC_PIN, GPIO_PIN_SET)
#define TFT_RES_L()  HAL_GPIO_WritePin(LCD_RES_PORT, LCD_RES_PIN, GPIO_PIN_RESET)
#define TFT_RES_H()  HAL_GPIO_WritePin(LCD_RES_PORT, LCD_RES_PIN, GPIO_PIN_SET)

static void tft_spi_init(void)
{
  GPIO_InitTypeDef g = {0};

  __HAL_RCC_SPI2_CLK_ENABLE();

  g.Pin       = LCD_SCK_PIN | LCD_MOSI_PIN;     /* PB13 / PB15 */
  g.Mode      = GPIO_MODE_AF_PP;
  g.Pull      = GPIO_NOPULL;
  g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF5_SPI2;
  HAL_GPIO_Init(LCD_GPIO_PORT, &g);

  hspi2.Instance               = LCD_SPI;
  hspi2.Init.Mode              = SPI_MODE_MASTER;
  hspi2.Init.Direction         = SPI_DIRECTION_2LINES;   /* 只写，但 2LINES 最省事 */
  hspi2.Init.DataSize          = SPI_DATASIZE_8BIT;
  hspi2.Init.CLKPolarity       = SPI_POLARITY_LOW;       /* 厂家：SCK 空闲低 */
  hspi2.Init.CLKPhase          = SPI_PHASE_1EDGE;        /* 第一个上升沿采样 */
  hspi2.Init.NSS               = SPI_NSS_SOFT;
  hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;/* 50 MHz / 4 = 12.5 MHz */
  hspi2.Init.FirstBit          = SPI_FIRSTBIT_MSB;
  hspi2.Init.TIMode            = SPI_TIMODE_DISABLE;
  hspi2.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
  hspi2.Init.CRCPolynomial     = 7;
  if (HAL_SPI_Init(&hspi2) != HAL_OK) Error_Handler();
}

static void tft_cmd(uint8_t c)
{
  TFT_DC_L(); TFT_CS_L();
  HAL_SPI_Transmit(&hspi2, &c, 1, 50);
  TFT_CS_H();
}

static void tft_dat(uint8_t d)
{
  TFT_DC_H(); TFT_CS_L();
  HAL_SPI_Transmit(&hspi2, &d, 1, 50);
  TFT_CS_H();
}

/* Clockwise landscape maps logical (x, y) to native (TFT_H - 1 - y, x). */
static uint16_t tft_native_column(uint16_t y)
{
  return (uint16_t)(TFT_H - 1U - y);
}

static void tft_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
  uint16_t col_start = tft_native_column(y1);
  uint16_t col_end = tft_native_column(y0);
  tft_cmd(0x2A);
  TFT_DC_H(); TFT_CS_L();
  { uint8_t b[4] = { (uint8_t)(col_start >> 8), (uint8_t)col_start,
                     (uint8_t)(col_end >> 8), (uint8_t)col_end };
    HAL_SPI_Transmit(&hspi2, b, 4, 50); }
  TFT_CS_H();

  tft_cmd(0x2B);
  TFT_DC_H(); TFT_CS_L();
  { uint8_t b[4] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    HAL_SPI_Transmit(&hspi2, b, 4, 50); }
  TFT_CS_H();
}

void hmi_tft_init(void)
{
  tft_spi_init();

  TFT_CS_H();
  TFT_RES_L();
  bsp_delay_ms(50);
  TFT_RES_H();
  bsp_delay_ms(10);

  /* ↓↓↓ 以下序列照抄厂家 GMT024-8p10p-SPI-ST7789.c 的 TFT_init() ↓↓↓ */
  tft_cmd(0x11);                       /* Sleep Out */
  bsp_delay_ms(120);
  tft_cmd(0x3A); tft_dat(0x05);        /* 65k 色，16 bit */
  tft_cmd(0xC5); tft_dat(0x1A);        /* VCOM */
  tft_cmd(0x36); tft_dat(0x00);        /* 原生地址顺序，由窗口坐标旋转画面 */
  tft_cmd(0xB2); tft_dat(0x05); tft_dat(0x05); tft_dat(0x00); tft_dat(0x33); tft_dat(0x33);
  tft_cmd(0xB7); tft_dat(0x05);        /* Gate Control */
  tft_cmd(0xBB); tft_dat(0x3F);        /* VCOM */
  tft_cmd(0xC0); tft_dat(0x2C);        /* Power control */
  tft_cmd(0xC2); tft_dat(0x01);
  tft_cmd(0xC3); tft_dat(0x0F);
  tft_cmd(0xC4); tft_dat(0x20);
  tft_cmd(0xC6); tft_dat(0x01);        /* 帧率 111 Hz */
  tft_cmd(0xD0); tft_dat(0xA4); tft_dat(0xA1);
  tft_cmd(0xE8); tft_dat(0x03);
  tft_cmd(0xE9); tft_dat(0x09); tft_dat(0x09); tft_dat(0x08);
  tft_cmd(0xE0);                       /* Gamma + */
  tft_dat(0xD0); tft_dat(0x05); tft_dat(0x09); tft_dat(0x09); tft_dat(0x08); tft_dat(0x14);
  tft_dat(0x28); tft_dat(0x33); tft_dat(0x3F); tft_dat(0x07); tft_dat(0x13); tft_dat(0x14);
  tft_dat(0x28); tft_dat(0x30);
  tft_cmd(0xE1);                       /* Gamma - */
  tft_dat(0xD0); tft_dat(0x05); tft_dat(0x09); tft_dat(0x09); tft_dat(0x08); tft_dat(0x03);
  tft_dat(0x24); tft_dat(0x32); tft_dat(0x32); tft_dat(0x3B); tft_dat(0x14); tft_dat(0x13);
  tft_dat(0x28); tft_dat(0x2F);
  tft_cmd(0x20);                       /* 反显关（厂家就是这么写的）*/
  tft_cmd(0x29);                       /* 开显示 */
  /* ↑↑↑ 厂家序列结束 ↑↑↑ */
}

void hmi_tft_fill(uint16_t color)
{
  uint8_t  buf[512];
  uint32_t n = (uint32_t)TFT_W * (uint32_t)TFT_H;

  for (uint32_t i = 0; i < sizeof(buf); i += 2) {
    buf[i]     = (uint8_t)(color >> 8);
    buf[i + 1] = (uint8_t)(color & 0xFF);
  }

  tft_set_window(0, 0, TFT_W - 1, TFT_H - 1);
  tft_cmd(0x2C);                        /* Memory Write */
  TFT_DC_H(); TFT_CS_L();
  while (n > 0) {
    uint32_t chunk = (n > (sizeof(buf) / 2U)) ? (sizeof(buf) / 2U) : n;
    HAL_SPI_Transmit(&hspi2, buf, (uint16_t)(chunk * 2U), 200);
    n -= chunk;
  }
  TFT_CS_H();
}

void hmi_tft_bars(void)
{
  static const uint16_t bar[8] = { C_WHITE, C_YELLOW, C_CYAN, C_GREEN,
                                   C_MAGENTA, C_RED, C_BLUE, C_BLACK };
  uint32_t n = (uint32_t)TFT_W * ((uint32_t)TFT_H / 8U);
  uint8_t  buf[512];

  for (int b = 0; b < 8; b++) {
    for (uint32_t i = 0; i < sizeof(buf); i += 2) {
      buf[i]     = (uint8_t)(bar[b] >> 8);
      buf[i + 1] = (uint8_t)(bar[b] & 0xFF);
    }
    tft_set_window(0, (uint16_t)(b * (TFT_H / 8)), TFT_W - 1,
                   (uint16_t)((b + 1) * (TFT_H / 8) - 1));
    tft_cmd(0x2C);
    TFT_DC_H(); TFT_CS_L();
    uint32_t left = n;
    while (left > 0) {
      uint32_t chunk = (left > (sizeof(buf) / 2U)) ? (sizeof(buf) / 2U) : left;
      HAL_SPI_Transmit(&hspi2, buf, (uint16_t)(chunk * 2U), 200);
      left -= chunk;
    }
    TFT_CS_H();
  }
}

void hmi_tft_test(void)
{
  static const uint16_t seq[5] = { C_RED, C_GREEN, C_BLUE, C_WHITE, C_BLACK };
  for (int i = 0; i < 5; i++) {
    hmi_tft_fill(seq[i]);
    bsp_delay_ms(300);
  }
  hmi_tft_bars();
}

/* One RGB565 scanline per task invocation, with a deadline for the entire transaction. */
static uint8_t tft_row_write(uint8_t data, const uint8_t *bytes, uint16_t length,
                             uint32_t start, uint32_t budget)
{
  SPI_TypeDef *spi = hspi2.Instance;
  HAL_GPIO_WritePin(LCD_GPIO_PORT, LCD_DC_PIN, data ? GPIO_PIN_SET : GPIO_PIN_RESET);
  while (length-- != 0U) {
    while ((spi->SR & SPI_SR_TXE) == 0U) {
      if (DWT->CYCCNT - start >= budget) return 0U;
    }
    *(__IO uint8_t *)&spi->DR = *bytes++;
  }
  while ((spi->SR & (SPI_SR_TXE | SPI_SR_BSY)) != SPI_SR_TXE) {
    if (DWT->CYCCNT - start >= budget) return 0U;
  }
  __HAL_SPI_CLEAR_OVRFLAG(&hspi2);
  return 1U;
}

uint8_t hmi_tft_row(uint16_t x, uint16_t y, const uint8_t *pixels, uint16_t width)
{
  if (x >= TFT_W || y >= TFT_H || width == 0U || width > TFT_W - x) return 0U;
  if ((DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) == 0U) return 0U;
  uint16_t native_col = tft_native_column(y);
  uint16_t end = x + width - 1U;
  const uint8_t col[] = {(uint8_t)(native_col >> 8), (uint8_t)native_col,
                         (uint8_t)(native_col >> 8), (uint8_t)native_col};
  const uint8_t row[] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(end >> 8), (uint8_t)end};
  const uint8_t x_cmd = 0x2A, y_cmd = 0x2B, write_cmd = 0x2C;
  uint32_t start = DWT->CYCCNT;
  uint32_t budget = (SystemCoreClock / 1000000U) * 450U;
  __HAL_SPI_ENABLE(&hspi2);
  TFT_CS_L();
  uint8_t ok = tft_row_write(0U, &x_cmd, 1U, start, budget) &&
               tft_row_write(1U, col, 4U, start, budget) &&
               tft_row_write(0U, &y_cmd, 1U, start, budget) &&
               tft_row_write(1U, row, 4U, start, budget) &&
               tft_row_write(0U, &write_cmd, 1U, start, budget) &&
               tft_row_write(1U, pixels, width * 2U, start, budget);
  TFT_CS_H();
  return ok;
}

/* ================================================================ WS2812B (PB2) */
/* 🔴 2026-10-02 定案：**必须直接写 BSRR，不能用 HAL_GPIO_WritePin()！**
 *    HAL 的写脚函数每次调用要 ~25 个 CPU 周期（函数调用 + 参数判断 + 算掩码），
 *    塞进 1.25 µs 的位时序里会把 T0H 从 0.35 µs 拉到 ~0.60 µs、T1H 从 0.75 µs
 *    拉到 ~1.00 µs，**双双超出灯珠手册容差**（T0H ≤0.50 / T1H ≤0.85 / 周期 1.25±0.6）
 *    → 灯珠判定每一帧都非法 → **一直显示上电默认白色**（正好是实测现象）。
 *    BSRR 是一条存储指令（2 周期），时序才准。
 *
 *  📌 电平问题（3.3V 驱动 vs 5V 供电的 VIH=0.7×VDD=3.5V）**不是本次故障原因**：
 *    厂家参考电路就是 5V MCU 直连 DIN，实测也能工作。所以保持**推挽**输出。
 *    只有以后真的遇到"时序全对还是不亮"，再考虑开漏 + 5V 上拉（PB2 是 5V 容忍脚）。*/
#define WS_PIN_OPEN_DRAIN   0

#define WS_L()  (WS2812_PORT->BSRR = ((uint32_t)WS2812_PIN) << 16U)   /* 置位复位位 = 输出低 */
#define WS_H()  (WS2812_PORT->BSRR = (uint32_t)WS2812_PIN)            /* 置位设置位 = 输出高 */

/* 用 DWT 周期计数器做 ns 级延时（100 MHz -> 1 count = 10 ns）
 * WS2812B 时序：T0H 0.4µs±150ns / T1H 0.8µs±150ns / 周期 1.25µs±600ns
 * 这里取 0.35 / 0.75 µs，周期 1.25 µs（35 / 75 / 125 个周期）
 */
static void ws_dwt_init(void)
{
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static inline void ws_wait(uint32_t cycles)
{
  uint32_t t0 = DWT->CYCCNT;
  while ((DWT->CYCCNT - t0) < cycles) { }
}

void hmi_led_init(void)
{
  GPIO_InitTypeDef g = {0};

  ws_dwt_init();

  WS_L();
  g.Pin   = WS2812_PIN;
#if WS_PIN_OPEN_DRAIN
  g.Mode  = GPIO_MODE_OUTPUT_OD;       /* 开漏：高电平靠外部上拉到 5V */
#else
  g.Mode  = GPIO_MODE_OUTPUT_PP;       /* 推挽：只有 3.3V，满足不了 5V 供电时的 VIH */
#endif
  g.Pull  = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(WS2812_PORT, &g);
}

/* 诊断用：把数据线钉在固定电平，方便万用表量
 *   level = 1 → 释放（开漏；外部有上拉就是 5V，没有就是悬空 ≈ 0V）
 *   level = 0 → 拉低（0V）*/
void hmi_led_dbg(int level)
{
  if (level) {
    WS_H();
  } else {
    WS_L();
  }
}

void hmi_led_set(uint8_t r, uint8_t g, uint8_t b)
{
  uint8_t grb[3] = { g, r, b };        /* WS2812B 的字节序是 G-R-B */

  /* 🔴 发送期间必须关中断！
   * WS2812B 靠 1.25 µs/位的脉宽区分 0/1。只要被 USART6（ESP 数据）或 SysTick
   * 插进来一次，某一位就被拉长 → 整帧作废 → 现象正是"发命令有反应、但灯不变色"。
   * 整帧 24 位 + 复位约 90 µs；115200 下一个字节 87 µs，硬件 DR 能兜住 1 个字节，
   * 挂起的 RXNE 中断会在 __enable_irq() 后立刻执行，不会丢数据。*/
  __disable_irq();

  for (int i = 0; i < 3; i++) {
    uint8_t byte = grb[i];
    for (int bit = 7; bit >= 0; bit--) {
      if (byte & (uint8_t)(1U << bit)) {
        WS_H(); ws_wait(75); WS_L(); ws_wait(50);
      } else {
        WS_H(); ws_wait(35); WS_L(); ws_wait(90);
      }
    }
  }
  ws_wait(30000);                      /* 复位 >50 µs（WS2812B 要求），这里给 300 µs：
                                        * 克隆片/SK6812 有的要求 >80 µs，多给不亏 */
  __enable_irq();
}
