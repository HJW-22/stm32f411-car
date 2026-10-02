#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
bb.py —— 黑匣子数据分析（100 Hz，每一个控制周期都在）

为什么要有它：
    控制环跑 100 Hz（10 ms），而调参模式 `M 1` 只能 50 Hz（20 ms）打、
    常规遥测 1 Hz。用 20 ms 采样去看 10 ms 的控制环 = **欠采样一半**：
    实测"上升时间 20~40 ms"只有 1~2 个样本点，那不叫测量，叫抽样；
    控制环真实的抖动/振荡如果周期只有几十毫秒，会被完全混叠掉。

    黑匣子（`O 1` / `O D`）在 RAM 里按**每一个控制周期**记满 20 秒，
    事后整批倒出 —— 这个脚本把它算成能判断好坏的数，并画出 ASCII 波形。

用法（在 stm32f411-car-firmware 目录下）：
    python tools/bb.py                    # 分析最近一次倾倒
    python tools/bb.py --log tools/web_debug.log --tail 4000
    python tools/bb.py --csv bb.csv       # 导出 CSV，方便自己画图

它算什么（全部基于**逐周期**数据，不是抽样）：
    · 峰值 / 超调 / 稳态误差
    · 上升时间 tr（10%→90%）
    · 调节时间 ts（进入 ±5% 并保持）
    · **逐周期抖动**：稳态段相邻样本变化量的 RMS（这是"抖不抖"的直接指标）
    · **振荡检测**：稳态段实测值的峰峰值 + 是否出现过零交叉
    · 输出饱和占比（打满 1.0 的时间比例）
"""

import argparse
import builtins
import io
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

# 固件倾倒的格式：B,<t_ms>,<tgt>,<act>,<out>,<err>,<actR>,<outR>
BB_RE = re.compile(
    r'RX\s+B,(\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)'
)


def read_log(path, tail=0):
    if not os.path.exists(path):
        print(f"✗ 找不到日志：{path}")
        sys.exit(1)
    lines = io.open(path, encoding='utf-8', errors='replace').read().splitlines()
    if tail > 0:
        lines = lines[-tail:]
    return lines


def parse_bb(lines):
    """返回 [(t, tgt, act, out, err, actR, outR), ...]（按时间顺序）"""
    rows = []
    for ln in lines:
        m = BB_RE.search(ln)
        if m:
            g = m.groups()
            rows.append((int(g[0]), int(g[1]), int(g[2]), int(g[3]),
                         int(g[4]), int(g[5]), int(g[6])))
    return rows


def split_runs(rows, gap_ms=50):
    """按时间断层切段（黑匣子一次记录是一段，倾倒可能连着好几段）"""
    runs, cur = [], []
    for r in rows:
        if cur and (r[0] - cur[-1][0] > gap_ms or r[0] < cur[-1][0]):
            runs.append(cur)
            cur = []
        cur.append(r)
    if cur:
        runs.append(cur)
    return runs


def analyze(run):
    t0 = run[0][0]
    ts = [(r[0] - t0) for r in run]          # ms
    tgt_val = run[-1][1]
    act = [r[2] for r in run]
    out = [r[3] for r in run]
    n = len(run)

    # 稳态取后 40%（跳过瞬态）
    tail = act[int(n * 0.6):] or act[-5:]
    ss = sum(tail) / len(tail)
    ss_err = ss - tgt_val
    ss_pct = (ss_err / tgt_val * 100.0) if abs(tgt_val) > 1e-6 else 0.0

    peak = max(act) if tgt_val > 0 else min(act)
    overshoot = (peak - tgt_val) / tgt_val * 100.0 if abs(tgt_val) > 1e-6 else 0.0

    # 上升时间 10%→90%
    tr = None
    t10 = t90 = None
    for t, a in builtins.zip(ts, act):
        if t10 is None and ((tgt_val > 0 and a >= tgt_val * 0.1) or (tgt_val < 0 and a <= tgt_val * 0.1)):
            t10 = t
        if t90 is None and ((tgt_val > 0 and a >= tgt_val * 0.9) or (tgt_val < 0 and a <= tgt_val * 0.9)):
            t90 = t
            break
    if t10 is not None and t90 is not None:
        tr = t90 - t10

    # 调节时间：最后一次离开 ±5% 之后
    ts_settle = None
    band = abs(tgt_val) * 0.05
    idx = None
    for i in range(n - 1, -1, -1):
        if abs(act[i] - tgt_val) > band:
            idx = i + 1
            break
    if idx is not None and idx < n:
        ts_settle = ts[idx]

    # 抖动：稳态段相邻样本的差分 RMS（逐周期！）
    seg = act[int(n * 0.6):] or act[-10:]
    if len(seg) >= 2:
        d = [seg[i] - seg[i - 1] for i in range(1, len(seg))]
        jitter = (sum(x * x for x in d) / len(d)) ** 0.5
    else:
        jitter = 0.0

    # 稳态峰峰值 + 过零交叉次数（看有没有振荡）
    pp = (max(seg) - min(seg)) if seg else 0
    crossings = 0
    if seg:
        for i in range(1, len(seg)):
            if (seg[i - 1] - ss) * (seg[i] - ss) < 0:
                crossings += 1

    # 输出饱和占比
    sat_hi = sum(1 for o in out if abs(o) >= 999)
    sat_pct = sat_hi / n * 100.0 if n else 0.0

    # 实际控制周期（逐周期看真实节奏）
    dts = [ts[i] - ts[i - 1] for i in range(1, len(ts))]
    dt_min = min(dts) if dts else 0
    dt_max = max(dts) if dts else 0
    dt_avg = sum(dts) / len(dts) if dts else 0

    return dict(n=n, dur=(ts[-1] / 1000.0 if ts else 0), tgt=tgt_val, ss=ss,
                ss_err=ss_err, ss_pct=ss_pct, peak=peak, overshoot=overshoot,
                tr=tr, ts=ts_settle, jitter=jitter, pp=pp, crossings=crossings,
                sat_pct=sat_pct, dt_min=dt_min, dt_max=dt_max, dt_avg=dt_avg,
                samples=list(builtins.zip(ts, act)))


def ascii_plot(samples, tgt, width=72, height=13):
    if not samples:
        return
    ys = [a for _, a in samples]
    y0, y1 = min(min(ys), 0), max(max(ys), tgt)
    if y1 - y0 < 1:
        y1 = y0 + 1
    n = len(samples)
    grid = [[' '] * width for _ in range(height)]
    tmax = samples[-1][0] or 1

    def put(x, y, ch):
        xx = int(x / tmax * (width - 1))
        yy = int((y - y0) / (y1 - y0) * (height - 1))
        yy = height - 1 - max(0, min(height - 1, yy))
        if 0 <= xx < width:
            grid[yy][xx] = ch

    tl = int((tgt - y0) / (y1 - y0) * (height - 1))
    tl = height - 1 - max(0, min(height - 1, tl))
    for x in range(width):
        if grid[tl][x] == ' ':
            grid[tl][x] = '-'

    for t, a in samples:
        put(t, a, '*')

    print(f"    {y1:8.0f} ┌" + "─" * (width - 2) + "┐")
    for row in grid:
        print(f"    {'':8s} │" + "".join(row) + "│")
    print(f"    {y0:8.0f} └" + "─" * (width - 2) + "┘")
    print(f"    {'':8s}  0{' ' * max(0, width - 14)}{tmax / 1000.0:.2f}s")
    print(f"    {'':8s}  虚线 = 目标 {tgt:+d}，★ = 实测（每个控制周期一个点）")


def report(runs):
    print(f"\n抓到 {len(runs)} 段记录\n")
    for i, run in enumerate(runs, 1):
        a = analyze(run)
        print(f"═══ 第 {i} 段：目标 {a['tgt']:+d}，{a['n']} 个控制周期 / {a['dur']:.2f} s")
        print(f"    控制周期      平均 {a['dt_avg']:.1f} ms  最小 {a['dt_min']}  最大 {a['dt_max']}"
              f"   ← 逐周期实测的节奏")
        print(f"    稳态           {a['ss']:+.1f}   稳态误差 {a['ss_err']:+.1f} ({a['ss_pct']:+.2f}%)")
        print(f"    峰值           {a['peak']:+d}   超调 {a['overshoot']:+.1f}%")
        print(f"    上升时间 tr    {('%.0f ms' % a['tr']) if a['tr'] is not None else '—'}"
              f"   调节时间 ts {('%.0f ms' % a['ts']) if a['ts'] is not None else '—'}")
        print(f"    🔴 逐周期抖动   {a['jitter']:.1f} counts/s RMS"
              f"   稳态峰峰值 {a['pp']}   过零 {a['crossings']} 次")
        print(f"    输出饱和占比   {a['sat_pct']:.1f}%")
        print()
        ascii_plot(a['samples'], a['tgt'])
        print()

    print("怎么判断（🔴 标记的是只有 100 Hz 数据才算得出来的）：")
    print("  · 稳态误差 ≈ 0        → 积分在工作")
    print("  · 超调 < 10% 可接受   → >30% 说明增益太大或采样滞后")
    print("  · 🔴 逐周期抖动        → 稳态时相邻周期差多少；" )
    print("                          这个是判断『抖不抖』的直接指标，20 ms 采样根本算不出来")
    print("  · 🔴 稳态峰峰值        → 稳态下最大最小差多少")
    print("  · 🔴 控制周期          → 应该稳定 10 ms；忽大忽小说明别的环在拖它")
    print("  · 输出饱和占比 >10%    → 起步阶段打满太久，容易积累超调")


def main():
    ap = argparse.ArgumentParser(description="黑匣子数据分析（100 Hz 逐周期）")
    ap.add_argument("--log", default=os.path.join(os.path.dirname(__file__), "web_debug.log"))
    ap.add_argument("--tail", type=int, default=6000)
    ap.add_argument("--csv", default=None)
    args = ap.parse_args()

    rows = parse_bb(read_log(args.log, args.tail))
    if not rows:
        print("✗ 没找到黑匣子数据（B,... 行）")
        print("\n在车上这样操作：")
        print("  1. 发 O 1     开始记录（可记 20 秒）")
        print("  2. 跑你的测试（例如 V 0.5 给个阶跃）")
        print("  3. 发 O 0     停止")
        print("  4. 发 O D     倾倒数据")
        print("  5. 重跑本脚本")
        return

    if args.csv:
        with io.open(args.csv, 'w', encoding='utf-8') as f:
            f.write("t_ms,tgt,act,out,err,actR,outR\n")
            for r in rows:
                f.write(",".join(str(x) for x in r) + "\n")
        print(f"✓ 已导出 {len(rows)} 行到 {args.csv}")

    report(split_runs(rows))


if __name__ == "__main__":
    main()
