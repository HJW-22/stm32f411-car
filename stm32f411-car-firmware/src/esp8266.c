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
#define DIALOG_MAX_MS    60000U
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

void esp_hold_reset(void)
{
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_RESET);
  s_state = ESP_ST_OFFLINE;
  rx_flush();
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

/* ================================================================ 连接状态机（第 1 段：非堵塞）
 *
 * 🔴 2026-10-05 深夜（第 1 段）：把"一串死等的 AT 指令"改成**一张步骤表**。
 *
 *   以前：`esp_do_connect()` 里一条条 `esp_cmd()` 死等，最长把主循环占住 ~15 s
 *         （编码器、速度环、遥测、**串口命令读取**全停）。
 *   现在：`esp_task()` 每 2 ms 被调一次，**每次只做一件事**（看一眼应答 / 看时间到没到），
 *         做完立刻返回 ⇒ 主循环 100 Hz 不掉。
 *
 *   ⚠️ 两个前提由第 0 段的"对话闸门"提供（见上面 `s_dialog` 那一段）：
 *      ① 对话期间日志走 USART1（`g_uart6_silent`）—— 让出 CPU 也不会插进 AT 对话；
 *      ② `esp_get_line()` 闭麦 —— AT 应答不会被命令解析器吃掉。
 *   ⚠️ 原来的 `ESP_CMD_BUDGET_MS`（单指令耗时上限）**作废**：它当初唯一的作用是
 *      "别让一条指令占住主循环太久"；现在不用占，所以直接用每一步自己的超时。
 *   ⚠️ 步骤顺序**逐字照搬**原来的连接流程（`AT` 探测 8 次 / RESTORE 后等 3.5 s /
 *      关联一次认两个应答 / 先写静态 IP 再关联 …）—— 协议一个字节都没改。*/

typedef enum {
  ESK_CMD = 0,   /* 发指令，等 ack / ack2，超时 to_ms；tries 次重发 */
  ESK_RST,       /* 硬复位：RST 拉低 100 ms → 放开 → 等 1500 ms */
  ESK_DELAY,     /* 纯等待 to_ms */
  ESK_PARSEIP,   /* 从当前应答里抠出本机 IP */
  ESK_FINISH     /* 收尾（成功）*/
} esp_kind_t;

typedef enum { ESB_NONE = 0, ESB_CIPSTA, ESB_CWJAP, ESB_CIPSTART } esp_build_t;

typedef struct {
  uint8_t     kind;      /* ESK_* */
  const char *cmd;       /* ESK_CMD：AT 指令字面量（NULL = 用 s_cmd_buf）*/
  const char *ack;       /* 等这个关键字 */
  const char *ack2;      /* 或者这个（NULL = 不看）*/
  uint8_t     build;     /* ESB_*：需要 sprintf 的那几条 */
  uint16_t    to_ms;     /* 单次等待上限；ESK_DELAY 时 = 等待时长 */
  uint16_t    gap_ms;    /* 这步成功后至少等这么久（<50 按 50 算，别把模块逼忙）*/
  uint8_t     tries;     /* ≥1；失败重发（每次重新计时）*/
  const char *err;       /* 失败时：非 NULL ⇒ 用它收场；NULL ⇒ 记下来继续 */
  uint8_t     rc;        /* 收场时的返回值（1..7，和原来一致）*/
  uint8_t     if_failed; /* 1 = 只在"上一次 AT 探测失败"时才执行本步 */
} esp_step_t;

/* 完整路（这次上电还没连上过）= 原 `esp_do_connect_inner` 的 if 分支 */
static const esp_step_t PLAN_FULL[] = {
  {ESK_RST,   NULL, NULL, NULL, ESB_NONE,    0,  50, 1, NULL,      0, 0},
  {ESK_CMD,   "AT", "OK", NULL, ESB_NONE,  600, 250, 8, "no AT",   1, 0},
  {ESK_CMD,   "AT+RESTORE", "ready", NULL, ESB_NONE, 4000, 50, 1, NULL, 0, 0},
  {ESK_DELAY, NULL, NULL, NULL, ESB_NONE, 3500,  50, 1, NULL,      0, 0},
  {ESK_CMD,   "AT", "OK", NULL, ESB_NONE,  600, 250, 8, "no AT2",  1, 0},
  {ESK_CMD,   "AT+CWMODE=1", "OK", NULL, ESB_NONE, 1500, 50, 1, "cwm_mode", 3, 0},
  {ESK_CMD,   "ATE0", "OK", NULL, ESB_NONE, 1000, 50, 1, NULL,     0, 0},
  {ESK_CMD,   "AT+CIPMUX=0", "OK", NULL, ESB_NONE, 1000, 50, 1, NULL, 0, 0},
};

/* 轻量路（这次上电已连上过）：只确认模块在不在；探不到才硬复位一次 */
static const esp_step_t PLAN_LIGHT[] = {
  {ESK_CMD,   "AT", "OK", NULL, ESB_NONE,   600, 250, 8, NULL,     0, 0},
  {ESK_RST,   NULL, NULL, NULL, ESB_NONE,     0,  50, 1, NULL,     0, 1},
  {ESK_CMD,   "AT", "OK", NULL, ESB_NONE,   600, 250, 8, "no AT",  1, 1},
  {ESK_CMD,   "ATE0", "OK", NULL, ESB_NONE, 1000,  50, 1, NULL,    0, 0},
};

/* 两条路共用的尾巴：写静态 IP → 关联 → 取 IP → 连电脑 → 进透传 */
static const esp_step_t PLAN_TAIL[] = {
  {ESK_CMD, NULL, "K", NULL, ESB_CIPSTA, 1500, 200, 1, NULL, 0, 0},
  {ESK_CMD, NULL, "WIFI CONNECTED", "OK", ESB_CWJAP, 10000, 300, 1, "join ap", 4, 0},
  {ESK_CMD, "AT+CIFSR", "OK", NULL, ESB_NONE, 2500, 50, 1, "cifsr", 4, 0},
  {ESK_PARSEIP, NULL, NULL, NULL, ESB_NONE, 0, 50, 1, NULL, 0, 0},
  {ESK_CMD, "AT+CIPCLOSE", "OK", NULL, ESB_NONE, 1500, 50, 1, NULL, 0, 0},
  {ESK_CMD, NULL, "CONNECT", NULL, ESB_CIPSTART, 10000, 200, 1, "tcp conn", 5, 0},
  {ESK_CMD, "AT+CIPMODE=1", "OK", NULL, ESB_NONE, 1500, 200, 1, "cipmode", 6, 0},
  {ESK_CMD, "AT+CIPSEND", ">", NULL, ESB_NONE, 3000, 50, 1, "cipsend", 7, 0},
  {ESK_FINISH, NULL, NULL, NULL, ESB_NONE, 0, 0, 1, NULL, 0, 0},
};

static const esp_step_t *s_head   = NULL;
static uint8_t  s_head_n      = 0U;
static uint8_t  s_total       = 0U;
static uint8_t  s_step        = 0U;
static uint8_t  s_sub         = 0U;   /* 0=起步 1=等应答 2=等 gap 3=RST 已拉低 4=RST 已放开 */
static uint32_t s_deadline    = 0U;
static uint8_t  s_tries_left  = 0U;
static uint8_t  s_attest_failed = 0U;
static uint8_t  s_sm_rc       = 0U;   /* 0 = 成功收场；1..7 = 失败 */
static uint8_t  s_fail_step   = 0U;
static char     s_cmd_buf[96];

static uint8_t sm_is_attest(const esp_step_t *d)
{
  return ((d->kind == ESK_CMD) && (d->cmd != NULL) && (strcmp(d->cmd, "AT") == 0)) ? 1U : 0U;
}

static const esp_step_t *sm_step(uint8_t i)
{
  return (i < s_head_n) ? &s_head[i] : &PLAN_TAIL[i - s_head_n];
}

static void sm_build_cmd(const esp_step_t *d)
{
  switch (d->build) {
    case ESB_CIPSTA:
      sprintf(s_cmd_buf, "AT+CIPSTA=\"%s\",\"%s\",\"%s\"",
              WIFI_STATIC_IP, WIFI_STATIC_GW, WIFI_STATIC_MASK);
      break;
    case ESB_CWJAP:
      sprintf(s_cmd_buf, "AT+CWJAP=\"%s\",\"%s\"", WIFI_SSID, WIFI_PWD);
      break;
    case ESB_CIPSTART:
      sprintf(s_cmd_buf, "AT+CIPSTART=\"TCP\",\"%s\",%s", WIFI_SRV_IP, WIFI_SRV_PORT);
      break;
    default:
      s_cmd_buf[0] = '\0';
      break;
  }
}

static void sm_parse_ip(void)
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

/* 收场（成功/失败都走这里）：关闸门、还原日志、丢尾巴 */
static void sm_finish(uint8_t rc)
{
  if (rc != 0U) s_fail_step = (uint8_t)(s_step + 1U);
  s_sm_rc        = rc;
  g_uart6_silent = 0U;      /* 🔴 必须还原，否则日志再也不走 WiFi（网页全哑）*/
  s_dialog       = 0U;
  s_dialog_end   = bsp_millis();
  rx_flush();               /* 丢掉尾巴字节（含迟到应答），别让它变成"命令" */
  s_head = NULL;
  s_step = 0U;
  s_sub  = 0U;
}

/* 起一轮：选表 + 开闸门（回主循环，之后每次 esp_task 推进一步）*/
static void sm_start(void)
{
  uint8_t full = (s_boot_done == 0U) ? 1U : 0U;

  s_head   = full ? PLAN_FULL : PLAN_LIGHT;
  s_head_n = full ? (uint8_t)(sizeof(PLAN_FULL) / sizeof(PLAN_FULL[0]))
                  : (uint8_t)(sizeof(PLAN_LIGHT) / sizeof(PLAN_LIGHT[0]));
  s_total  = (uint8_t)(s_head_n + (uint8_t)(sizeof(PLAN_TAIL) / sizeof(PLAN_TAIL[0])));
  s_step   = 0U;
  s_sub    = 0U;
  s_tries_left    = 0U;
  s_attest_failed = 0U;
  s_sm_rc         = 0U;
  s_fail_step     = 0U;

  s_dialog       = 1U;      /* ← 对话闸门（第 0 段）：开 */
  s_dialog_t0    = bsp_millis();
  g_uart6_silent = 1U;
  bsp_tx6_drain();
}

static void sm_next(void)
{
  s_step++;
  s_sub = 0U;
  if (s_step >= s_total) sm_finish(0U);   /* 防御：不该走到这 */
}

static void sm_fail(const esp_step_t *d)
{
  if (d->err != NULL) {
    strcpy(s_err, d->err);
    sm_finish((d->rc != 0U) ? d->rc : 1U);
  } else {
    sm_next();     /* 非致命：继续下一步（AT 探测的失败留给"救援步"判断）*/
  }
}

static const char *sm_label(const esp_step_t *d)
{
  if (d->kind == ESK_RST)     return "硬复位";
  if (d->kind == ESK_DELAY)   return "等待";
  if (d->kind == ESK_PARSEIP) return "解析IP";
  if (d->kind == ESK_FINISH)  return "收尾";
  if (d->cmd != NULL)         return d->cmd;
  switch (d->build) {
    case ESB_CIPSTA:   return "AT+CIPSTA";
    case ESB_CWJAP:    return "AT+CWJAP";
    case ESB_CIPSTART: return "AT+CIPSTART";
    default:           return "?";
  }
}

/* 🔴 每次 esp_task() 调一次：只做"一件事"就返回 */
static void esp_sm_tick(void)
{
  const esp_step_t *d;
  uint32_t now = bsp_millis();

  if (s_head == NULL) return;

  /* 跳过"只在 AT 探测失败时才做"的步骤（轻量路的"探不到才硬复位一次"）*/
  while ((s_step < s_total) && (sm_step(s_step)->if_failed != 0U) && (s_attest_failed == 0U)) {
    s_step++;
    s_sub = 0U;
  }
  if (s_step >= s_total) { sm_finish(0U); return; }

  d = sm_step(s_step);

  if (s_sub == 0U) {                       /* ---------- 起步：做这一步的"动作" ---------- */
    /* 让串口能看见重连走到哪一步（对话期间日志走 USART1，不碰 USART6）*/
    printf("[WIFI] 步 %u/%u %s\r\n", (unsigned)(s_step + 1U), (unsigned)s_total, sm_label(d));
    switch (d->kind) {
      case ESK_DELAY:
        s_deadline = now + d->to_ms;
        s_sub = 2U;
        break;

      case ESK_RST:
        HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_RESET);
        s_deadline = now + 100U;
        s_sub = 3U;
        break;

      case ESK_PARSEIP:
        sm_parse_ip();
        sm_next();
        break;

      case ESK_FINISH:
        rx_flush();
        s_lost = 0U;
        strcpy(s_err, "none");
        s_boot_done = 1U;                  /* 只有整条跑通才置位 */
        sm_finish(0U);
        break;

      default:                             /* ESK_CMD */
        if (d->build != ESB_NONE) sm_build_cmd(d);
        rx_flush();
        s_cmd_cnt++;
        esp_tx((d->cmd != NULL) ? d->cmd : s_cmd_buf);
        esp_tx("\r\n");
        s_tries_left = (d->tries > 1U) ? (uint8_t)(d->tries - 1U) : 0U;
        s_deadline   = now + d->to_ms;
        s_sub        = 1U;
        break;
    }
    return;                                /* 每次调用只做一件事 */
  }

  if (s_sub == 3U) {                       /* RST 拉低 100 ms 结束 */
    if ((int32_t)(now - s_deadline) < 0) return;
    HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);
    s_deadline = now + 1500U;              /* 官方 500 ms，实测 1.5 s 更稳 */
    s_sub = 4U;
    return;
  }
  if (s_sub == 4U) {                       /* 硬复位等待结束 */
    if ((int32_t)(now - s_deadline) < 0) return;
    sm_next();
    return;
  }
  if (s_sub == 2U) {                       /* 等 gap / 纯等待 */
    if ((int32_t)(now - s_deadline) < 0) return;
    sm_next();
    return;
  }

  /* ---------- s_sub == 1：等应答 ---------- */
  if (s_rx_len > 0U) {
    const char *p = (const char *)s_rx;

    if ((strstr(p, d->ack) != NULL) ||
        ((d->ack2 != NULL) && (strstr(p, d->ack2) != NULL))) {
      rsp_snapshot();
      if (sm_is_attest(d)) s_attest_failed = 0U;
      s_deadline = now + ((d->gap_ms > 50U) ? d->gap_ms : 50U);   /* 留缝，别把模块逼忙 */
      s_sub = 2U;
      return;
    }
    if (strstr(p, "busy") != NULL) {
      s_busy_cnt++;
      /* 模块还在处理上一条：**不重发**，就再等（超时由下面兜底）*/
    }
    if ((strstr(p, "ERROR") != NULL) || (strstr(p, "FAIL") != NULL)) {
      rsp_snapshot();
      if (sm_is_attest(d)) s_attest_failed = 1U;
      sm_fail(d);
      return;
    }
  }

  if ((int32_t)(now - s_deadline) >= 0) {  /* 超时 */
    rsp_snapshot();
    if (s_tries_left > 0U) {               /* 还有重试次数：下次调用重发 */
      s_tries_left--;
      s_sub = 0U;
      return;
    }
    if (sm_is_attest(d)) s_attest_failed = 1U;
    sm_fail(d);
  }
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
   *    超过 DIALOG_MAX_MS 还挂着 ⇒ 让状态机**有条理地收场** + 强制复位并喊一声。
   *    ⚠️ 60 s：一轮正常最坏 ~20 s，留足余量（宁可慢，也别把闸门在中途强开）。*/
  if ((s_dialog != 0U) &&
      ((int32_t)(bsp_millis() - s_dialog_t0) > (int32_t)DIALOG_MAX_MS)) {
    printf("\r\n[WIFI] 对话标记超时，已强制复位（这是个 bug，请报告）\r\n");
    if (s_head != NULL) {
      sm_finish(1U);                        /* 保住"闸门一定被还原"这个不变量 */
      s_retry_at = bsp_millis() + 1000U;    /* 1 秒后重来一轮 */
    } else {
      s_dialog       = 0U;
      g_uart6_silent = 0U;
    }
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

  if (s_head != NULL) {                    /* 🔴 正在跑一轮：每次调用只推进一小步 */
    esp_sm_tick();
    if (s_head == NULL) {                  /* 刚刚收场（成功或失败）*/
      if (s_sm_rc == 0U) {
        s_state = ESP_ST_ONLINE;
        printf("\r\n================= WiFi OK =================\r\n");
        printf(" 本机 IP : %s\r\n", s_ip);
        printf(" 服务器  : %s:%s\r\n", WIFI_SRV_IP, WIFI_SRV_PORT);
        printf(" 命令    : L<v> R<v> X(急停) T(遥测) ?(帮助)\r\n");
        printf("===========================================\r\n");
      } else {
        s_retry_at = bsp_millis() + WIFI_RETRY_MS;
        printf("[WIFI] 失败在第 %u 步（共 %u 步）\r\n", (unsigned)s_fail_step, (unsigned)s_total);
        printf("[WIFI] 连接失败(%s) %u s 后重试\r\n", s_err, (unsigned)(WIFI_RETRY_MS / 1000U));
      }
    }
    return;
  }

  if ((int32_t)(bsp_millis() - s_retry_at) < 0) return;

  sm_start();                              /* 起一轮；之后每次调用推进一步 */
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

  /* 🔴 对话进行中：**一个字节都不许动**，全部留给状态机看应答。
   *    （2026-10-05 踩过：这里写成"吃掉但不交出去" ⇒ 状态机永远等不到 AT 应答，
   *      每步都超时、一轮拖到 30 s，最后被兜底强开闸门，车开始解析垃圾命令。）*/
  if (s_dialog != 0U) return 0;

  /* 🔴 刚结束的"尾巴窗口"：这时才需要**吃掉**（模块的迟到应答曾漏成车命令）。*/
  drop = ((s_dialog_end != 0U) &&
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
