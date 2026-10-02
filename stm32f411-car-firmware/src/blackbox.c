/**
 * @file    blackbox.c
 * @brief   控制环黑匣子 —— 在**每个控制周期**记一条，事后整批倒出来
 *
 * ================================================================ 为什么需要它
 *
 *  2026-10-02 用户点破的关键问题：
 *    · 速度环/转弯环每 **10 ms** 算一次（100 Hz）
 *    · 但之前抓数据用的 `M 1` 调参模式是 **20 ms** 一条（50 Hz）
 *    · 常规遥测更是 **1000 ms** 一条（1 Hz）
 *
 *  ⇒ 用 20 ms 的采样去看 10 ms 的控制环 = **欠采样一半**。
 *    实测"上升时间 20~40 ms"只有 1~2 个样本点 —— 那不叫测量，那叫抽样。
 *    控制环真实的抖动/振荡如果周期只有几十毫秒，会被完全混叠掉，
 *    看到的"波形"是假的。**这就是"调了半天超调、实际还是抖"的原因。**
 *
 *  想在串口上实时打 100 Hz × 40 字节 ≈ 每秒 4000 字节 = **47% 带宽**（危险，
 *  以前用 10 ms 全速打印把自己堵死过），所以正确做法是：
 *
 *    **板上 RAM 记录 → 事后批量倾倒**
 *      · 记的时候不打印 ⇒ 不占串口、不影响控制环
 *      · 倒的时候一次几十 KB，115200 下也就一两秒
 *
 * ================================================================ 用法
 *    O 1     开始记录（清空重来）
 *    O 0     停止记录
 *    O D     把记录倒出来（CSV 风格，每行 5 个数，PC 侧好解析）
 *    O S     看状态（记了多少条、有没有满）
 *
 * ⚠️ 记的是**左轮**。两轮对称、且左轮是判断抖动的主视角；
 *    要同时记两轮就每条多 2 个数，篇幅翻倍 —— 需要时再说。
 */
#include "blackbox.h"
#include "board.h"
#include "bsp.h"
#include "speed.h"      /* speed_target/speed_actual/speed_output + SPD_WHEEL_L */
#include <stdio.h>

/* 2000 条 × 10 ms = 完整 20 秒 @100 Hz。
 * 每条 12 字节 ⇒ 静态占用 24 KB（RAM 有 128 KB，bss 才 6.5 KB，够）*/
#define BB_CAP   2000U

typedef struct {
  uint32_t t_ms;    /* 采样时刻（bsp_millis）*/
  int16_t  tgt;     /* 目标 counts/s */
  int16_t  act;     /* 实测 counts/s */
  int16_t  out;     /* 输出占空比 ×1000（0.412 -> 412）*/
  int16_t  err;     /* 误差 = 目标 − 实测 */
  int16_t  act_r;   /* 右轮实测（用来对比两轮）*/
  int16_t  out_r;   /* 右轮输出 ×1000 */
  int16_t  pad;     /* 对齐用，凑成 16 字节 */
} bb_sample_t;

static bb_sample_t s_buf[BB_CAP];
static uint16_t    s_n;
static uint8_t     s_on;
static uint8_t     s_full;

void bb_start(void)
{
  s_n    = 0U;
  s_full = 0U;
  s_on   = 1U;
  printf("BB: 开始记录（%u 条 @10 ms ≈ %.1f 秒）\r\n",
         (unsigned)BB_CAP, (double)BB_CAP * 0.01);
}

void bb_stop(void)
{
  s_on = 0U;
  printf("BB: 停止，共 %u 条（%.2f 秒）%s\r\n",
         (unsigned)s_n, (double)s_n * 0.01, s_full ? "  ⚠️ 缓冲已满，早期数据被覆盖" : "");
}

void bb_record(void)
{
  if (s_on == 0U) return;

  /* 满了就停在最后一条（不覆盖），保留完整的上升沿 —— 覆盖会把最关键的
   * "从静止到起步"那一段冲掉，反而没用 */
  if (s_n >= BB_CAP) {
    s_on   = 0U;
    s_full = 1U;
    return;
  }

  bb_sample_t *b = &s_buf[s_n];
  b->t_ms  = bsp_millis();
  b->tgt   = (int16_t)speed_target(SPD_WHEEL_L);
  b->act   = (int16_t)speed_actual(SPD_WHEEL_L);
  b->out   = (int16_t)(speed_output(SPD_WHEEL_L) * 1000.0f);
  b->err   = (int16_t)(b->tgt - b->act);
  b->act_r = (int16_t)speed_actual(SPD_WHEEL_R);
  b->out_r = (int16_t)(speed_output(SPD_WHEEL_R) * 1000.0f);
  b->pad   = 0;

  s_n++;
}

void bb_status(void)
{
  printf("BB: %s  已记 %u / %u 条（%.2f 秒）%s\r\n",
         s_on ? "记录中" : "已停止", (unsigned)s_n, (unsigned)BB_CAP,
         (double)s_n * 0.01, s_full ? "  ⚠️ 已满" : "");
}

void bb_dump(void)
{
  uint16_t i;

  if (s_n == 0U) {
    printf("BB: 没有数据（先发 O 1 开始记录）\r\n");
    return;
  }

  printf("BB: 共 %u 条，格式 t_ms,tgt,act,out,err,act_r,out_r（out 是占空比×1000）\r\n", (unsigned)s_n);
  for (i = 0U; i < s_n; i++) {
    bb_sample_t *b = &s_buf[i];

    /* 🔴 流控：串口发送缓冲只有 2 KB，一次倾倒数 KB 必然溢出丢字符
     *    （踩过：307 条只收到 97 条、最后一行断在 "BBBBBBBB…"）。
     *    这里每写一行就等缓冲排空到 1/4 以下再写下一行。
     *    倾倒总共也就一两秒，属于诊断路径，占住主循环可以接受。*/
    while (bsp_tx6_pending() > 512U) {
      /* 空转等中断把缓冲发出去（TXE 中断在后台干活）*/
    }

    printf("B,%lu,%d,%d,%d,%d,%d,%d\r\n",
           (unsigned long)b->t_ms, (int)b->tgt, (int)b->act, (int)b->out,
           (int)b->err, (int)b->act_r, (int)b->out_r);
  }
  printf("BB: 倾倒完毕（丢弃字节 %lu，应为 0）\r\n", (unsigned long)bsp_tx_drop());
}
