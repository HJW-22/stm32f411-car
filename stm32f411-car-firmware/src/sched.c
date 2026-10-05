/**
 * @file    sched.c
 * @brief   主循环统一调度器实现（见 sched.h 的设计说明）
 */
#include "sched.h"
#include "board.h"
#include "bsp.h"
#include <stdio.h>

uint32_t g_loop_us_last = 0U;
uint32_t g_loop_us_max  = 0U;

/* 迟到超过这么多就记一次 miss：说明主循环被别的环卡住了 */
#define SCHED_MISS_MS   1U

void sched_init(void)
{
  uint32_t now = bsp_millis();
  int i;

  for (i = 0; i < g_task_n; i++) {
    g_tasks[i].t_next = now;
    g_tasks[i].n      = 0U;
    g_tasks[i].max_us = 0U;
    g_tasks[i].sum_us = 0U;
    g_tasks[i].over   = 0U;
    g_tasks[i].miss   = 0U;
  }
  g_loop_us_max = 0U;
  printf("SCHED: %d 个任务已挂到调度器\n", g_task_n);
}

void sched_reset(void)
{
  int i;
  for (i = 0; i < g_task_n; i++) {
    g_tasks[i].n      = 0U;
    g_tasks[i].max_us = 0U;
    g_tasks[i].sum_us = 0U;
    g_tasks[i].over   = 0U;
    g_tasks[i].miss   = 0U;
  }
  g_loop_us_max = 0U;
  printf("SCHED: 统计已清零\n");
}

void sched_run(void)
{
  uint32_t t_loop0 = dwt_us();
  uint32_t now     = bsp_millis();
  int      i;

  for (i = 0; i < g_task_n; i++) {
    sched_task_t *t = &g_tasks[i];
    uint32_t      t0, dt;
    int32_t       late;

    if ((int32_t)(now - t->t_next) < 0) continue;   /* 还没到点 */

    /* 🔴 独立推进（而不是 t_next = now + period）：这样周期不会累积漂移。
     *    极端情况下如果落后了整周期，直接对齐到 now + period，避免"追帧风暴"。*/
    t->t_next += t->period_ms;
    if ((int32_t)(now - t->t_next) > 0) t->t_next = now + t->period_ms;

    /* 迟到检测：现在比应该执行的时刻晚了多少（>1 ms 说明主循环被卡过） */
    late = (int32_t)(now - (t->t_next - t->period_ms));
    if (late > (int32_t)SCHED_MISS_MS) t->miss++;

    t0 = dwt_us();
    t->fn();
    dt = dwt_us() - t0;

    t->n++;
    t->sum_us += dt;
    if (dt > t->max_us) t->max_us = dt;
    if (dt > (uint32_t)t->budget_us) t->over++;
  }

  g_loop_us_last = dwt_us() - t_loop0;
  if (g_loop_us_last > g_loop_us_max) g_loop_us_max = g_loop_us_last;
}

void sched_dump(void)
{
  int      i;
  uint32_t cnt_total = 0U, us_total = 0U;

  printf("---- 调度器周期表 ----\r\n");
  printf("  %-10s %7s %7s %8s %8s %6s %6s %7s\r\n",
         "任务", "周期ms", "预算us", "实测max", "实测avg", "超预算", "迟到", "次数");
  for (i = 0; i < g_task_n; i++) {
    sched_task_t *t = &g_tasks[i];
    uint32_t avg = (t->n > 0U) ? (t->sum_us / t->n) : 0U;
    cnt_total += t->n;
    us_total  += t->sum_us;
    printf("  %-10s %7u %7u %8u %8u %6u %6u %7u%s\r\n",
           t->name, (unsigned)t->period_ms, (unsigned)t->budget_us,
           (unsigned)t->max_us, (unsigned)avg,
           (unsigned)t->over, (unsigned)t->miss, (unsigned)t->n,
           (t->over > 0U) ? "  <超预算!" : "");
  }
  printf("  主循环一轮: 最长 %u us（本轮 %u us）\r\n",
         (unsigned)g_loop_us_max, (unsigned)g_loop_us_last);
  /* 🔴 2026-10-06 修：原来把"开机以来的累计时间"当成"1 秒内"打印，还多除了 10
   *    （=错 1000 倍，实测打出过 14271259%）。
   *    正确算法：每个任务"每秒跑多少次 × 平均每次耗时"，加起来 = 每秒 CPU 占用。
   *      · 每秒次数 = 1000 / period_ms
   *      · 占空比   = 每秒耗时 / 1e6 × 100 = 每秒耗时 / 10000 */
  {
    double per_sec_us = 0.0;
    for (i = 0; i < g_task_n; i++) {
      sched_task_t *t = &g_tasks[i];
      uint32_t avg = (t->n > 0U) ? (t->sum_us / t->n) : 0U;
      if (t->period_ms == 0U) continue;
      per_sec_us += ((double)avg) * 1000.0 / (double)t->period_ms;
    }
    printf("  CPU 占用 ≈ %.0f us / 秒（占空比 %.1f%%）  开机累计 %u us / %u 次\r\n",
           per_sec_us, per_sec_us / 10000.0, (unsigned)us_total, (unsigned)cnt_total);
  }
  printf("----------------------\r\n");
}
