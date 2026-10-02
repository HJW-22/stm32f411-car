/**
 * @file    heartbeat.c
 * @brief   PC13 心跳灯 —— SysTick 中断里的非阻塞节奏发生器（见 heartbeat.h）
 */
#include "heartbeat.h"
#include "board.h"

/* ---------------------------------------------------------------- 输出宏
 * 不用 HAL_GPIO_*，直接写 BSRR：一次写操作、无读改写，中断里最省。
 * PC13 是低电平点亮，所以"亮"= 把对应位写进 BSRR 的高 16 位。
 */
#define HB_LED_ON()   (LED_PORT->BSRR = (uint32_t)LED_PIN << 16U)
#define HB_LED_OFF()  (LED_PORT->BSRR = (uint32_t)LED_PIN)

/* ---------------------------------------------------------------- 节奏表 */
typedef struct { uint16_t off_ms; uint16_t on_ms; } hb_step_t;

static const hb_step_t s_ramp_normal[]     = { { 500, 500 } };
static const hb_step_t s_ramp_connecting[] = { { 100, 100 } };
/* 三短一长 */
static const hb_step_t s_ramp_offline[]    = { {  50,  50 }, {  50,  50 }, {  50,  50 }, { 900,  500 } };
/* 三短一长（长音更长，一眼能跟 OFFLINE 区分）*/
static const hb_step_t s_ramp_giveup[]     = { {  50,  50 }, {  50,  50 }, {  50,  50 }, { 900, 1200 } };

typedef struct { const hb_step_t *ramp; uint8_t len; } hb_pattern_t;

#define RAMP_LEN(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

static const hb_pattern_t s_patterns[] = {
  [HEART_NORMAL]     = { s_ramp_normal,     RAMP_LEN(s_ramp_normal)     },
  [HEART_CONNECTING] = { s_ramp_connecting, RAMP_LEN(s_ramp_connecting) },
  [HEART_OFFLINE]    = { s_ramp_offline,    RAMP_LEN(s_ramp_offline)    },
  [HEART_GIVEUP]     = { s_ramp_giveup,     RAMP_LEN(s_ramp_giveup)     },
};
#define HB_PATTERN_N   (sizeof(s_patterns) / sizeof(s_patterns[0]))

/* ---------------------------------------------------------------- 状态 */
static volatile heartbeat_mode_t s_mode     = HEART_NORMAL;
static volatile uint8_t          s_idx      = 0U;
static volatile uint8_t          s_phase_on = 0U;   /* 0 = 正处在"灭"阶段 */
static volatile uint16_t         s_left     = 0U;   /* 当前阶段还剩多少 ms */
static volatile uint32_t         s_ms       = 0U;   /* 中断里累加的毫秒 */

/* 初始化：gpio_init() 已经把 PC13 拉高（灭），这里只把节奏表对上号。
 * 🔴 不直接写 LED_PORT —— gpio_init() 还没跑（GPIO 时钟没开）时写寄存器会 HardFault。*/
void heartbeat_init(void)
{
  s_mode     = HEART_NORMAL;
  s_idx      = 0U;
  s_phase_on = 0U;
  s_left     = s_ramp_normal[0].off_ms;
  s_ms       = 0U;
  HB_LED_OFF();
}

void heartbeat_set_mode(heartbeat_mode_t mode)
{
  /* 越界保护：enum 是无符号的，只需要卡上界。
   * 不这么写的话越界值会拿去索引 s_patterns[] → 读到野指针。*/
  if ((uint32_t)mode >= HB_PATTERN_N) mode = HEART_NORMAL;
  if (mode == s_mode) return;

  s_mode     = mode;
  s_idx      = 0U;
  s_phase_on = 0U;
  s_left     = s_patterns[mode].ramp[0].off_ms;
  HB_LED_OFF();
}

heartbeat_mode_t heartbeat_mode(void) { return s_mode; }
uint32_t         heartbeat_ms(void)   { return s_ms; }

void heartbeat_tick_isr(void)
{
  const hb_pattern_t *p;

  s_ms++;

  if (s_left > 0U) { s_left--; return; }

  p = &s_patterns[s_mode];

  if (s_phase_on == 0U) {                       /* 灭结束 -> 亮 */
    s_phase_on = 1U;
    s_left     = p->ramp[s_idx].on_ms;
    HB_LED_ON();
  } else {                                      /* 亮结束 -> 灭，下一格 */
    s_phase_on = 0U;
    s_idx++;
    if (s_idx >= p->len) s_idx = 0U;
    s_left = p->ramp[s_idx].off_ms;
    HB_LED_OFF();
  }
}
