#include "bsp.h"
#include "esp8266.h"        /* printf 走 TCP 还是 USART1，由 esp_online() 决定 */
#include <stdio.h>

UART_HandleTypeDef huart1;

/* ---------------------------------------------------------------- 时钟 25MHz -> 100MHz */
static void clock_init(void)
{
  RCC_OscInitTypeDef o = {0};
  RCC_ClkInitTypeDef c = {0};

  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  o.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  o.HSEState       = RCC_HSE_ON;
  o.PLL.PLLState   = RCC_PLL_ON;
  o.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
  o.PLL.PLLM       = 25;          /* 25 MHz / 25 = 1 MHz  VCO 输入 */
  o.PLL.PLLN       = 200;         /* 1 MHz x 200 = 200 MHz  VCO 输出 */
  o.PLL.PLLP       = RCC_PLLP_DIV2;   /* 200 / 2 = 100 MHz SYSCLK */
  o.PLL.PLLQ       = 4;           /* 200 / 4 = 50 MHz（USB 用不到，留着） */
  if (HAL_RCC_OscConfig(&o) != HAL_OK) Error_Handler();

  c.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                   | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  c.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
  c.AHBCLKDivider  = RCC_SYSCLK_DIV1;      /* HCLK   = 100 MHz */
  c.APB1CLKDivider = RCC_HCLK_DIV2;        /* APB1   =  50 MHz */
  c.APB2CLKDivider = RCC_HCLK_DIV1;        /* APB2   = 100 MHz */
  if (HAL_RCC_ClockConfig(&c, FLASH_LATENCY_3) != HAL_OK) Error_Handler();
}

/* ---------------------------------------------------------------- GPIO */
static void gpio_init(void)
{
  GPIO_InitTypeDef g = {0};

  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();

  /* 板载 LED：PC13 推挽输出，默认灭 */
  HAL_GPIO_WritePin(LED_PORT, LED_PIN, GPIO_PIN_SET);
  g.Pin = LED_PIN; g.Mode = GPIO_MODE_OUTPUT_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LED_PORT, &g);

  /* 蜂鸣器：PB10 推挽输出，默认低 */
  HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, GPIO_PIN_RESET);
  g.Pin = BUZZER_PIN;
  HAL_GPIO_Init(BUZZER_PORT, &g);

  /* ESP8266 复位：PA15，默认拉高（不复位） */
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);
  g.Pin = ESP_RST_PIN;
  HAL_GPIO_Init(ESP_GPIO_PORT, &g);

  /* TFT 的 CS / DC / RES：默认拉高 */
  HAL_GPIO_WritePin(LCD_GPIO_PORT, LCD_CS_PIN | LCD_DC_PIN, GPIO_PIN_SET);
  HAL_GPIO_WritePin(LCD_RES_PORT, LCD_RES_PIN, GPIO_PIN_SET);
  g.Pin = LCD_CS_PIN | LCD_DC_PIN; HAL_GPIO_Init(LCD_GPIO_PORT, &g);
  g.Pin = LCD_RES_PIN;             HAL_GPIO_Init(LCD_RES_PORT, &g);

  /* 循迹通道选择 AD0/AD1/AD2：推挽输出 */
  g.Pin = TRK_AD0_PIN | TRK_AD1_PIN | TRK_AD2_PIN;
  HAL_GPIO_Init(TRK_GPIO_PORT, &g);
}

/* ---------------------------------------------------------------- 时基
 * 直接用 HAL 自带的 SysTick 时基（1 ms），中断在 stm32f4xx_it.c 里调 HAL_IncTick()。
 * 不要再自己覆写 HAL_InitTick —— 签名是 HAL_StatusTypeDef(uint32_t)，容易写错。
 */
uint32_t bsp_millis(void) { return HAL_GetTick(); }
void bsp_delay_ms(uint32_t ms) { HAL_Delay(ms); }

/* ---------------------------------------------------------------- DWT 微秒计时
 * Cortex-M4 的 DWT->CYCCNT 是 32 位周期计数器（100 MHz 下约 43 s 翻转一次，
 * 用"差值"就够）。专门用来量"某个环跑了多少微秒"。
 *
 * ⚠️ CYCCNT 是全局共享的：dwt_us() 返回"开机以来的微秒"，
 *    只在同一处做两次差才有意义，不要跨模块比大小。
 */
void dwt_init(void)
{
#if defined(DWT) && defined(CoreDebug)
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;   /* 打开跟踪单元 */
  DWT->CYCCNT = 0U;
  DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;             /* 启动周期计数器 */
#endif
}

uint32_t dwt_us(void)
{
#if defined(DWT) && defined(CoreDebug)
  return DWT->CYCCNT / (SystemCoreClock / 1000000U);
#else
  return HAL_GetTick() * 1000U;
#endif
}

/* ---------------------------------------------------------------- USART1 (调试口 / 蓝牙) */
void bsp_uart_init(uint32_t baud)
{
  GPIO_InitTypeDef g = {0};

  __HAL_RCC_USART1_CLK_ENABLE();

  g.Pin = BT_TX_PIN | BT_RX_PIN;
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_PULLUP;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF7_USART1;
  HAL_GPIO_Init(BT_GPIO_PORT, &g);

  huart1.Instance = BT_UART;
  huart1.Init.BaudRate = baud;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK) Error_Handler();
}

int bsp_putchar(int c)
{
  uint8_t b = (uint8_t)c;
  HAL_UART_Transmit(&huart1, &b, 1, HAL_MAX_DELAY);
  return c;
}

/* newlib 的 printf 走这里
 * 🔴 WiFi 透传建立后（esp_online()==1）日志改走 USART6 → ESP8266 → TCP，
 *    电脑上直接就能看到；没连上就走 USART1（蓝牙 / 调试口）。
 */
int _write(int fd, char *ptr, int len)
{
  (void)fd;
  if ((len > 0) && (esp_online() != 0U)) {
    esp_uart_write((const uint8_t *)ptr, (uint16_t)len);
    return len;
  }
  HAL_UART_Transmit(&huart1, (uint8_t *)ptr, (uint16_t)len, HAL_MAX_DELAY);
  return len;
}

/* ---------------------------------------------------------------- 心跳 */
void bsp_heartbeat(void)
{
  static uint32_t t = 0;
  if (bsp_millis() - t >= 500U) { t = bsp_millis(); LED_TOGGLE(); }
}

void bsp_init(void)
{
  clock_init();
  gpio_init();
  bsp_uart_init(BT_BAUD);
}
