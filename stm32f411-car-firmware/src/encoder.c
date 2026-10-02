/**
 * @file    encoder.c
 * @brief   TIM3(左) / TIM4(右) 编码器接口模式
 *
 *  MG513X 霍尔编码器：13 ppr，减速比 1:28
 *  四倍频后一圈 = 13 × 28 × 4 = **1456 counts**（board.h 的 ENC_CPR）
 *  → rpm = counts/秒 ÷ 1456 × 60
 *
 *  接线（board.h）：
 *    PB4 = ENC_L_A (TIM3_CH1)   PB5 = ENC_L_B (TIM3_CH2)
 *    PB6 = ENC_R_A (TIM4_CH1)   PB7 = ENC_R_B (TIM4_CH2)
 */
#include "encoder.h"

TIM_HandleTypeDef htim3;
TIM_HandleTypeDef htim4;

static int16_t s_last_l = 0;
static int16_t s_last_r = 0;

/* 累计器（函数见文件末尾 enc_poll / enc_take）——
 * 声明放这里是因为 enc_reset() 也要清它们 */
static int32_t s_acc[ENC_C_COUNT][2];

/* 🔴 2026-10-01 实测：两轮都发"前进"命令时，
 *      右编码器 counts 递增（+）✅、左编码器 counts 递减（−）❌
 *    → 左轮的 A/B 相是反的。S2 验收要求"正转时 counts 递增"，所以这里取负。
 *    （也可以在硬件上把左编码器的 A/B 两根线对调，效果一样；固件里改成本更低。）*/
#define ENC_L_SIGN      (-1)
#define ENC_R_SIGN      (+1)

static void enc_setup(TIM_HandleTypeDef *h, TIM_TypeDef *inst, TIM_Encoder_InitTypeDef *e)
{
  h->Instance               = inst;
  h->Init.Prescaler         = 0;
  h->Init.CounterMode       = TIM_COUNTERMODE_UP;
  h->Init.Period            = 0xFFFF;               /* 16 位满量程，靠差值算增量 */
  h->Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
  h->Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;

  if (HAL_TIM_Encoder_Init(h, e) != HAL_OK) Error_Handler();
  HAL_TIM_Encoder_Start(h, TIM_CHANNEL_ALL);
  __HAL_TIM_SET_COUNTER(h, 0);
}

void enc_init(void)
{
  GPIO_InitTypeDef        g = {0};
  TIM_Encoder_InitTypeDef e = {0};

  /* GPIOB 的时钟在 bsp_init()->gpio_init() 里已经开了 */
  __HAL_RCC_TIM3_CLK_ENABLE();
  __HAL_RCC_TIM4_CLK_ENABLE();

  g.Pin       = GPIO_PIN_4 | GPIO_PIN_5;      /* 左编码器 A/B */
  g.Mode      = GPIO_MODE_AF_PP;
  g.Pull      = GPIO_PULLUP;
  g.Speed     = GPIO_SPEED_FREQ_HIGH;
  g.Alternate = GPIO_AF2_TIM3;
  HAL_GPIO_Init(GPIOB, &g);

  g.Pin       = GPIO_PIN_6 | GPIO_PIN_7;      /* 右编码器 A/B */
  g.Alternate = GPIO_AF2_TIM4;
  HAL_GPIO_Init(GPIOB, &g);

  /* 硬件手册 §8.4：IC1F = IC2F = 0x0F（最大数字滤波，抗电机噪声）*/
  e.EncoderMode  = TIM_ENCODERMODE_TI12;      /* A/B 双通道，四倍频 */
  e.IC1Polarity  = TIM_ICPOLARITY_RISING;
  e.IC1Selection = TIM_ICSELECTION_DIRECTTI;
  e.IC1Prescaler = TIM_ICPSC_DIV1;
  e.IC1Filter    = 0x0F;
  e.IC2Polarity  = TIM_ICPOLARITY_RISING;
  e.IC2Selection = TIM_ICSELECTION_DIRECTTI;
  e.IC2Prescaler = TIM_ICPSC_DIV1;
  e.IC2Filter    = 0x0F;

  enc_setup(&htim3, TIM3, &e);
  enc_setup(&htim4, TIM4, &e);

  s_last_l = 0;
  s_last_r = 0;
}

int32_t enc_left_delta(void)
{
  int16_t now = (int16_t)__HAL_TIM_GET_COUNTER(&htim3);
  int16_t d   = (int16_t)(now - s_last_l);      /* int16 回绕自动处理 */
  s_last_l = now;
  return (int32_t)d * ENC_L_SIGN;               /* 左轮 A/B 反了 -> 取负 */
}

int32_t enc_right_delta(void)
{
  int16_t now = (int16_t)__HAL_TIM_GET_COUNTER(&htim4);
  int16_t d   = (int16_t)(now - s_last_r);
  s_last_r = now;
  return (int32_t)d * ENC_R_SIGN;
}

void enc_reset(void)
{
  __HAL_TIM_SET_COUNTER(&htim3, 0);
  __HAL_TIM_SET_COUNTER(&htim4, 0);
  s_last_l = 0;
  s_last_r = 0;
  for (int i = 0; i < ENC_C_COUNT; i++) { s_acc[i][0] = 0; s_acc[i][1] = 0; }
}

/* ---------------------------------------------------------------- 累计器
 * 速度环按 10 ms 取一次、遥测按 1 s 取一次、自动避障按转向取一次，
 * 直接在各自的地方调 enc_left_delta() 会互相偷数据（它是读了就清零的），
 * 所以改成：主循环里尽量频繁地 enc_poll() 累加，各使用者 enc_take(id, wheel) 取走。
 * （s_acc 的声明在文件开头，因为 enc_reset() 也要清它）*/

void enc_poll(void)
{
  int32_t dl = enc_left_delta();
  int32_t dr = enc_right_delta();

  for (int i = 0; i < ENC_C_COUNT; i++) {
    s_acc[i][0] += dl;
    s_acc[i][1] += dr;
  }
}

int32_t enc_take(int consumer, int wheel)
{
  int32_t v;

  if (consumer < 0 || consumer >= ENC_C_COUNT || wheel < 0 || wheel > 1) return 0;
  v = s_acc[consumer][wheel];
  s_acc[consumer][wheel] = 0;
  return v;
}
