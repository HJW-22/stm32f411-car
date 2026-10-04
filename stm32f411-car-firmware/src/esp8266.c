/**
 * @file    esp8266.c
 * @brief   ATK-MW8266D (ESP8266) AT 驱动 —— 移植自正点原子官方 atk_mw8266d.c
 *
 *  官方出处：
 *    资料/车架\【正点原子】WIFI模块ATK-ESP8266资料（新资料）\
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
static volatile uint32_t s_ovf_cnt;            /* 软件缓冲满，丢了多少字节 */
static uint16_t          s_rd;
/* 🔴 2026-10-04 加：把"收不到"和"收到了但丢了"分开统计（见 USART6_IRQHandler 的长注释）。
 *   · s_err_cnt   = USART 硬件错误次数（ORE/FE/NE/PE）—— **>0 说明字节到了但被丢了**
 *   · s_rx_total  = 累计收到多少字节 —— **=0 说明 RX 线上真的一个字都没有**
 *   这两个数一分开，"ESP 到底有没有在发"立刻就能判断，不用再去猜。*/
static volatile uint32_t s_err_cnt;
static volatile uint32_t s_rx_total;

/* ================================================================ 状态 */
static volatile uint8_t  s_state = ESP_ST_OFFLINE;
static uint32_t          s_retry_at;
static char              s_ip[20]   = "0.0.0.0";
static char              s_line[96];
static uint8_t           s_line_len;
static uint8_t           s_boot_done;          /* RESTORE/RST 只做一次 */
static uint8_t           s_link_lost_evt;      /* 1 = TCP 刚断，等 main.c 取走（取走即清零）*/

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

  /* 🔴🔴 2026-10-04 补：**必须有这一段**，否则诊断会说谎。
   *
   *   为什么：STM32 的 USART 一旦发生**溢出（ORE）**，硬件会**把 RXNE 清掉**、
   *   并把后面收到的字节**直接丢弃**。而原来这里只判 `RXNE` ⇒
   *     · 溢出时一个字节都读不到 ⇒ `s_ovf_cnt`（只统计"软件缓冲满"）永远是 0
   *     · 于是"模块一个字都没发"和"字节到了但全被硬件丢了"**表现完全一样**
   *   ⇒ 我因此判断不了 ESP 到底是 TX 没数据、还是 MCU 收不了，
   *     白查了大半天。
   *
   *   修法：显式处理 ORE / FE / NE —— **读一次 SR 再读一次 DR** 即可清除，
   *   并把溢出单独计数（`err_cnt`），诊断里分开显示。
   *   ⚠️ 顺序不能反：必须**先读 SR 再读 DR**（先读 DR 会连 ORE 一起清掉，
   *      就再也统计不到了）。*/
  if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) {
    volatile uint32_t t = ESP_UART->DR;      /* 读 DR 清标志 */
    (void)t;
    s_err_cnt++;
    sr = ESP_UART->SR;                        /* 重新取，可能同时有 RXNE */
  }

  if (sr & USART_SR_RXNE) {
    uint8_t b = (uint8_t)(ESP_UART->DR & 0xFF);
    s_rx_total++;                             /* 累计收到多少字节（判断 RX 线活没活）*/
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

/* ================================================================ 错误码
 * 🔴 2026-10-04 加。原来 `s_err` 里是 "join ap" 这种模糊字符串，
 *    出错时只知道"哪一步挂了"，不知道"为什么"。现在给每个失败点一个**编号** + 一句中文。
 *    `E` 命令会打 `err=NN 说明`，串口/网页都能看到。
 */
typedef enum {
  ESP_E_NONE = 0,      /* 没出错 */
  ESP_E_NO_AT,         /* AT 无应答 —— 模块没上电 / 串口接错 / 卡在透传 */
  ESP_E_AT_AFTER_RST,  /* AT+RESTORE 之后 AT 又不应答 */
  ESP_E_CWMODE,        /* AT+CWMODE=1 失败 */
  ESP_E_CWJAP_TIMEOUT, /* 关联 AP 超时（SSID/密码/信号）*/
  ESP_E_CWJAP_ERROR,   /* 关联 AP 被模块拒绝（通常是密码错）*/
  ESP_E_CIFSR,         /* 取不到本机 IP（静态 IP 没生效）*/
  ESP_E_TCP_TIMEOUT,   /* 连 TCP 服务器超时（电脑没开桥接 / IP 不对 / 被隔离）*/
  ESP_E_TCP_ERROR,     /* 连 TCP 被拒（端口没监听 / 被防火墙挡）*/
  ESP_E_CIPMODE,       /* 进透传模式失败 */
  ESP_E_CIPSEND,       /* 进透传最后一步失败 */
  ESP_E_BUSY,          /* 模块连续回 busy（上一条没处理完）*/
} esp_errcode_t;

/* ================================================================ AT 收发（非阻塞状态机）
 * 🔴 2026-10-04 重写。设计要点：
 *
 *   **为什么要改**（实测数据）：`E` 表里 `esp` 环预算 6 ms，**实测 max = 6 653 690 µs（6.65 秒）**；
 *   主循环最长一轮 6.66 秒。机制：老实现是**同步死等** —— 正点原子官方就是这么写的
 *   （`atk_mw8266d.c:78-94`：`while(timeout>0){...delay_ms(1);}`），
 *   而 `esp_task()` 在主循环里，它一卡，**收命令的 `esp_get_line()` 也跟着卡**
 *   ⇒ 驾驶命令延迟 1~2 秒（体感"发糊"）。
 *
 *   **怎么改**：把"发一条 AT、等它的应答"拆成**状态机**，
 *   每次 `esp_cmd_tick()` 只推进一步、**不等待**就返回。
 *   连接流程本身也变成**步骤表**（见下面 `s_steps[]`），一步一次 tick。
 *   ⇒ 任何一次 tick 耗时都在**微秒级**，主循环再也不会被卡住。
 *   ⇒ `AT+CWJAP` 那 20 秒超时照旧保留（路由器关联慢是正常的，**不能调小**，
 *      调小会变成"永远连不上"），只是**这 20 秒里主循环照常转**。
 *
 *   ⚠️ 关掉中断只保护 s_cmd 这几个字段；`s_rx` 由 USART6 中断单独维护，不冲突。
 */
typedef enum { CMD_IDLE = 0, CMD_WAIT } cmd_state_t;

#define ESP_ACK_MAX 3

static struct {
  cmd_state_t st;
  char        cmd[72];                    /* 要发的 AT 指令 */
  char        ack[ESP_ACK_MAX][20];       /* 等待的应答关键字（按序尝试，可只填第 1 个）*/
  uint8_t     n_ack;
  uint8_t     ack_i;                      /* 当前在等第几个关键字 */
  uint16_t    to_ms;                      /* 本条指令超时 */
  uint32_t    t0;                         /* 发出/换关键字时刻 */
  uint8_t     toler_err;                  /* 1 = 收到 ERROR 也当成功继续 */
  uint8_t     tries;                      /* 已发次数（含 busy 重发）*/
} s_cmd;

static volatile uint8_t  s_step;          /* 连接流程走到第几步（下标 s_steps[]）*/
static volatile uint8_t  s_connecting;    /* 1 = 正在连接（esp_task 用它决定让不让位）*/
static volatile uint8_t  s_errcode;       /* esp_errcode_t */

#define ESP_CMD_MAX_TRIES  5U             /* busy 最多重发几次 */
#define ESP_CMD_GAP_MS     50U            /* 指令之间的缝隙 */

static const char *esp_errcode_str(uint8_t c)
{
  switch (c) {
    case ESP_E_NONE:          return "none";
    case ESP_E_NO_AT:         return "AT 无应答(模块没上电/卡在透传?)";
    case ESP_E_AT_AFTER_RST:  return "RESTORE 之后 AT 又不应答";
    case ESP_E_CWMODE:        return "CWMODE 失败";
    case ESP_E_CWJAP_TIMEOUT: return "关联 AP 超时(SSID/密码/信号)";
    case ESP_E_CWJAP_ERROR:   return "关联 AP 被拒(密码错?)";
    case ESP_E_CIFSR:         return "取不到本机 IP";
    case ESP_E_TCP_TIMEOUT:   return "连 TCP 超时(桥接没开? IP 变了? 被隔离?)";
    case ESP_E_TCP_ERROR:     return "连 TCP 被拒(端口没监听?)";
    case ESP_E_CIPMODE:       return "CIPMODE 失败";
    case ESP_E_CIPSEND:       return "CIPSEND 失败";
    case ESP_E_BUSY:          return "模块连续 busy";
    default:                  return "?";
  }
}

/* 🔴 说明：这里**故意没有**"一次匹配多个关键字"的 helper。
 *    `esp_cmd_tick()` 里的做法是"按 ack_i 只等**一个**关键字，超时了再换下一个"
 *    —— 因为 `AT+CWJAP` 的语义是"先等 WIFI CONNECTED（关联成功的直接证据），
 *      等不到再退一步等 OK"，这正是原来两条 `esp_cmd` 调用的行为。
 *    一开始写了个 `text_has_any()` 想一次匹配多个，**那是错的**（会改变语义），
 *    编译器 `defined but not used` 警告正好把它揪出来 —— 已删。*/

/* 发起一条 AT 指令（不等待）。n_ack 个关键字按序尝试，ack[0] 超时才试 ack[1]。*/
static void esp_cmd_start(const char *cmd, const char *a1, const char *a2, uint32_t to_ms)
{
  __disable_irq();
  s_cmd.cmd[0] = '\0';
  {
    uint8_t i = 0U;
    while ((cmd[i] != '\0') && (i < (sizeof(s_cmd.cmd) - 1U))) { s_cmd.cmd[i] = cmd[i]; i++; }
    s_cmd.cmd[i] = '\0';
  }
  s_cmd.n_ack = 0U;
  if ((a1 != NULL) && (a1[0] != '\0')) {
    strncpy(s_cmd.ack[0], a1, sizeof(s_cmd.ack[0]) - 1U);
    s_cmd.ack[0][sizeof(s_cmd.ack[0]) - 1U] = '\0';
    s_cmd.n_ack = 1U;
  }
  if ((a2 != NULL) && (a2[0] != '\0')) {
    strncpy(s_cmd.ack[1], a2, sizeof(s_cmd.ack[1]) - 1U);
    s_cmd.ack[1][sizeof(s_cmd.ack[1]) - 1U] = '\0';
    s_cmd.n_ack = 2U;
  }
  s_cmd.ack_i   = 0U;
  s_cmd.to_ms   = (uint16_t)((to_ms > 65000U) ? 65000U : to_ms);
  s_cmd.tries   = 0U;
  s_cmd.st      = CMD_WAIT;
  __enable_irq();

  rx_flush();
  esp_tx(s_cmd.cmd);
  esp_tx("\r\n");
  s_cmd.t0 = bsp_millis();
  s_cmd.tries = 1U;
  s_cmd_cnt++;
}

/* 推进状态机。返回：
 *   0 = 还在进行中（**不阻塞**，调用者立刻返回干别的事）
 *   1 = 成功（命中了某个应答关键字）
 *  -1 = 失败（超时 / ERROR / 连续 busy）
 *
 * 失败原因写进 s_errcode：0=超时  1=模块回 ERROR/FAIL  2=连续 busy
 * （调用方把它映射成 ESP_E_* —— 因为"为什么失败"要看是**哪一步**）*/
static int8_t esp_cmd_tick(void)
{
  const char *p;

  if (s_cmd.st != CMD_WAIT) return 0;      /* 没有进行中的指令 */

  if (s_rx_len > 0U) {
    p = (const char *)s_rx;

    /* 命中任一应答关键字（按 ack_i 指定的那个）*/
    if ((s_cmd.n_ack > 0U) && (strstr(p, s_cmd.ack[s_cmd.ack_i]) != NULL)) {
      rsp_snapshot();
      s_cmd.st = CMD_IDLE;
      return 1;
    }

    /* 模块还在处理上一条 */
    if (strstr(p, "busy") != NULL) {
      s_busy_cnt++;
      rsp_snapshot();
      if (s_cmd.tries < ESP_CMD_MAX_TRIES) {
        s_cmd.tries++;
        rx_flush();
        esp_tx(s_cmd.cmd);
        esp_tx("\r\n");
        s_cmd.t0 = bsp_millis();
        return 0;                          /* 继续等，但**不 delay** */
      }
      s_cmd.st = CMD_IDLE;
      s_errcode = ESP_E_BUSY;
      return -1;
    }

    /* 模块明确报错 */
    if ((strstr(p, "ERROR") != NULL) || (strstr(p, "FAIL") != NULL)) {
      rsp_snapshot();
      /* 🔴 这一步允许失败就继续（例：`AT+CIPSTA` 老固件不支持，回 ERROR 也算过）。
       *    判断依据是**发起这条指令时**设的 `toler_err`（`esp_step_begin` 里设的），
       *    不能看 `s_errcode`（那时候它还没被赋值）。
       *    ⚠️ 2026-10-04：第一版我写成看 `s_errcode`，是错的；而且当时写了个
       *       `text_has_any()` 却没调用 —— 编译器"defined but not used"警告把它揪出来了。*/
      if (s_cmd.toler_err) {
        s_cmd.st = CMD_IDLE;
        return 1;
      }
      s_cmd.st = CMD_IDLE;
      return -1;                           /* 原因由调用方判断是哪一步 */
    }
  }

  /* 超时：还有备选关键字就换一个再等（例：CWJAP 先等 WIFI CONNECTED，再等 OK）*/
  if ((bsp_millis() - s_cmd.t0) >= s_cmd.to_ms) {
    if ((s_cmd.ack_i + 1U) < s_cmd.n_ack) {
      s_cmd.ack_i++;
      s_cmd.t0 = bsp_millis();
      return 0;
    }
    rsp_snapshot();
    s_cmd.st = CMD_IDLE;
    return -1;
  }

  return 0;
}

/* 说明：这里**不放** `esp_cmd_running()` 之类的查询函数 ——
 *   外部只需要知道"连接流程在不在跑"，那个是 `esp_connecting()`。
 *   （2026-10-04：先写了个没人用的查询函数，被 `defined but not used` 警告揪出来，已删。）*/
static uint8_t esp_errcode_get(void) { return s_errcode; }
const char *esp_err_text(void)    { return esp_errcode_str(s_errcode); }
uint8_t     esp_error_code(void)  { return esp_errcode_get(); }

/* ================================================================ 硬件复位（**必须带延时**）
 * 🔴🔴 2026-10-04 严重踩坑 —— 这是"车连不上"的真正根因：
 *
 *   原版（正点原子 `atk_mw8266d.c`）是**阻塞**写法，但它有延时：
 *       RST = 低 → delay_ms(100) → RST = 高 → delay_ms(1500)
 *   我改成非阻塞状态机时，**把两个延时弄丢了**：
 *       esp_hw_reset_start();   // RST 拉低
 *       esp_hw_reset_finish();  // RST 拉高   ← 紧挨着，相距约 **1 微秒**
 *   ⇒ 复位脉冲只有 1 µs ⇒ **模块根本没复位**。
 *   ⇒ 现象：模块一旦卡在**透传模式**，AT 指令被当 TCP 数据吞掉 ⇒
 *      `最后原始应答 = []`（0 字节）、`err=AT 无应答` ⇒ **永远连不上**，
 *      而且 `W 2`（+++ 退出透传）/ `W 3`（钉复位脚）都救不回来
 *      —— 因为固件自己**从来没有真的复位过模块**。
 *   ⇒ 只有**整车断电**才行（那才是真复位）。
 *
 * ⚠️ 更坑的是：我为了"回退测试"执行过一次 `git checkout -- src/esp8266.c`，
 *    而当时的修复**只在工作区、还没提交** ⇒ **被一起冲掉**，
 *    之后补回了别的改动、**唯独忘了这一处** ⇒ 又白查了几个小时。
 *    ⇒ 教训：**没提交的修复，一次 checkout 就没了。改完就该提交。**
 *
 * 现在用 **bsp_millis() 时间戳**补回这两个延时，仍然不阻塞主循环：
 *      RST 拉低 → 等 100 ms → 拉高 → 等 1500 ms → 才开始发 AT
 * ⚠️ 这两个数字**别改小**：1500 ms 是实测值（官方给 500 ms 不够）。
 */
static uint32_t s_rst_t0;
static uint8_t  s_rst_phase;      /* 1 = RST 已拉低，在等 100 ms；2 = 已拉高，在等启动 */

/* 第一步：拉低 RST 并开始计时（**不阻塞**）*/
static void esp_hw_reset_start(void)
{
  HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_RESET);
  s_rst_t0    = bsp_millis();
  s_rst_phase = 1U;
}

/* 复位期间由 esp_task() 每拍调用。返回 1 = 还在复位（别发 AT），0 = 复位做完 */
static uint8_t esp_hw_reset_poll(void)
{
  if (s_rst_phase == 1U) {
    if ((bsp_millis() - s_rst_t0) < 100U) return 1U;      /* ① RST 保持低 100 ms */
    HAL_GPIO_WritePin(ESP_GPIO_PORT, ESP_RST_PIN, GPIO_PIN_SET);
    s_rst_t0    = bsp_millis();
    s_rst_phase = 2U;
    return 1U;
  }
  if (s_rst_phase == 2U) {
    if ((bsp_millis() - s_rst_t0) < 1500U) return 1U;     /* ② 放开后等它启动 1500 ms */
    s_rst_phase = 0U;
    rx_flush();                       /* 丢掉启动期间的噪声，别污染第一条 AT 的判据 */
    return 0U;
  }
  return 0U;
}

/* ================================================================ AT 回显过滤
 * 🔴 2026-10-04 加。干什么：把"AT 指令的应答/回显"从**用户命令流**里摘出去。
 *    为什么需要：USART6 双向复用（AT 应答 + 透传数据），而 `esp_get_line()`
 *    原来不分来源，把每一行都当命令 ⇒ 网页命令历史里每 ~10 秒蹦一行 `AT`。
 *
 *  ⚠️ 故意**保守** —— 只过滤"一定是 AT 应答、且用户不可能需要"的那些行。
 *     例如不过滤 `OK`（固件的 `?` 帮助里有 `O K` 这类命令，`OK` 也可能是别的回显），
 *     但 `AT` / `WIFI CONNECTED` / `busy p...` 这些**只可能是模块说的**，安全。
 *
 *  ⚠️ 透传建立之后**必须不过滤** —— 那时每一行都是真的 TCP 数据（用户命令）。*/
static uint8_t s_passthrough;          /* 1 = 已进透传（由连接流程最后一步置位）*/

static uint8_t esp_looks_like_at(const char *s)
{
  static const char *const k_at_lines[] = {
    "AT",                /* 回显 —— 用户实测撞到的那个 */
    "WIFI CONNECTED",
    "WIFI DISCONNECT",
    "WIFI GOT IP",
    "SEND OK",
    "busy ",
    "no ip",
  };
  uint8_t i;
  if ((s == NULL) || (s[0] == '\0')) return 0U;
  for (i = 0U; i < (uint8_t)(sizeof(k_at_lines) / sizeof(k_at_lines[0])); i++) {
    if (strcmp(s, k_at_lines[i]) == 0) return 1U;
  }
  /* `AT+...` 开头的也算（回显长指令时）*/
  if ((s[0] == 'A') && (s[1] == 'T') && (s[2] == '+')) return 1U;
  return 0U;
}

/* ================================================================ 连接流程（步骤表 + 非阻塞）
 * 🔴 2026-10-04 重写：原来是**照抄正点原子官方**的同步写法（`atk_mw8266d.c`），
 *    一路 `esp_cmd()` 阻塞等应答，最坏 `AT+CWJAP` 20 s + `RESTORE` 4 s + `CIPSTART` 10 s
 *    ⇒ 实测主循环被卡 **6.65 秒**（`E` 表 esp 环 max=6653690 µs）。
 *
 *    现在改成**步骤表**：每一步 = 一条 AT 指令 + 期望应答 + 超时 + 失败错误码。
 *    `esp_task()` 每次进来只推进一步（`esp_cmd_tick()`），**任何一步都不等待**。
 *
 *    ⇒ AT 指令、顺序、超时值**全部与原来一致**（这些是实测调出来的，不能动）；
 *      唯一变化的是"等待"从"死等"变成"每次主循环查一下"。
 *    ⇒ `AT+CWJAP` 那 20 秒照旧存在，但**这 20 秒里主循环照常跑**：遥测、命令、
 *      编码器、心跳灯都不受影响。
 */
typedef struct {
  const char *cmd;        /* AT 指令原文 */
  const char *ack1;       /* 期望应答关键字；NULL = 不等应答 */
  const char *ack2;       /* 备选关键字（ack1 超时才试它）；NULL = 没有 */
  uint16_t    to_ms;      /* 超时 */
  uint8_t     toler_err;  /* 1 = 模块回 ERROR 也算过（如 CIPSTA 老固件不支持）*/
  uint16_t    delay_ms;   /* 这一步通过后额外等的毫秒数（模块启动/收尾需要）*/
  uint8_t     err;        /* 失败时记这个错误码（esp_errcode_t）*/
} esp_step_t;

/* ⚠️ 顺序和超时值都别乱动 —— 见上面注释，以及 wifi_config.h 里
 *    "静态 IP 必须在 CWJAP 之前"那条（2026-10-02 实测踩出来的）。*/
static const esp_step_t s_steps[] = {
  /* ---- 首次上电才做的完整初始化（s_boot_done==0 时从第 1 步开始）---- */
  { "AT+RESTORE", "ready", NULL, 4000U, 0U, 1000U, ESP_E_AT_AFTER_RST }, /* 1 RESTORE + 等模块起来 */
  { "AT",         "OK",    NULL,  600U, 0U,    0U, ESP_E_AT_AFTER_RST }, /* 2 复位后确认 AT 通 */
  { "AT+CWMODE=1","OK",    NULL, 1500U, 0U,    0U, ESP_E_CWMODE       }, /* 3 Station 模式 */
  { "ATE0",       "OK",    NULL, 1000U, 0U,    0U, ESP_E_NONE         }, /* 4 关回显 */
  { "AT+CIPMUX=0","OK",    NULL, 1000U, 0U,    0U, ESP_E_NONE         }, /* 5 单连接 */
  /* ---- 每次连接都要走的 ---- */
  { "AT",         "OK",    NULL,  600U, 0U,    0U, ESP_E_NO_AT        }, /* 6 轻量探测 */
  { "ATE0",       "OK",    NULL, 1000U, 0U,    0U, ESP_E_NONE         }, /* 7 关回显 */
  { "AT+CIPSTA=*","K",     NULL, 1500U, 1U,  200U, ESP_E_NONE         }, /* 8 静态 IP（运行时填）*/
  { "AT+CWJAP=*", "WIFI CONNECTED", "OK", 20000U, 0U, 300U, ESP_E_CWJAP_TIMEOUT }, /* 9 关联 AP */
  { "AT+CIFSR",   "OK",    NULL, 2500U, 0U,    0U, ESP_E_CIFSR        }, /* 10 取本机 IP */
  { "AT+CIPCLOSE","OK",    NULL, 1500U, 1U,    0U, ESP_E_NONE         }, /* 11 清残留连接 */
  { "AT+CIPSTART=*","CONNECT", NULL, 10000U, 0U, 200U, ESP_E_TCP_TIMEOUT }, /* 12 连 TCP 服务器 */
  { "AT+CIPMODE=1","OK",   NULL, 1500U, 0U,  200U, ESP_E_CIPMODE      }, /* 13 透传模式 */
  { "AT+CIPSEND", ">",     NULL, 3000U, 0U,    0U, ESP_E_CIPSEND      }, /* 14 进透传 */
};
#define ESP_STEP_RESTORE  0U          /* 首次路径的起点（AT+RESTORE）*/
#define ESP_STEP_LIGHT    5U          /* 轻量路径的起点（只探测 AT）*/
#define ESP_STEP_CIPSTA   7U
#define ESP_STEP_CWJAP    8U
#define ESP_STEP_CIFSR   10U
#define ESP_STEP_CIPSTART 11U
#define ESP_STEP_N       ((uint8_t)(sizeof(s_steps) / sizeof(s_steps[0])))

static uint32_t s_step_t0;             /* 本步开始时刻（含 delay_ms）*/
static uint8_t  s_step_delay;          /* 1 = 本步通过后正在等 delay_ms */
static char     s_cmd_buf[96];         /* 运行时拼出来的指令（CIPSTA / CWJAP / CIPSTART）*/

const char *esp_step_name(uint8_t i)   /* 给 `E` 命令显示"卡在哪一步" */
{
  return (i < ESP_STEP_N) ? s_steps[i].cmd : "?";
}
uint8_t esp_step_index(void) { return s_step; }

/* 开始一步：需要运行时参数的几条在这里拼 */
static void esp_step_begin(uint8_t i)
{
  const esp_step_t *st = &s_steps[i];
  s_step = i;
  s_errcode = ESP_E_NONE;
  s_step_delay = 0U;

  if (i == ESP_STEP_CIPSTA) {
    sprintf(s_cmd_buf, "AT+CIPSTA=\"%s\",\"%s\",\"%s\"",
            WIFI_STATIC_IP, WIFI_STATIC_GW, WIFI_STATIC_MASK);
    s_cmd.toler_err = 1U;
    esp_cmd_start(s_cmd_buf, "K", NULL, st->to_ms);
    return;
  }
  if (i == ESP_STEP_CWJAP) {
    sprintf(s_cmd_buf, "AT+CWJAP=\"%s\",\"%s\"", WIFI_SSID, WIFI_PWD);
    esp_cmd_start(s_cmd_buf, st->ack1, st->ack2, st->to_ms);
    return;
  }
  if (i == ESP_STEP_CIPSTART) {
    sprintf(s_cmd_buf, "AT+CIPSTART=\"TCP\",\"%s\",%s", WIFI_SRV_IP, WIFI_SRV_PORT);
    esp_cmd_start(s_cmd_buf, st->ack1, NULL, st->to_ms);
    return;
  }
  s_cmd.toler_err = st->toler_err;
  esp_cmd_start(st->cmd, st->ack1, st->ack2, st->to_ms);
}

/* 从本机 IP 应答里抠出地址（"..." 之间的第一段）*/
static void esp_parse_ip(void)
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

/* 连接状态机推进。返回：1 = 刚连上（可以报 WiFi OK）；0 = 还在进行；-1 = 失败该重试了 */
static int8_t esp_conn_tick(void)
{
  const esp_step_t *st;
  int8_t r;

  /* --- 🔴 0：正在硬件复位模块（只有首次上电走这里）-------------------
   *     这一段是 2026-10-04 补回来的。原版阻塞写法里是
   *     `RST低 + delay(100) + RST高 + delay(1500)`，
   *     我改状态机时把两个延时不慎丢掉 ⇒ 脉冲只剩 1 µs ⇒ 模块不复位 ⇒
   *     卡在透传、AT 永远无应答、**车整个连不上，只有断电才能救**。
   *     ⚠️ 这一段**必须**存在，删了就会重现那个 bug。*/
  if (s_rst_phase != 0U) {
    if (esp_hw_reset_poll() != 0U) return 0;      /* 还在复位，下一拍再来 */

    /* 🔴🔴 2026-10-04 **关键修复** —— 这一刻是"启动噪声刚结束"的时间点，
     *    必须把接收缓冲清干净，否则第一条真实应答会被噪声挤掉。
     *
     *    实测证据（新诊断）：`收到字节=1104  硬件错误=451(ORE/FE/NE)`
     *    而 `最后原始应答 = []`：
     *      · 1104 > 0    ⇒ **模块在发数据、TX 线是好的、MCU 也收得到**
     *      · 451 帧错误  ⇒ 那批字节的波特率与固件不同 —— ESP8266 复位后
     *                      bootloader 先按 **74880 bps** 吐启动信息，
     *                      所以帧错误是**启动噪声的正常特征**，不是故障
     *      · 应答为空    ⇒ `s_rx` 只有 1023 字节，**被启动噪声填满之后，
     *                      真正的 `OK` 再也挤不进去** ⇒ 固件永远看不到应答
     *
     *    ⇒ 原来的代码只在 `esp_cmd_start()` 里清一次，而那是在**发指令时**；
     *      启动噪声却在**复位后的 100+1500 ms 等待期**里涌进来，正好落在
     *      "清完 → 发指令"之间 ⇒ 第一枪就打在噪声里。
     *    ⇒ 这里（复位刚做完、还没发任何指令）清一次，时间点刚好。*/
    rx_flush();

    s_boot_done = 1U;
    esp_step_begin(ESP_STEP_RESTORE);             /* 复位做完，从头走完整初始化 */
    return 0;
  }

  if (s_step >= ESP_STEP_N) return -1;         /* 不该发生 */

  /* --- 上一步通过后要求等一会儿（RESTORE / CWJAP / CIPSTART 后面）--- */
  if (s_step_delay) {
    if ((bsp_millis() - s_step_t0) < s_steps[s_step].delay_ms) return 0;
    s_step_delay = 0U;
    if ((s_step + 1U) >= ESP_STEP_N) {         /* 最后一步的收尾 = 连上了 */
      rx_flush();
      s_lost = 0U;
      s_errcode = ESP_E_NONE;
      s_connecting = 0U;
      s_passthrough = 1U;                      /* 🔴 已进透传：此后不再过滤任何行 */
      return 1;
    }
    esp_step_begin((uint8_t)(s_step + 1U));
    return 0;
  }

  /* --- 推进当前指令 --- */
  r = esp_cmd_tick();
  if (r == 0) return 0;                        /* 还在等（**不阻塞**）*/

  st = &s_steps[s_step];
  if (r < 0) {
    /* 指令失败。错误码取"这一步指定的" —— 因为"为什么失败"要看是哪一步。
     * 例外：模块连续 busy 时保留 ESP_E_BUSY（那是模块层面的事）。*/
    s_errcode = (s_errcode == ESP_E_BUSY) ? ESP_E_BUSY : st->err;
    s_connecting = 0U;
    return -1;
  }

  /* --- 成功 --- */
  if (s_step == ESP_STEP_CIFSR) esp_parse_ip();
  s_step_delay = 1U;
  s_step_t0 = bsp_millis();
  return 0;
}

/* 启动一次连接（不阻塞，真正的推进在 esp_conn_tick()）*/
static void esp_conn_start(void)
{
  s_connecting = 1U;
  s_errcode = ESP_E_NONE;
  if (s_boot_done == 0U) {
    /* 🔴 首次上电：**必须真的复位模块**（见上面 esp_hw_reset_start 的长注释）。
     *    复位由 esp_task() 分两段推进（拉低 100 ms → 放开等 1500 ms），
     *    所以这里只"启动复位"，**AT+RESTORE 要等复位做完才开始发**。*/
    esp_hw_reset_start();
    s_step   = 0U;                    /* 复位中：s_step=0 表示"还没开始发指令" */
    s_cmd.st = CMD_IDLE;
  } else {
    esp_step_begin(ESP_STEP_LIGHT);
  }
}

/* 连接是否正在进行（esp_task 用它决定"让位"，不再同步阻塞）*/
uint8_t esp_connecting(void) { return s_connecting; }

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

/* ================================================================ 主循环任务 */
void esp_task(void)
{
  if (s_state == ESP_ST_ONLINE) {
    if (s_lost) {
      s_state    = ESP_ST_OFFLINE;
      s_retry_at = bsp_millis() + 2000U;
      s_lost     = 0U;
      s_passthrough = 0U;   /* 🔴 退出透传：AT 应答又要开始过滤了 */
      rx_flush();
      /* 🔴 置"链路刚断"事件 —— main.c 会据此**把电机停掉**。
       *    为什么必须停：断链前最后一条 L/R 是**开环**写死的占空比，
       *    没有任何东西会去清它 ⇒ 车会以那个占空比一直跑下去。
       *    （2026-10-04 实测踩到：车原地保持 L=+0.60 R=-0.60 直到撞停。）*/
      s_link_lost_evt = 1U;
      printf("\r\n[WIFI] TCP 断开，2 s 后重连…\r\n");
    }
    return;
  }

  /* --- 正在连接：**每次只推进一步，立刻返回**（不阻塞主循环）--- */
  if (s_connecting) {
    int8_t r = esp_conn_tick();
    if (r > 0) {
      s_state = ESP_ST_ONLINE;
      printf("\r\n================= WiFi OK =================\r\n");
      printf(" 本机 IP : %s\r\n", s_ip);
      printf(" 服务器  : %s:%s\r\n", WIFI_SRV_IP, WIFI_SRV_PORT);
      printf(" 命令    : L<v> R<v> X(急停) T(遥测) ?(帮助)\r\n");
      printf("===========================================\r\n");
    } else if (r < 0) {
      s_connecting = 0U;
      s_retry_at   = bsp_millis() + WIFI_RETRY_MS;
      /* 🔴 报错要带**错误码 + 卡在哪一步 + 那句中文说明** —— 三条一起看才好定位。
       *    （2026-10-04 用户原话："把错误的状态码添加一下，我都不知道哪里出错"。）*/
      printf("[WIFI] 连接失败 err=%u 卡在 %s —— %s（%u s 后重试）\r\n",
             (unsigned)s_errcode, esp_step_name(s_step), esp_errcode_str(s_errcode),
             (unsigned)(WIFI_RETRY_MS / 1000U));
    }
    return;
  }

  if ((int32_t)(bsp_millis() - s_retry_at) < 0) return;

  /* --- 到点了：**只启动**连接状态机，真正的推进在上面那段 --- */
  printf("[WIFI] 开始连接…\r\n");
  esp_conn_start();
}

uint8_t esp_online(void)
{
  return ((s_state == ESP_ST_ONLINE) && (s_lost == 0U)) ? 1U : 0U;
}

/* 取走"TCP 刚断"事件（取走即清零）。
 * 用途：main.c 的链路守护靠它把电机停掉 —— 见 esp_task() 里的注释。*/
uint8_t esp_take_link_lost(void)
{
  uint8_t v = s_link_lost_evt;
  s_link_lost_evt = 0U;
  return v;
}

/* ================================================================ 取一行命令 */
int esp_get_line(char *out, int maxlen)
{
  uint16_t n = s_rx_len;
  int      got = 0;

  if ((out == NULL) || (maxlen < 2)) return 0;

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
        int i;
        for (i = 0; (i < (int)s_line_len) && (i < (maxlen - 1)); i++) out[i] = s_line[i];
        out[i]     = '\0';
        s_line_len = 0U;

        /* 🔴🔴 2026-10-04 加：**过滤掉 AT 应答回显**。
         *
         *  现象（用户实测）：网页命令历史里每隔 ~10 秒蹦出一行诡异的 `AT`：
         *      [14:47:10] AT     [14:47:21] AT     [14:47:31] AT   …（10.6 s 一次）
         *
         *  根因：USART6 是**双向复用**的 —— 既走 AT 指令/应答，进了透传又走 TCP 数据。
         *  我们发 `AT`（模块探测/`AT+CWJAP` 等）时，模块会把命令行**回显**回来
         *  （或 `ATE0` 之前的残留回显），这些字节落在同一个 `s_rx` 里，
         *  而 `esp_get_line()` 不区分来源，**把每一行都当"用户命令"交给 `cmd_handle()`**
         *  ⇒ 就冒出一堆 `AT`。
         *
         *  修法：凡是**本状态机正在等/刚发过**的 AT 指令名、以及 AT 应答里的固定行，
         *        一律不当作命令。判据来自 `s_steps[]` —— 因为每条指令长什么样，
         *        状态机自己最清楚。
         *
         *  ⚠️ 只在"没进透传"时过滤（透传之后的每一行都是真正的命令，
         *     哪怕用户真敲了 `AT` 也不该被吞）。*/
        if (!s_passthrough && esp_looks_like_at(out)) {
          got = 0;
          continue;
        }

        got = 1;
        break;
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
  bsp_delay_ms(30);
  esp_tx("+++");
  bsp_delay_ms(1000);
  s_state    = ESP_ST_OFFLINE;
  s_retry_at = bsp_millis() + 1000U;
  rx_flush();
}

/* ================================================================ 诊断 */
const char *esp_last_error(void) { return esp_errcode_str(s_errcode); }
const char *esp_local_ip(void)   { return s_ip; }
const char *esp_last_rsp(void)   { return s_last_rsp; }
uint32_t    esp_stat_rx_ovf(void){ return s_ovf_cnt; }
uint32_t    esp_stat_err(void)   { return s_err_cnt; }    /* USART 硬件错误（ORE/FE/NE/PE）*/
uint32_t    esp_stat_rx_total(void) { return s_rx_total; } /* 累计收到的字节数 */

/* 🔴 2026-10-04 加：**把接收缓冲的原始字节 dump 出来**，并支持清零。
 *
 *   为什么需要：`收到字节=1104` 只说明"RX 线上有数据"，但**不知道是什么**。
 *   是启动噪声？是 `OK`？是别的波特率的垃圾？—— 只有把原始字节看一眼才能定。
 *   没有它就只能猜（我已经猜了太久）。
 *
 *   `E R` = 清零缓冲和计数 ⇒ 然后保持安静 10 秒，再看一次 dump，
 *   就能知道"这 10 秒里模块自己发了什么"，完全排除发指令带来的干扰。*/
void esp_dump_rx(char *out, int maxlen)
{
  int i, n;
  uint16_t len = s_rx_len;
  if ((out == NULL) || (maxlen < 8)) return;
  if (len > (uint16_t)(maxlen / 3)) len = (uint16_t)(maxlen / 3);
  n = 0;
  for (i = 0; i < (int)len; i++) {
    n += snprintf(out + n, (size_t)(maxlen - n), "%02X ", (unsigned)s_rx[i]);
    if (n >= (maxlen - 4)) break;
  }
  out[n] = '\0';
}

void esp_reset_diag(void)
{
  s_err_cnt  = 0U;
  s_rx_total = 0U;
  s_ovf_cnt  = 0U;
  s_cmd_cnt  = 0U;
  s_busy_cnt = 0U;
  rx_flush();
  s_last_rsp[0] = '\0';
}
uint32_t    esp_stat_busy(void)  { return s_busy_cnt; }
uint32_t    esp_stat_cmds(void)  { return s_cmd_cnt; }
