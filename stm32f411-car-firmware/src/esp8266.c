/**
 * @file    esp8266.c
 * @brief   ATK-MW8266D (ESP8266) AT 驱动 —— 移植自正点原子官方 atk_mw8266d.c
 *
 *  官方出处：
 *    stm32f411-car-firmware资料\【正点原子】WIFI模块ATK-ESP8266资料（新资料）\
 *    2，程序源码\ATK-ESP8266模块TCP透传实验\MiniSTM32F103开发板\
 *    Drivers\BSP\ATK_MW8266D\atk_mw8266d.c        （AT 指令序列 / 复位时序照抄）
 *
 *  本板接线：PA11=USART6_TX / PA12=USART6_RX / PA15=模块 REST(低有效)
 *
 *  v2 修掉的三个坑（都是实测踩出来的，别再动）：
 *    ① ESP 回 "busy p..." 表示「上一条还没处理完」，直接发下一条会被丢掉
 *       → esp_cmd() 见到 busy 就等 300 ms 重发（最多 5 次）
 *    ② AT+CIFSR 应答有好几行，不能一解析到 IP 就发下一条（会被吞）
 *       → 统一用 esp_cmd() 等整条应答的 "OK"
 *    ③ AT+RST 之后 1.2 s 不够模块启动 → 实测改成等 1.5 s 再 at_test，且
 *       RESTORE / RST 只在本次上电第一次做，重试走轻量路径
 *
 *  ⚠️ 透传（CIPMODE=1 + CIPSEND）之后 USART6 上不能再发 AT 指令，要 "+++" 退出。
 *     所以进透传前 printf 走 USART1，进透传后（esp_online()==1）printf 走 TCP。
 */
#include "esp8266.h"
#include "bsp.h"
#include "wifi_config.h"
#include <string.h>
#include <stdio.h>

UART_HandleTypeDef huart6;

/* ================================================================ 接收缓冲 */
#define ESP_RX_SZ       1024

static volatile uint8_t  s_rx[ESP_RX_SZ];
static volatile uint16_t s_rx_len;
static volatile uint32_t s_ovf_cnt;
static uint16_t          s_rd;

/* ================================================================ 状态 */
static volatile uint8_t  s_state = ESP_ST_OFFLINE;
static uint32_t          s_retry_at;
static char              s_err[20]  = "none";
static char              s_ip[20]   = "0.0.0.0";
static char              s_line[96];
static uint8_t           s_line_len;
static uint8_t           s_boot_done;          /* RESTORE/RST 只做一次 */

/* 诊断用快照（调试器可以直接读，帮你看 ESP 到底回了什么）*/
static char              s_last_rsp[64];
static volatile uint32_t s_busy_cnt;
static volatile uint32_t s_cmd_cnt;

static const char        s_closed[] = "CLOSED";
static uint8_t           s_cmatch;
static volatile uint8_t  s_lost;

/* ================================================================ 中断 */
void USART6_IRQHandler(void)
{
  uint32_t sr = ESP_UART->SR;

  /* 发送：把 bsp.c 环形缓冲里的字节喂出去（不阻塞主循环）*/
  if (sr & USART_SR_TXE) {
    bsp_tx6_isr();
  }
  if (sr & USART_SR_RXNE) {
    uint8_t b = (uint8_t)(ESP_UART->DR & 0xFF);
    if (s_rx_len < (ESP_RX_SZ - 1U)) {
      s_rx[s_rx_len++] = b;
      s_rx[s_rx_len]   = 0;
    } else {
      s_ovf_cnt++;
    }
  }
  if (sr & USART_SR_IDLE) {
    volatile uint32_t t = ESP_UART->DR;
    (void)t;
  }
}

/* ================================================================ AT 对话闸门
 * 🔴 2026-10-05（非堵塞的**第 0 段**：先铺前提，不改连接流程本身）
 *
 *   为什么要有它：把"死等 AT 应答"改成"下次再来看看"（非堵塞）时会冒出两个抢线问题，
 *   上次改非堵塞就是死在这里（改完再也连不上，退回 34bb579）：
 *     ① **日志和 AT 指令共用 USART6**：让出 CPU 后，随便一行 printf 都会插进 AT 对话里；
 *     ② **两个消费者抢同一个接收缓冲**：`esp_get_line()`（读 TCP 命令）会把 AT 应答吃掉，
 *        于是 AT 对话永远等不到应答。
 *   ⇒ 对话期间必须：日志改走 USART1（`g_uart6_silent`）+ `esp_get_line()` 一行都不交出去。
 *   另外实测过模块的**迟到应答漏成了车命令**（串口里出现 `ERR 不认识的命令: +CWJAP:3`），
 *   所以对话结束后还要再丢弃 `DIALOG_TAIL_MS` 这么久（尾巴字节）。
 *   ⚠️ 兜底：这个开关要是漏了，日志会永远走串口、网页全哑 ⇒ `DIALOG_MAX_MS` 超时强清。*/
#define DIALOG_TAIL_MS   200U
#define DIALOG_MAX_MS    30000U
static volatile uint8_t s_dialog     = 0U;   /* 1 = AT 对话进行中 */
static uint32_t         s_dialog_t0  = 0U;   /* 对话开始时刻（兜底用）*/
static uint32_t         s_dialog_end = 0U;   /* 对话结束时刻（尾巴窗口起点）*/

static void rx_flush(void)
{
  __disable_irq();
  s_rx_len = 0U;
  s_rd     = 0U;
  s_rx[0]  = 0;
  __enable_irq();
  s_cmatch   = 0U;
  s_line_len = 0U;
}

/* ================================================================ 发送 */
static void esp_tx(const char *s)
{
  HAL_UART_Transmit(&huart6, (uint8_t *)s, (uint16_t)strlen(s), 200U);
}

void esp_uart_write(const uint8_t *buf, uint16_t len)
{
  if ((buf == NULL) || (len == 0U)) return;

  /* 🔴 2026-10-02 改：不再用 HAL_UART_Transmit 阻塞发送。
   *    原来 300 ms 超时的阻塞发送，一行 60 字节的日志要卡 5.2 ms，
   *    而控制周期只有 10 ms —— `E` 表里 steer 最长 7435 µs、控制环迟到 442 次
   *    就是这个造成的（日志把控制环堵死 → 采样滞后 → 转弯超调抖动）。
   *    现在塞进 USART6 的环形缓冲（bsp.c），由 TXE 中断在后台发，绝不阻塞。*/
  bsp_tx6_write(buf, len);
}

/* 把当前缓冲快照进 s_last_rsp（调试器可读）*/
static void rsp_snapshot(void)
{
  uint16_t n = s_rx_len;
  uint16_t i;
  if (n > (sizeof(s_last_rsp) - 1U)) n = sizeof(s_last_rsp) - 1U;
  for (i = 0U; i < n; i++) s_last_rsp[i] = (char)s_rx[i];
  s_last_rsp[n] = '\0';
}

/* ================================================================ AT 收发
 * 0 = 命中 ack；1 = ERROR/FAIL；2 = 超时；3 = 一直 busy
 *
 * 🔴 相对原版**唯一的改动**（2026-10-02 加，其余全部与正点原子原版一致）：
 *    加一个"单次调用总耗时上限" ESP_CMD_BUDGET_MS。
 *    原因：桥接/WiFi 不在时，连接重试会把主循环一占 25 s 以上
 *    （AT+CWJAP 20 s + RESTORE 4 s + 硬件复位 1.6 s），期间编码器、速度环、
 *    遥测、心跳灯全停 —— 现象就是"整机假死"。加了预算后最坏只占 3 s 就让出。
 *    AT 指令序列本身一个字节都没改。
 */
#define ESP_CMD_BUDGET_MS        3000U    /* 短指令（AT / CWMODE / ATE0 / CIPSTA …）*/
/* 🔵 2026-10-05：**长步骤**单独给预算。
 *   起因（实测 22:57，DAP 复位后）：连续 6 次 `join ap`（5 次关联失败 + 1 次取 IP 失败），
 *   约 3 分钟后才自己连上。查出来是这里：`AT+CWJAP` 标称等 20 s，**被 3000 ms 预算砍成 3 s**，
 *   而且失败后代码会**紧接着把 CWJAP 再发一遍**（又只有 3 s）—— 关联路由器本来就要 3~6 s，
 *   于是"路由器稍慢 ⇒ 两段都被砍 ⇒ 报 join ap"，下一轮重试又从硬复位+RESTORE 重来（约 13 s/轮）。
 *   现在：关联 / 连服务器这两步用 10 s 预算，其余步骤仍是 3 s（主循环不会被长指令占住）。
 *   关联**只发一遍**（`esp_cmd_b` 现在能同时认两个应答："WIFI CONNECTED" 或 "OK"），
 *   所以最坏占住主循环 ~10 s。*/
#define ESP_CMD_BUDGET_LONG_MS   10000U

static uint8_t esp_cmd_b(const char *cmd, const char *ack, const char *ack2,
                         uint32_t to_ms, uint32_t budget_ms)
{
  uint8_t  busy_retry = 0U;
  uint32_t t0;
  uint32_t t_begin = bsp_millis();

  s_cmd_cnt++;

  if ((ack == NULL) || (to_ms == 0U)) {
    rx_flush();
    bsp_delay_ms(50);
    esp_tx(cmd);
    esp_tx("\r\n");
    return 0U;
  }

  for (;;) {
    rx_flush();
    bsp_delay_ms(50);                 /* 指令之间留缝，别把模块逼忙 */
    esp_tx(cmd);
    esp_tx("\r\n");

    t0 = bsp_millis();
    for (;;) {
      if ((bsp_millis() - t0) >= to_ms) { rsp_snapshot(); return 2U; }
      if ((bsp_millis() - t_begin) >= budget_ms) { rsp_snapshot(); return 2U; }

      if (s_rx_len > 0U) {
        const char *p = (const char *)s_rx;

        if ((strstr(p, ack) != NULL) ||
            ((ack2 != NULL) && (strstr(p, ack2) != NULL))) { rsp_snapshot(); return 0U; }

        if (strstr(p, "busy") != NULL) {          /* 模块还在处理上一条 */
          s_busy_cnt++;
          rsp_snapshot();
          if (busy_retry < 5U) { busy_retry++; bsp_delay_ms(300); break; }
          return 3U;
        }
        if ((strstr(p, "ERROR") != NULL) || (strstr(p, "FAIL") != NULL)) {
          rsp_snapshot();
          return 1U;
        }
      }
    }

    /* busy 重试也受同一个预算约束，否则 5 次 × 300 ms 会再拖 1.5 s */
    if ((bsp_millis() - t_begin) >= budget_ms) { rsp_snapshot(); return 2U; }
  }
}

/* 默认预算的薄包装：短指令照旧只占 3 s */
static uint8_t esp_cmd(const char *cmd, const char *ack, uint32_t to_ms)
{
  return esp_cmd_b(cmd, ack, NULL, to_ms, ESP_CMD_BUDGET_MS);
}

static uint8_t esp_at_test(void)
{
  uint8_t i;
  for (i = 0U; i < 8U; i++) {
    if (esp_cmd("AT", "OK", 600U) == 0U) return 0U;
    bsp_delay_ms(250);
  }
  return 1U;
}

static void esp_hw_reset(void)
{
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_RESET);
  bsp_delay_ms(100);
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);
  bsp_delay_ms(1500);                 /* 官方给 500 ms，实测 1.5 s 更稳 */
}

/* ================================================================ 连接流程 */
static uint8_t esp_do_connect_inner(void)
{
  char cmd[96];

  if (s_boot_done == 0U) {
    /* ---------- 首次：完整初始化（会清掉模块里的旧配置）---------- */
    esp_hw_reset();
    if (esp_at_test() != 0U) { strcpy(s_err, "no AT"); return 1U; }

    (void)esp_cmd("AT+RESTORE", "ready", 4000U);
    /* 🔴 2026-10-05：恢复出厂后给模块 **3.5 s** 缓过来（官方要求 3~5 s），原来只等 1 s。
     *   实测当晚 9 次重启：`join ap`（模块回 `+CWJAP:3` = **找不到 AP**）只出现在
     *   "刚上电/复位后的第一次连接"—— 而那条路会跑 RESTORE —— 每次代价约 +25 s；
     *   轻量路（不跑 RESTORE）5 次零失败。⇒ 先补足这个等待时间（最小的一刀）。*/
    bsp_delay_ms(3500U);
    if (esp_at_test() != 0U) { strcpy(s_err, "no AT2"); return 1U; }

    if (esp_cmd("AT+CWMODE=1", "OK", 1500U) != 0U) { strcpy(s_err, "cwm_mode"); return 3U; }
    (void)esp_cmd("ATE0", "OK", 1000U);
    (void)esp_cmd("AT+CIPMUX=0", "OK", 1000U);
    /* ⚠️ `s_boot_done = 1U` **不在这里**（原位置）—— 见函数末尾的说明。*/
  } else {
    /* ---------- 重试：轻量路径，只确认模块在不在 ---------- */
    if (esp_at_test() != 0U) {
      esp_hw_reset();
      if (esp_at_test() != 0U) { strcpy(s_err, "no AT"); return 1U; }
    }
    (void)esp_cmd("ATE0", "OK", 1000U);
  }

  /* ---------- 🔴 先写死静态 IP，再去关联 AP（顺序不能反！）
   * 实测（2026-10-02）：模块能连上路由器（回 "WIFI CONNECTED"），
   * 却**一直拿不到 DHCP 地址**（等不到 "WIFI GOT IP"）⇒ 关联这一步永远超时。
   * 对策：关联**之前**就把静态地址下发好，让模块这一步不需要 DHCP。
   * ⚠️ 必须写在 AT+CWJAP 之前 —— 写在后面的话关联本来就失败，那步永远执行不到。
   * 容错：回 ERROR 也继续（有些固件不支持这条），用 1.5 s 短超时+只等一个字符。*/
  sprintf(cmd, "AT+CIPSTA=\"%s\",\"%s\",\"%s\"",
          WIFI_STATIC_IP, WIFI_STATIC_GW, WIFI_STATIC_MASK);
  (void)esp_cmd(cmd, "K", 1500U);
  bsp_delay_ms(200);

  /* ---------- 连 WiFi ----------
   * 🔴 等待关键字要跟着"用不用 DHCP"走：
   *    · DHCP 方式：关联成功后会回 "WIFI GOT IP"（拿到地址的标志）
   *    · 静态 IP 方式：模块**只回 "WIFI CONNECTED" + "OK"**，永远不会有
   *      "WIFI GOT IP" —— 死等它必然超时（这就是加了静态 IP 后还报 "join ap" 的原因）。
   *    所以**一次调用同时认两个应答**（"WIFI CONNECTED" 或 "OK"）——
   *    原来写成"拿不到 WIFI CONNECTED 就把 CWJAP 再发一遍"，那会在模块还在关联时硬插一条，
   *    而且两遍各只有 3 s 预算 ⇒ 路由器稍慢就连续报 join ap（2026-10-05 实测踩到）。*/
  sprintf(cmd, "AT+CWJAP=\"%s\",\"%s\"", WIFI_SSID, WIFI_PWD);
  if (esp_cmd_b(cmd, "WIFI CONNECTED", "OK", 20000U, ESP_CMD_BUDGET_LONG_MS) != 0U) {
    strcpy(s_err, "join ap");
    return 4U;
  }
  bsp_delay_ms(300);

  /* ---------- 取本机 IP（等整条应答收完再往下走）---------- */
  if (esp_cmd("AT+CIFSR", "OK", 2500U) != 0U) { strcpy(s_err, "cifsr"); return 4U; }
  {
    char *a = strchr((char *)s_rx, '\"');
    if (a != NULL) {
      char *b = strchr(a + 1, '\"');
      if ((b != NULL) && ((b - a - 1) > 0) && ((b - a - 1) < (int)sizeof(s_ip))) {
        memcpy(s_ip, a + 1, (size_t)(b - a - 1));
        s_ip[b - a - 1] = '\0';
      }
    }
  }

  /* ---------- 清掉残留连接（没有连接时 ESP 回 ERROR，忽略）---------- */
  (void)esp_cmd("AT+CIPCLOSE", "OK", 1500U);

  /* ---------- 连电脑上的 TCP 服务器 ---------- */
  sprintf(cmd, "AT+CIPSTART=\"TCP\",\"%s\",%s", WIFI_SRV_IP, WIFI_SRV_PORT);
  if (esp_cmd_b(cmd, "CONNECT", NULL, 10000U, ESP_CMD_BUDGET_LONG_MS) != 0U) { strcpy(s_err, "tcp conn"); return 5U; }
  bsp_delay_ms(200);

  /* ---------- 进透传 ---------- */
  if (esp_cmd("AT+CIPMODE=1", "OK", 1500U) != 0U) { strcpy(s_err, "cipmode"); return 6U; }
  bsp_delay_ms(200);
  if (esp_cmd("AT+CIPSEND", ">", 3000U) != 0U)    { strcpy(s_err, "cipsend"); return 7U; }

  rx_flush();
  s_lost = 0U;
  strcpy(s_err, "none");

  /* 🔴 2026-10-05 修：**"完整初始化已做过"这个标记，要等到整条流程跑通才置**。
   *
   *  原来的位置在 `AT+CWMODE` 之后 —— 那是完整路的**中间**，后面还有
   *  「写静态 IP → AT+CWJAP 关联 → AT+CIFSR → AT+CIPSTART → CIPMODE → CIPSEND」。
   *  ⇒ 只要**后面任何一步失败**（关联超时 / 电脑没开桥接 / 路由器卡），
   *    标记**已经置上了** ⇒ 下一个 10 秒的重试走**轻量路**。
   *
   *  🔴 2026-10-05 23:0x **更正上面这段的旧理由**：原来这里写的是
   *     "轻量路没有硬复位、也没有 `+++` ⇒ 卡在透传就再也出不来，只能整车断电" ——
   *     **这句是错的**。轻量路（上面的 else 分支）在 `esp_at_test()` 失败时
   *     **也会 `esp_hw_reset()`**，所以"模块卡在透传"两条路都能救，不存在死锁。
   *     挪动这个标记的**真实收益**只是：失败后的每次重试都会**重跑完整初始化**
   *     （`AT+RESTORE` + `AT+CWMODE` + `AT+CIPMUX`），而不是只探一下模块在不在。
   *
   *  现在：**失败就不置位** ⇒ 每 10 秒重来一次**完整路**（含硬复位）。
   *  副作用：失败时会重复跑 `AT+RESTORE`（每次约 4 s）。
   *  ⚠️ 实测 2026-10-05 22:57（DAP 复位后）：连续 6 次失败（5×`join ap` + 1×`cifsr`），
   *     约 3 分钟后自己连上 —— 说明"不用爬过去断电"成立，但**不是立刻**。*/
  s_boot_done = 1U;

  return 0U;
}

/* 🔴 第 0 段：把整条连接流程包进"对话闸门"。
 *   ⚠️ 这条流程**现在仍然是阻塞的**（第 1 段才改成状态机）；
 *      第 0 段只把前提铺好，对用户可见的行为几乎不变。*/
static uint8_t esp_do_connect(void)
{
  uint8_t r;

  s_dialog       = 1U;
  s_dialog_t0    = bsp_millis();
  g_uart6_silent = 1U;      /* ① 日志改走 USART1：对话期间 USART6 上只能是 AT */
  bsp_tx6_drain();

  r = esp_do_connect_inner();

  g_uart6_silent = 0U;      /* 🔴 必须还原，否则日志再也不走 WiFi（网页全哑）*/
  s_dialog       = 0U;
  s_dialog_end   = bsp_millis();
  rx_flush();               /* ② 丢掉尾巴字节（含迟到应答），别让它变成"命令" */

  return r;
}

/* ================================================================ 初始化 */
uint8_t esp_hw_init(uint32_t baud)
{
  GPIO_InitTypeDef g = {0};

  __HAL_RCC_USART6_CLK_ENABLE();

  g.Pin       = ESP_TX_PIN | ESP_RX_PIN;
  g.Mode      = GPIO_MODE_AF_PP;
  g.Pull      = GPIO_PULLUP;
  g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF8_USART6;
  HAL_GPIO_Init(ESP_GPIO_PORT, &g);

  huart6.Instance          = ESP_UART;
  huart6.Init.BaudRate     = baud;
  huart6.Init.WordLength   = UART_WORDLENGTH_8B;
  huart6.Init.StopBits     = UART_STOPBITS_1;
  huart6.Init.Parity       = UART_PARITY_NONE;
  huart6.Init.Mode         = UART_MODE_TX_RX;
  huart6.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
  huart6.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart6) != HAL_OK) return 1U;

  __HAL_UART_ENABLE_IT(&huart6, UART_IT_RXNE);
  __HAL_UART_ENABLE_IT(&huart6, UART_IT_IDLE);

  HAL_NVIC_SetPriority(USART6_IRQn, 6, 0);
  HAL_NVIC_EnableIRQ(USART6_IRQn);

  rx_flush();
  s_state    = ESP_ST_OFFLINE;
  s_retry_at = bsp_millis() + 1500U;
  return 0U;
}

/* TCP 断开时置 1，由 main.c 取走（取走即清零）—— 主循环据此立刻停车。
 * 为什么需要：断开前最后那条 `L`/`R` 是开环占空比，没人清就会一直跑。 */
static uint8_t s_link_lost_evt;

uint8_t esp_take_link_lost(void)
{
  uint8_t v = s_link_lost_evt;
  s_link_lost_evt = 0U;
  return v;
}

/* ================================================================ 主循环任务 */
void esp_task(void)
{
  /* 🔴 兜底（第 0 段）：对话闸门要是有条路径忘了还原，日志就永远走串口、网页全哑。
   *    超过 DIALOG_MAX_MS 还挂着 ⇒ 强制复位并喊一声（正常永远不触发）。*/
  if ((s_dialog != 0U) &&
      ((int32_t)(bsp_millis() - s_dialog_t0) > (int32_t)DIALOG_MAX_MS)) {
    s_dialog       = 0U;
    g_uart6_silent = 0U;
    printf("\r\n[WIFI] 对话标记超时，已强制复位（这是个 bug，请报告）\r\n");
  }

  if (s_state == ESP_ST_ONLINE) {
    if (s_lost) {
      s_state    = ESP_ST_OFFLINE;
      s_retry_at = bsp_millis() + 2000U;
      s_lost     = 0U;
      rx_flush();
      s_link_lost_evt = 1U;
      printf("\r\n[WIFI] TCP 断开，2 s 后重连…\r\n");
    }
    return;
  }

  if ((int32_t)(bsp_millis() - s_retry_at) < 0) return;

  if (esp_do_connect() == 0U) {
    s_state = ESP_ST_ONLINE;
    printf("\r\n================= WiFi OK =================\r\n");
    printf(" 本机 IP : %s\r\n", s_ip);
    printf(" 服务器  : %s:%s\r\n", WIFI_SRV_IP, WIFI_SRV_PORT);
    printf(" 命令    : L<v> R<v> X(急停) T(遥测) ?(帮助)\r\n");
    printf("===========================================\r\n");
  } else {
    s_retry_at = bsp_millis() + WIFI_RETRY_MS;
    printf("[WIFI] 连接失败(%s) %u s 后重试\r\n", s_err, (unsigned)(WIFI_RETRY_MS / 1000U));
  }
}

uint8_t esp_online(void)
{
  return ((s_state == ESP_ST_ONLINE) && (s_lost == 0U)) ? 1U : 0U;
}

/* ================================================================ 取一行命令 */
int esp_get_line(char *out, int maxlen)
{
  uint16_t n = s_rx_len;
  int      got = 0;
  uint8_t  drop;

  if ((out == NULL) || (maxlen < 2)) return 0;

  /* 🔴 对话进行中、或刚结束的"尾巴窗口"：把缓冲吃掉，但**一行都不交出去**。
   *    这一条就是"上次改非堵塞再也连不上"的解药：AT 应答绝不能被当车命令消化掉。*/
  drop = (s_dialog != 0U) ||
         ((s_dialog_end != 0U) &&
          ((int32_t)(bsp_millis() - s_dialog_end) < (int32_t)DIALOG_TAIL_MS));

  while (s_rd < n) {
    char c = (char)s_rx[s_rd++];

    if (c == s_closed[s_cmatch]) {
      s_cmatch++;
      if (s_cmatch >= (uint8_t)(sizeof(s_closed) - 1U)) { s_cmatch = 0U; s_lost = 1U; }
    } else {
      s_cmatch = (c == s_closed[0]) ? 1U : 0U;
    }

    if ((c == '\n') || (c == '\r')) {
      if (s_line_len > 0U) {
        if (drop) {
          s_line_len = 0U;          /* 吃掉这一行（AT 应答 / 尾巴字节 → 绝不交给命令解析器）*/
        } else {
          int i;
          for (i = 0; (i < (int)s_line_len) && (i < (maxlen - 1)); i++) out[i] = s_line[i];
          out[i]     = '\0';
          s_line_len = 0U;
          got        = 1;
          break;
        }
      }
    } else if (s_line_len < (sizeof(s_line) - 1U)) {
      s_line[s_line_len++] = c;
    }
  }

  __disable_irq();
  if (s_rd >= s_rx_len) { s_rx_len = 0U; s_rd = 0U; s_rx[0] = 0; }
  __enable_irq();

  return got;
}

void esp_exit_passthrough(void)
{
  /* 🔴 2026-10-05 修：**严格保证 `+++` 前后的静默窗口**。
   *
   *  为什么以前"时灵时不灵"：USART6 上**既有 AT 指令、也有调试日志**。
   *  而 `+++` 的协议要求"前面 20 ms、后面 20 ms 线上不能有任何别的字节"，
   *  只要恰好有一行日志插进去（比如 `[WIFI] 连接失败…`），模块就把它当普通数据
   *  ⇒ 退不出透传 ⇒ 只能整车断电。
   *
   *  这里的三步：
   *    ① `g_uart6_silent = 1` —— printf 改走 USART1（**不是丢弃**，你照样能在串口看到）
   *    ② `bsp_tx6_drain()`    —— 等 USART6 的发送缓冲**真的排空**
   *    ③ 30 ms 前静默 → 发 `+++` → 等 1000 ms（后静默，官方要求 ≥20 ms，给足）
   *  最后无论成功与否都把开关清 0（放在末尾，不提前返回，避免漏清）。
   *  ⚠️ 期间主循环被 `bsp_delay_ms` 占住（和原来一样）—— 这是有意的：
   *     那 1 秒里**调度器不跑、也不打日志**，正好是我们要的"干净窗口"。*/
  uint8_t prev_silent = g_uart6_silent;   /* 对话闸门可能也置着 1 ⇒ 必须保存/还原 */
  g_uart6_silent = 1U;
  bsp_tx6_drain();

  bsp_delay_ms(30);
  esp_tx("+++");
  bsp_delay_ms(1000);

  g_uart6_silent = prev_silent;   /* 🔴 还原（不是无条件清 0），否则日志再也不走 WiFi */

  s_state    = ESP_ST_OFFLINE;
  s_retry_at = bsp_millis() + 1000U;
  rx_flush();
}

/* ================================================================ 诊断 */
const char *esp_last_error(void) { return s_err; }
const char *esp_local_ip(void)   { return s_ip; }
const char *esp_last_rsp(void)   { return s_last_rsp; }
uint32_t    esp_stat_rx_ovf(void){ return s_ovf_cnt; }
uint32_t    esp_stat_busy(void)  { return s_busy_cnt; }
uint32_t    esp_stat_cmds(void)  { return s_cmd_cnt; }
