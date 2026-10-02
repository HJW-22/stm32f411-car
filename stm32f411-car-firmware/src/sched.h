/**
 * @file    sched.h
 * @brief   主循环统一调度器 —— 1 ms 基准，按周期表跑各控制环
 *
 *  🔴 为什么需要它（2026-10-02 重构）：
 *    原来每个环自己在 main() 里写 `if (now - last >= PERIOD) 干活`，
 *    结果是：周期会**漂移**（前面的环耗时长，后面的就被推迟）、
 *    没有优先级（关键环可能被慢环饿死）、也没人监控"一轮花了多久"。
 *    加功能越多越慢，慢到一定程度巡线就开始抖，而且**查不出是谁拖的**。
 *
 *  现在：一张周期表 + 每周期独立的 t_next（不会累积漂移）+ 每次执行都计时。
 *    · 执行时间用 DWT（µs 级）量，超预算会记下来
 *    · 周期抖动（实际间隔 − 目标间隔）也会记
 *    · `E` 命令可以打印整张表 → 谁慢、谁抖，一眼看出来
 *
 *  ⚠️ 任务表顺序 = 执行顺序。**快而关键的放前面**（编码器累加、串口收发），
 *     慢的放后面（遥测、测距），这样即使某次超时，也只影响不关键的任务。
 */
#ifndef __SCHED_H
#define __SCHED_H

#include <stdint.h>

typedef struct {
  const char *name;      /* 名字（E 命令打印用）*/
  void      (*fn)(void); /* 处理函数（不许阻塞）*/
  uint16_t   period_ms;  /* 期望周期 */
  uint16_t   budget_us;  /* 时间预算：超了就计数（µs）*/
  /* --- 以下由调度器维护，任务不许碰 --- */
  uint32_t   t_next;     /* 下次该执行的时刻（每周期独立，不累积漂移）*/
  uint32_t   n;          /* 执行次数 */
  uint32_t   max_us;     /* 历史最长执行时间 */
  uint32_t   sum_us;     /* 累计执行时间（算平均用）*/
  uint32_t   over;       /* 超预算次数 */
  uint32_t   miss;       /* 迟到超过 1 ms 的次数（说明有环把主循环卡住了）*/
} sched_task_t;

/* 任务表由 main.c 定义（含所有环），这里只引用 */
extern sched_task_t g_tasks[];
extern const int    g_task_n;

void sched_init(void);        /* 记录起点，让所有任务从下一拍开始 */
void sched_run(void);         /* 主循环里反复调用：跑该跑的任务 */
void sched_reset(void);       /* 清空所有统计（调参前后对比用）*/
void sched_dump(void);        /* 打印整张表（`E` 命令）*/

/* 一轮主循环（sched_run 一次）的耗时统计，µs */
extern uint32_t g_loop_us_last;
extern uint32_t g_loop_us_max;

#endif /* __SCHED_H */
