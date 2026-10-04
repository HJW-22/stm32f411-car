/**
 * @file    odom.c
 * @brief   里程积分实现（见 odom.h 的完整说明）
 */
#include "odom.h"
#include "encoder.h"
#include "speed.h"      /* SPD_COUNTS_PER_MPS —— 全项目唯一的 counts↔米 换算 */

/* ---------------------------------------------------------------- 换算系数
 * 🔴 只用 speed.h 那一个常量，别在这里再写一遍数字。
 *    两处写同一个物理量，迟早会改成不一致（这轮已经在别的地方踩过）。*/
#define ODOM_K_MM_PER_COUNT   (1000.0f / SPD_COUNTS_PER_MPS)   /* ≈ 0.14025 mm/count */

/* 累计（counts）。int32 在 0.14 mm/count 下能到 ±300 km，够用。*/
static int32_t s_cnt_l;
static int32_t s_cnt_r;

void odom_reset(void)
{
  s_cnt_l = 0;
  s_cnt_r = 0;
}

void odom_tick(void)
{
  /* 吃自己那一份增量。encoder.c 的 enc_poll() 已经把所有消费者的累加器都加了，
   * 这里只是"取走"，不会影响速度环/遥测的读数。*/
  s_cnt_l += enc_take(ENC_C_ODOM, 0);
  s_cnt_r += enc_take(ENC_C_ODOM, 1);
}

/* 毫米 = counts × mm/count。用 float 做一次乘法再取整 ——
 * ⚠️ 不要累加浮点（长时间跑会掉精度），累计值一直是整数 counts。*/
static int32_t to_mm(int32_t counts)
{
  return (int32_t)((float)counts * ODOM_K_MM_PER_COUNT);
}

int32_t odom_left_mm(void)  { return to_mm(s_cnt_l); }
int32_t odom_right_mm(void) { return to_mm(s_cnt_r); }
int32_t odom_avg_mm(void)   { return to_mm((s_cnt_l + s_cnt_r) / 2); }

int32_t odom_left_counts(void)  { return s_cnt_l; }
int32_t odom_right_counts(void) { return s_cnt_r; }
