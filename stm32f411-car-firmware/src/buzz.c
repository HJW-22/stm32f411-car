/**
 * @file    buzz.c
 * @brief   蜂鸣器软件 PWM（TIM5 中断斩波 PB10）—— 见 buzz.h 顶部的来龙去脉
 */
#include "buzz.h"

#include "board.h"
#include <stdio.h>

#define BUZZ_STEPS 8U          /* 一个斩波周期分 8 拍 ⇒ 占空比 12.5% 一档 */
#define BUZZ_TCLK  1000000U    /* 定时器计数频率 1 MHz（100 MHz / 100）⇒ 1 拍 = 1 µs */
#define BUZZ_HZ_DEF 2000U      /* 默认斩波 2 kHz（比蜂鸣器自身 2.7 kHz 略低，听着闷一点）*/
#define BUZZ_DUTY_DEF 25U      /* 默认占空 25% ⇒ 明显变小声，但不至于听不见 */

static TIM_HandleTypeDef s_tim;
static volatile uint32_t s_left;       /* 还剩几拍 */
static volatile uint8_t  s_phase;      /* 当前在 8 拍里的位置 */
static volatile uint8_t  s_on;         /* 8 拍里高电平几拍 */
static volatile uint8_t  s_running;    /* 1 = 正在响 */
static volatile uint8_t  s_started;    /* 1 = TIM5 已启动 */
static volatile uint32_t s_ticks;      /* 累计 ISR 拍数（自检）*/
static volatile uint32_t s_on_ticks;   /* 累计高电平拍数（自检）*/
static uint32_t s_chop_hz = BUZZ_HZ_DEF;
static uint8_t  s_duty    = BUZZ_DUTY_DEF;

static void buzz_pin(uint8_t on)
{
  HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* 斩波频率 → TIM5 的 ARR（1 拍 = 1 µs，8 拍 = 一个斩波周期）*/
static uint32_t buzz_arr(uint32_t chop_hz)
{
  uint32_t arr = (BUZZ_TCLK / (chop_hz * BUZZ_STEPS));
  if (arr == 0U) arr = 1U;
  if (arr > 0xFFFFU) arr = 0xFFFFU;
  return arr - 1U;
}

void buzz_init(void)
{
  __HAL_RCC_TIM5_CLK_ENABLE();

  s_tim.Instance               = TIM5;
  s_tim.Init.Prescaler         = (100000000U / BUZZ_TCLK) - 1U;   /* 100 MHz → 1 MHz */
  s_tim.Init.CounterMode       = TIM_COUNTERMODE_UP;
  s_tim.Init.Period            = buzz_arr(s_chop_hz);
  s_tim.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
  s_tim.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_Base_Init(&s_tim) != HAL_OK) {
    printf("BUZZ: TIM5 初始化失败\n");
    return;
  }
  __HAL_TIM_SET_COUNTER(&s_tim, 0);

  /* 优先级比控制环（10 ms/20 ms 任务）低，绝不抢电机的时序 */
  HAL_NVIC_SetPriority(TIM5_IRQn, 6, 0);
  HAL_NVIC_EnableIRQ(TIM5_IRQn);

  s_on = (uint8_t)((s_duty * BUZZ_STEPS + 50U) / 100U);
  if (s_on == 0U) s_on = 1U;
  buzz_pin(0);
  printf("BUZZ: 软件 PWM 就绪（斩波 %lu Hz · 占空 %u%% · 8 拍/周期）\n",
         (unsigned long)s_chop_hz, (unsigned)s_duty);
}

void buzz_set(uint32_t chop_hz, uint8_t duty_pct)
{
  if (chop_hz < 200U)   chop_hz = 200U;
  if (chop_hz > 8000U)  chop_hz = 8000U;
  if (duty_pct < 1U)    duty_pct = 1U;
  if (duty_pct > 100U)  duty_pct = 100U;

  s_chop_hz = chop_hz;
  s_on = (uint8_t)((duty_pct * BUZZ_STEPS + 50U) / 100U);
  if (s_on == 0U) s_on = 1U;
  /* ⚠️ 8 拍一档 ⇒ 请求 10% 实际是 12.5%。回读要报**实际值**，否则用户按数字调会一直对不上 */
  s_duty = (uint8_t)((s_on * 100U + BUZZ_STEPS / 2U) / BUZZ_STEPS);

  __HAL_TIM_SET_AUTORELOAD(&s_tim, buzz_arr(s_chop_hz));
  __HAL_TIM_SET_COUNTER(&s_tim, 0);
}

void buzz_get(uint32_t *chop_hz, uint8_t *duty_pct)
{
  if (chop_hz)  *chop_hz = s_chop_hz;
  if (duty_pct) *duty_pct = s_duty;
}

void buzz_stats(uint32_t *ticks, uint32_t *on_ticks)
{
  if (ticks)    *ticks = s_ticks;
  if (on_ticks) *on_ticks = s_on_ticks;
}

uint8_t buzz_active(void) { return s_running; }

void buzz_ms(uint32_t ms)
{
  if (ms == 0U) { buzz_off(); return; }
  if (ms > 60000U) ms = 60000U;

  /* ms → 拍数：ms × 斩波频率 × 8 拍 / 1000（用 64 位避免溢出）*/
  uint64_t n = ((uint64_t)ms * (uint64_t)s_chop_hz * BUZZ_STEPS) / 1000ULL;
  if (n == 0ULL) n = 1ULL;
  if (n > 0x7FFFFFFFULL) n = 0x7FFFFFFFULL;

  s_left  = (uint32_t)n;
  s_phase = 0U;
  s_running = 1U;
  buzz_pin(s_on > 0U ? 1U : 0U);
  if (!s_started) {
    if (HAL_TIM_Base_Start_IT(&s_tim) == HAL_OK) s_started = 1U;
  }
}

void buzz_off(void)
{
  s_left = 0U;
  s_running = 0U;
  buzz_pin(0);
  if (s_started) {
    HAL_TIM_Base_Stop_IT(&s_tim);
    s_started = 0U;
  }
}

/* TIM5 更新中断：一个斩波周期 8 拍，前 s_on 拍高、其余低 */
void buzz_isr(void)
{
  if (__HAL_TIM_GET_FLAG(&s_tim, TIM_FLAG_UPDATE) == RESET) return;
  __HAL_TIM_CLEAR_FLAG(&s_tim, TIM_FLAG_UPDATE);
  s_ticks++;

  if (s_left == 0U) {                 /* 时间到：拉低、停机（只在最后一拍做一次）*/
    if (s_running) {
      s_running = 0U;
      s_phase = 0U;
      buzz_pin(0);
      HAL_TIM_Base_Stop_IT(&s_tim);
      s_started = 0U;
    }
    return;
  }
  s_left--;

  if (s_phase < s_on) { buzz_pin(1); s_on_ticks++; }
  else                { buzz_pin(0); }
  if (++s_phase >= BUZZ_STEPS) s_phase = 0U;
}
