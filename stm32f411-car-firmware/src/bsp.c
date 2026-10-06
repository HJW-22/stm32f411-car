/**
 * @file    bsp.c
 * @brief   板级支持：时钟、GPIO、调试串口、时基、printf 重定向
 *
 *  这个文件只干"最底层"的活，不含任何业务逻辑：
 *    · clock_init()   HSE 25 MHz → SYSCLK 100 MHz
 *    · gpio_init()    板载 LED / 蜂鸣器 / ESP 复位 / TFT 控制脚 / 循迹通道选择
 *    · bsp_uart_init()USART1 = 调试口（也是蓝牙 JDY-31 的座）
 *    · bsp_putchar() / _write()  printf 的重定向出口
 *    · dwt_init() / dwt_us()     微秒级计时（调度器量各环耗时用）
 *
 *  🔴 printf 走哪条串口是**动态**的：
 *       esp_online()==1（WiFi 透传已建立）→ 走 USART6 → ESP → TCP → 电脑
 *       否则                              → 走 USART1（蓝牙座 / USB-TTL）
 *     所以"开机日志看不到"是正常的：那时 TCP 还没建立，日志都在 USART1 上。
 *
 *  ⚠️ 所有串口发送都用**有限超时**（不用 HAL_MAX_DELAY）：
 *     串口一旦出问题，HAL_MAX_DELAY 会把主循环连同心跳一起挂住（踩过）。
 */
#include "bsp.h"
#include "esp8266.h"        /* printf 走 TCP 还是 USART1，由 esp_online() 决定 */
#include "heartbeat.h"      /* PC13 心跳灯（SysTick 中断里翻转）*/
#include "buzz.h"           /* 🔴 2026-10-07 蜂鸣器软件 PWM */
#include <stdio.h>

UART_HandleTypeDef huart1;

/* 串口发送的超时上限（ms）。40 ms 远大于一个字节的发送时间（115200 下 87 µs），
 * 正常情况一次就过；给这么大只是为了"绝不无限等"。*/
#define BSP_UART_TX_TO_MS   40U

/**
 * @brief   时钟树：HSE 25 MHz → PLL → SYSCLK 100 MHz
 *
 *  25 MHz / PLLM(25) = 1 MHz  →  × PLLN(200) = 200 MHz VCO
 *  200 / PLLP(2) = 100 MHz SYSCLK
 *  AHB = 100 MHz；APB1 = 50 MHz（TIM2/3/4 计数时钟 ×2 = 100 MHz）；APB2 = 100 MHz
 *
 *  ⚠️ 板上晶振是 **25 MHz**，不是常见的 8 MHz —— 改 PLLM 前先确认硬件。
 */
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

  /* ESP8266 复位：PA15，默认拉高（不复位）
   * PA15 复位后是 JTDI 复用态，先 DeInit 释放再配成输出。
   * （F4 的 SWD 默认开、不需要关 JTAG；__HAL_AFIO_REMAP_SWJ_NOJTAG 是 F1 的，F4 没有。）*/
  HAL_GPIO_DeInit(ESP_GPIO_PORT, ESP_RST_PIN);
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);
  g.Pin = ESP_RST_PIN;
  HAL_GPIO_Init(ESP_GPIO_PORT, &g);
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);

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

/* 微秒级忙等。只给 I2C 总线恢复这类**位级时序**用（5 µs 量级），
 * 控制路径千万别用（那就是典型的阻塞）。用 DWT 周期计数器实现，
 * 不依赖任何中断，所以在初始化早期（SysTick 还没配好）也能用。*/
void bsp_delay_us(uint32_t us)
{
#if defined(DWT) && defined(CoreDebug)
  uint32_t start = DWT->CYCCNT;
  uint32_t ticks = us * (SystemCoreClock / 1000000U);
  while ((DWT->CYCCNT - start) < ticks) { /* 忙等 */ }
#else
  volatile uint32_t n = us * (SystemCoreClock / 4000000U);
  while (n--) { /* 粗略忙等 */ }
#endif
}

/* ---------------------------------------------------------------- 微秒计时
 * 🔴 2026-10-02 重写：原来用 DWT->CYCCNT 直接算微秒，而它是 32 位、
 *    100 MHz 下 **42.9 秒就翻转一次**。翻转时 "现在 - 开始" 会算出一个
 *    42 亿的差值，`E` 表里就出现了 `imu 实测max 4252019625` 这种鬼数，
 *    还把"超预算"计数刷到 38095 次，等于这块体检数据全废。
 *
 *    现在改用 **SysTick 的毫秒计数 + 当前计数值**：
 *      · bsp_millis() 是 32 位毫秒，49.7 天才翻，够用
 *      · SysTick 是递减计数器，VAL 从 LOAD 递减到 0
 *      · 微秒 = 毫秒×1000 + (LOAD - VAL) / 每微秒周期数
 *
 *    ⚠️ 读 VAL 和读毫秒之间必须一致：先读 ms、再读 VAL、再读 ms，
 *       两次 ms 不同就重读 —— 否则在毫秒边界上会差 1000 µs。
 *
 *    精度 1 µs，量"某个环跑了多少微秒"完全够（各环在几百 µs 量级）。
 */
void dwt_init(void)
{
#if defined(DWT) && defined(CoreDebug)
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0U;
  DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;
#endif
  /* 什么都不用配：SysTick 由 HAL_Init() 起好，直接用 */
}

uint32_t dwt_us(void)
{
  uint32_t ms0, ms1, load, val, cycles;

  load = SysTick->LOAD;                 /* 一个毫秒周期数（如 100000-1）*/
  if (load == 0U) return bsp_millis() * 1000U;

  for (;;) {
    ms0 = bsp_millis();
    val = SysTick->VAL;
    ms1 = bsp_millis();
    if (ms0 == ms1) break;              /* 两次毫秒一致，说明没跨边界 */
  }

  /* VAL 递减：已走过的周期 = LOAD - VAL（VA 可能是 LOAD 或 0）*/
  cycles = (val > load) ? 0U : (load - val);
  return ms0 * 1000U + cycles / (SystemCoreClock / 1000000U);
}

/* ================================================================ 串口发送环形缓冲
 * 🔴 2026-10-02 加，这是"控制环抖动/迟到"的**真正根因**：
 *
 *  症状：`E` 表里 steer 最长 7435 µs（周期只有 10 ms）、tune 超预算 1142 次、
 *        控制环迟到 442 次。
 *  原因：`_write()` 原来用 HAL_UART_Transmit **阻塞发送**。
 *        115200 波特率下 1 字节约 87 µs，一行 60 字节的日志就是 **5.2 ms 纯阻塞**。
 *        每打一行日志，控制环就停 5 ms —— 采样和输出都被推迟，
 *        转弯/巡线自然"超调、抖动"。
 *  对策：printf 只往**环形缓冲**里塞（几十个周期，立即返回），
 *        由 TXE 中断在后台把字节喂给串口。控制环再也不会被日志卡住。
 *
 *  代价：缓冲满时**丢字符**（返回丢弃数），绝不阻塞。
 *        缓冲 2048 字节 @115200 ≈ 178 ms 的日志量，正常打印远远够。
 */
#define BSP_TX_BUF_SZ   2048U
#define BSP_TX_BUF_MASK (BSP_TX_BUF_SZ - 1U)

typedef struct {
  volatile uint16_t head;     /* 写入位置（主循环改）*/
  volatile uint16_t tail;     /* 读出位置（中断改）*/
  volatile uint32_t drop;     /* 缓冲满丢掉的字节数（诊断用）*/
  uint8_t           buf[BSP_TX_BUF_SZ];
} bsp_txring_t;

static bsp_txring_t s_tx1;    /* USART1：调试口 / 蓝牙 */
static bsp_txring_t s_tx6;    /* USART6：ESP8266 */

static void txring_reset(bsp_txring_t *r)
{
  r->head = 0U;
  r->tail = 0U;
  r->drop = 0U;
}

/* 往环形缓冲塞数据：**不阻塞**。返回被丢掉的字节数（0 = 全部收下）。*/
static uint32_t txring_push(bsp_txring_t *r, const uint8_t *p, uint16_t len)
{
  uint16_t i;
  uint32_t dropped = 0U;

  for (i = 0U; i < len; i++) {
    uint16_t next = (uint16_t)((r->head + 1U) & BSP_TX_BUF_MASK);
    if (next == r->tail) {          /* 满：丢这个字节（不阻塞！）*/
      r->drop++;
      dropped++;
      continue;
    }
    r->buf[r->head] = p[i];
    r->head = next;
  }
  return dropped;
}

/* 中断里调：把缓冲里的字节喂给串口，直到没数据或 TXE 消失 */
void bsp_tx1_isr(void)
{
  if ((USART1->SR & USART_SR_TXE) == 0U) return;
  while (s_tx1.tail != s_tx1.head) {
    if ((USART1->SR & USART_SR_TXE) == 0U) break;
    USART1->DR = s_tx1.buf[s_tx1.tail];
    s_tx1.tail = (uint16_t)((s_tx1.tail + 1U) & BSP_TX_BUF_MASK);
  }
  if (s_tx1.tail == s_tx1.head) {
    __HAL_UART_DISABLE_IT(&huart1, UART_IT_TXE);   /* 发完就关中断，省 CPU */
  }
}

void bsp_tx6_isr(void)
{
  if ((USART6->SR & USART_SR_TXE) == 0U) return;
  while (s_tx6.tail != s_tx6.head) {
    if ((USART6->SR & USART_SR_TXE) == 0U) break;
    USART6->DR = s_tx6.buf[s_tx6.tail];
    s_tx6.tail = (uint16_t)((s_tx6.tail + 1U) & BSP_TX_BUF_MASK);
  }
  if (s_tx6.tail == s_tx6.head) {
    __HAL_UART_DISABLE_IT(&huart6, UART_IT_TXE);
  }
}

/* ================================================================ USART1 接收（蓝牙 JDY-31）
 * 🔴 2026-10-04 加。**原状**：USART1 只实现了**发送**（printf 的出口）——
 *    中断处理里只看 TXE 不看 RXNE，而且 **RXNE 中断从来没使能过**
 *    ⇒ JDY-31 发来的字节不触发中断、没人读，烂在数据寄存器里。
 *
 *    ⚠️ 这不是"printf 占了串口"（那是误解）：USART1 本来就是
 *       `UART_MODE_TX_RX` 双向配置、NVIC 也已使能，**只是接收那段代码没写**。
 *
 *  ⇒ 这里补上：环形缓冲 + RXNE 中断，对外和 ESP8266 那条路（`esp_get_line`）对称。
 *
 *  ⚠️ 中断里**必须读 DR** —— 读 DR 才清 RXNE 标志。不读就退出的话，
 *     中断会立刻**再进来**，主循环永远不前进（表现为整机假死）。*/
#define BSP_RX1_SZ   256U
#define BSP_RX1_MASK (BSP_RX1_SZ - 1U)

static volatile uint8_t  s_rx1[BSP_RX1_SZ];
static volatile uint16_t s_rx1_head;
static volatile uint16_t s_rx1_tail;
static volatile uint32_t s_rx1_ovf;

void bsp_rx1_isr(void)
{
  /* 一次中断可能积压多个字节：一直读到 RXNE 清掉为止 */
  while ((USART1->SR & USART_SR_RXNE) != 0U) {
    uint8_t  b    = (uint8_t)(USART1->DR & 0xFF);      /* ← 读 DR 清标志 */
    uint16_t next = (uint16_t)((s_rx1_head + 1U) & BSP_RX1_MASK);
    if (next == s_rx1_tail) {
      s_rx1_ovf++;                                     /* 满：丢，绝不阻塞 */
    } else {
      s_rx1[s_rx1_head] = b;
      s_rx1_head = next;
    }
  }
}

void bsp_rx1_enable(void) { __HAL_UART_ENABLE_IT(&huart1, UART_IT_RXNE); }

void bsp_rx1_flush(void)
{
  s_rx1_head = 0U;
  s_rx1_tail = 0U;
}

uint32_t bsp_rx1_ovf(void) { return s_rx1_ovf; }

/* 取一行（\n 或 \r 结尾）。有完整行返回 1，否则 0。**不阻塞** */
int bsp_rx1_get_line(char *out, int maxlen)
{
  static char     line[BSP_RX1_SZ];
  static uint16_t len;
  int got = 0;

  if ((out == NULL) || (maxlen < 2)) return 0;

  while (s_rx1_tail != s_rx1_head) {
    char c = (char)s_rx1[s_rx1_tail];
    s_rx1_tail = (uint16_t)((s_rx1_tail + 1U) & BSP_RX1_MASK);

    if ((c == '\n') || (c == '\r')) {
      if (len > 0U) {
        int i;
        for (i = 0; (i < (int)len) && (i < (maxlen - 1)); i++) out[i] = line[i];
        out[i] = '\0';
        len = 0U;
        got = 1;
        break;
      }
    } else if (len < (uint16_t)(sizeof(line) - 1U)) {
      line[len++] = c;
    }
  }
  return got;
}

/* 给外面的入口：把数据塞进 USART1 / USART6 的发送缓冲并启动中断发送 */
void bsp_tx1_write(const uint8_t *p, uint16_t len)
{
  if (len == 0U) return;
  (void)txring_push(&s_tx1, p, len);
  __HAL_UART_ENABLE_IT(&huart1, UART_IT_TXE);
}

void bsp_tx6_write(const uint8_t *p, uint16_t len)
{
  if (len == 0U) return;
  (void)txring_push(&s_tx6, p, len);
  __HAL_UART_ENABLE_IT(&huart6, UART_IT_TXE);
}

uint32_t bsp_tx_drop(void) { return s_tx1.drop + s_tx6.drop; }

/* 缓冲里还没发出去的字节数。
 * 🔴 黑匣子倾倒时用它做**流控**：一次灌 8 KB 进 2 KB 的缓冲必然丢数据
 *    （踩过：307 条只收到 97 条、最后一行断在半截）。
 *    倾倒方每写一行就等缓冲排空，才能一条不少地送出去。*/
uint32_t bsp_tx6_pending(void)
{
  return (uint32_t)((uint16_t)(s_tx6.head - s_tx6.tail) & BSP_TX_BUF_MASK);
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

  /* 🔴 发送走环形缓冲+中断，所以这里**不开 TXE 中断**（没数据时开着会空转），
   *    等 bsp_tx1_write() 塞进第一个字节时再开。但 NVIC 必须先使能。*/
  txring_reset(&s_tx1);
  HAL_NVIC_SetPriority(USART1_IRQn, 6, 0);
  HAL_NVIC_EnableIRQ(USART1_IRQn);

  /* 🔴 2026-10-04 加：打开**接收**中断 —— 蓝牙 JDY-31 的命令从这条口进来。
   *    在此之前只开发送，RXNE 从未使能 ⇒ 蓝牙发来的字节没人读（见 bsp.h 说明）。*/
  bsp_rx1_flush();
  bsp_rx1_enable();
}

int bsp_putchar(int c)
{
  uint8_t b = (uint8_t)c;
  bsp_tx1_write(&b, 1U);          /* 走缓冲，不阻塞 */
  return c;
}

/* ---------------------------------------------------------------- 蓝牙波特率（运行时可切）
 * 🔴 2026-10-04 加。为什么需要：JDY-31 **出厂默认 9600**（手册第 7 页），
 *    而本固件 USART1 用 `BT_BAUD`（115200）。手上的模块哪个是哪个说不准，
 *    做成运行时可切就不用为了试另一个模块重烧固件。
 *
 *  ⚠️ 只改 USART1 —— USART6（ESP8266）是固定 115200，别动。*/
static uint32_t s_bt_baud = BT_BAUD;

uint32_t bsp_bt_baud(void) { return s_bt_baud; }

void bsp_bt_set_baud(uint32_t baud)
{
  if ((baud != 9600U) && (baud != 115200U)) return;   /* 只允许这两档，防手滑 */

  /* 先把待发队列清空再改，否则新波特率下会吐出一串乱码 */
  bsp_rx1_flush();
  txring_reset(&s_tx1);

  s_bt_baud = baud;
  huart1.Init.BaudRate = baud;
  (void)HAL_UART_Init(&huart1);          /* 重新初始化 USART1 */

  /* ⚠️ HAL_UART_Init 会把中断配置清掉，必须重新使能，否则收发全哑 */
  bsp_rx1_enable();
  __HAL_UART_ENABLE_IT(&huart1, UART_IT_TXE);
  __HAL_UART_DISABLE_IT(&huart1, UART_IT_TXE);   /* 队列是空的，先关掉发送中断 */
}

/* 🔴 2026-10-05 加：**日志改道开关**（USART6 静默窗口）。
 *
 *  为什么需要：USART6 是**两条用途共用一根线** ——
 *    ① 跟 WiFi 模块说 AT 指令（`esp_cmd` / `+++`）
 *    ② 打调试日志（printf → TCP → 电脑）
 *  而 `+++`（退出透传）有个**硬要求**：它前面 20 ms、后面 20 ms 必须是**静默**的
 *  —— 线上不能有任何别的字节，否则模块把它当普通数据，退不出来。
 *  以前日志随时可能插进那个窗口（比如恰好打一行 `[WIFI] 连接失败…`）
 *  ⇒ **`+++` 时灵时不灵**，最后只能靠整车断电。
 *
 *  现在：置 1 ⇒ `_write()` **改走 USART1**（串口/调试口），USART6 上只剩 AT 指令。
 *  ⚠️ 不是"丢弃"日志，是**改从另一个口出去** —— 你照样能在串口看到它。
 *  ⚠️ 用完必须清 0（见 `esp_exit_passthrough()`），否则日志再也不走 WiFi。*/
volatile uint8_t g_uart6_silent = 0U;

/* 把 USART6 的发送缓冲**排空**（等它真的发完，不是丢掉了）。
 *  为什么需要：`bsp_tx6_write` 只是把字节塞进环形缓冲、由中断慢慢发。
 *  发 `+++` 之前如果缓冲里还压着日志，那几十毫秒内线上就不静默 ⇒ `+++` 失效。
 *  这里给它 50 ms 排空时间（115200 下 50 ms ≈ 570 字节，远超一个缓冲）。*/
void bsp_tx6_drain(void)
{
  uint32_t t0 = HAL_GetTick();
  while ((bsp_tx6_pending() > 0U) && ((HAL_GetTick() - t0) < 50U)) {
    /* 忙等：中断在后台把这批字节发出去 */
  }
}

/* newlib 的 printf 走这里
 * 🔴 改走**环形缓冲 + 中断发送**（见上面 bsp_txring_t 的说明）：
 *    原来用 HAL_UART_Transmit 阻塞发送，一行 60 字节的日志在 115200 下
 *    要卡主循环 5.2 ms —— 控制周期才 10 ms，等于日志把控制环堵死了。
 *    现在塞进缓冲就返回（几十个周期），串口由中断在后台慢慢发。
 * 日志走哪条串口：WiFi 通了走 USART6（→TCP→电脑），否则走 USART1（蓝牙/调试口）。
 * 🔴 2026-10-05：`g_uart6_silent` 置位时**强制走 USART1**（给 `+++` 让出静默窗口）。
 */
int _write(int fd, char *ptr, int len)
{
  (void)fd;
  if (len <= 0) return len;
  if (len > 0xFFFF) len = 0xFFFF;

  if ((esp_online() != 0U) && (g_uart6_silent == 0U)) {
    bsp_tx6_write((const uint8_t *)ptr, (uint16_t)len);
  } else {
    bsp_tx1_write((const uint8_t *)ptr, (uint16_t)len);
  }
  return len;
}

/* ---------------------------------------------------------------- 心跳
 * 🔴 心跳灯已搬进 **SysTick 中断**（heartbeat.c），主循环版的 bsp_heartbeat() 已删除。
 *    原因：ESP 连接重试一卡住主循环就停摆 → 灯冻住 →
 *    「主循环死了」和「只是网络不通」完全分不出来（这次排查吃了这个亏）。
 *    现在灯只在中断里翻转：**灯还在闪 = MCU 没死**。
 */

void bsp_init(void)
{
  clock_init();
  gpio_init();
  bsp_uart_init(BT_BAUD);
  dwt_init();                 /* 微秒计时（调度器量各环耗时用）*/
  heartbeat_init();           /* PC13 交给 SysTick 里的节奏发生器 */
  buzz_init();                /* 🔴 2026-10-07 蜂鸣器软件 PWM（TIM5 斩波 PB10）*/
}
