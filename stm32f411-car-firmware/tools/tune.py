#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tune.py —— 调参助手：从桥接日志抓数据，自动算指标

为什么需要它：
    用 1 Hz 的常规遥测调 PID 是**不可能的** —— 看不到超调、抖动、上升时间。
    固件里 `M 1` 打开"调参模式"后，每 20 ms 打一条：
        T <ms> <目标> <左实测> <左输出> <右实测> <右输出> <偏差> <航向> <转弯中>
    本脚本把它抓出来，算成"能判断好坏的数"。

用法（在 stm32f411-car-firmware 目录下）：
    python tools/tune.py                    # 分析最近一段调参数据
    python tools/tune.py --log tools/web_debug.log
    python tools/tune.py --tail 3000        # 只看最后 3000 行
    python tools/tune.py --csv out.csv      # 顺便导出 CSV，方便自己画图
    python tools/tune.py --deadzone         # 换成分析死区自测（DZ 行）

它算什么：
    · 稳态误差（后 30% 数据的平均实测 vs 目标）
    · 超调（峰值超过目标的百分比）
    · 上升时间 tr（10% → 90%）
    · 调节时间 ts（进入 ±5% 且不再出去）
    · 两轮差（左右实测之差的平均/最大）

🔴 用法上的一个前提：**一次只测一个阶跃**。
   也就是：发 M 1 → 发 V 0.5（阶跃）→ 等 3 秒 → 发 M 0。
   这样日志里就只有一段干净的阶跃响应，脚本才能算准。
"""

import argparse
import io
import os
import re
import sys

# 🔴 Windows 控制台默认 GBK，输出 "✗" "★" "─" 这类字符会抛 UnicodeEncodeError
#    （踩过：pc_web.py 就是被这个把监听线程弄死的）。这里强制 UTF-8。
try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

# T <ms> <目标> <左实测> <左输出> <右实测> <右输出> <偏差> <航向> <转弯中>
TUNE_RE = re.compile(
    r'RX\s+T\s+(\d+)\s+([+-]?[\d.]+)\s+([+-]?[\d.]+)\s+([+-]?[\d.]+)\s+'
    r'([+-]?[\d.]+)\s+([+-]?[\d.]+)\s+([+-]?[\d.]+)\s+([+-]?[\d.]+)\s+(\d)'
)
# DZ <占空比> L<转速> R<转速>
DZ_RE = re.compile(r'RX\s+DZ\s+([\d.]+)\s+L([+-]?[\d.]+)\s+R([+-]?[\d.]+)')
# DEADZONE: 结果 左轮 0.38 右轮 0.40 ...
DZ_DONE_RE = re.compile(r'DEADZONE:\s*结果\s*左轮\s*([\d.]+)\s*右轮\s*([\d.]+)')


def read_log(path, tail=0):
    if not os.path.exists(path):
        print(f"✗ 找不到日志文件：{path}")
        print("  （先确认桥接在跑：python tools\\pc_web.py）")
        sys.exit(1)
    lines = io.open(path, encoding='utf-8', errors='replace').read().splitlines()
    if tail > 0:
        lines = lines[-tail:]
    return lines


def parse_tune(lines):
    """返回 [(t, tgt, actL, outL, actR, outR, err, yaw, turning), ...]"""
    rows = []
    for ln in lines:
        m = TUNE_RE.search(ln)
        if m:
            g = m.groups()
            rows.append(tuple([int(g[0])] + [float(x) for x in g[1:8]] + [int(g[8])]))
    return rows


def split_runs(rows, gap_ms=300):
    """按时间断层和目标值变化切成若干"一段阶跃"。"""
    runs, cur = [], []
    for r in rows:
        if cur:
            dt = r[0] - cur[-1][0]
            if dt > gap_ms or dt < 0 or r[1] != cur[-1][1]:
                runs.append(cur)
                cur = []
        cur.append(r)
    if cur:
        runs.append(cur)
    # 只保留"真在做阶跃"的段：
    #   · 目标必须非 0（目标 0 的段是静止或减速尾巴，算超调没意义）
    #   · 至少 10 个样本
    # 🔴 不滤掉的话，"刹车的减速过程"会被当成超调 —— 实测同一组参数
    #    因日志窗口不同，一会儿报 1.0% 一会儿报 51.5%，全是这个原因。
    return [x for x in runs if len(x) >= 10 and abs(x[0][1]) > 1.0]


def analyze(run):
    """对一段稳态运行算指标（用左轮）"""
    t0 = run[0][0]
    ts = [(r[0] - t0) / 1000.0 for r in run]
    tgt = run[-1][1]
    act = [r[2] for r in run]
    act_r = [r[4] for r in run]

    # 稳态：后 30% 样本
    n = len(run)
    tail = act[int(n * 0.7):] or act[-5:]
    ss = sum(tail) / len(tail)
    ss_err = ss - tgt
    ss_err_pct = (ss_err / tgt * 100.0) if abs(tgt) > 1e-6 else 0.0

    # 超调：只对"从停到动"的阶跃有意义
    peak = max(act) if tgt > 0 else min(act)
    overshoot = (peak - tgt) / tgt * 100.0 if abs(tgt) > 1e-6 else 0.0

    # 上升时间 10% → 90%
    tr = None
    a10, a90 = tgt * 0.1, tgt * 0.9
    t_a10 = t_a90 = None
    for t, a in zip(ts, act):
        if t_a10 is None and ((tgt > 0 and a >= a10) or (tgt < 0 and a <= a10)):
            t_a10 = t
        if t_a90 is None and ((tgt > 0 and a >= a90) or (tgt < 0 and a <= a90)):
            t_a90 = t
            break
    if t_a10 is not None and t_a90 is not None:
        tr = t_a90 - t_a10

    # 调节时间：进入 ±5% 且之后不再出去
    ts_settle = None
    band = abs(tgt) * 0.05
    idx = None
    for i in range(n - 1, -1, -1):
        if abs(act[i] - tgt) > band:
            idx = i + 1
            break
    if idx is not None and idx < n:
        ts_settle = ts[idx]

    # 两轮差
    diffs = [abs(a - b) for a, b in zip(act, act_r)]
    d_avg = sum(diffs) / len(diffs)
    d_max = max(diffs)

    return {
        'n': n, 'dur': ts[-1], 'tgt': tgt, 'ss': ss,
        'ss_err': ss_err, 'ss_err_pct': ss_err_pct,
        'peak': peak, 'overshoot': overshoot,
        'tr': tr, 'ts': ts_settle,
        'd_avg': d_avg, 'd_max': d_max,
        'samples': list(zip(ts, act, act_r)),
    }


def ascii_plot(samples, tgt, width=64, height=11):
    """把阶跃响应画成 ASCII —— 不用装 matplotlib 也能看形状"""
    if not samples:
        return
    ys = [a for _, a, _ in samples]
    y0, y1 = min(min(ys), 0.0), max(max(ys), tgt)
    if y1 - y0 < 1e-6:
        y1 = y0 + 1.0
    n = len(samples)
    grid = [[' '] * width for _ in range(height)]

    def put(t, y, ch):
        x = int(t / samples[-1][0] * (width - 1)) if samples[-1][0] > 0 else 0
        yy = int((y - y0) / (y1 - y0) * (height - 1))
        yy = height - 1 - max(0, min(height - 1, yy))
        if 0 <= x < width:
            grid[yy][x] = ch

    tl = int((tgt - y0) / (y1 - y0) * (height - 1))
    tl = height - 1 - max(0, min(height - 1, tl))
    for x in range(width):
        if grid[tl][x] == ' ':
            grid[tl][x] = '-'

    for t, a, _ in samples:
        put(t, a, '*')

    print(f"    {y1:8.0f} ┌" + "─" * (width - 2) + "┐")
    for row in grid:
        print(f"    {'':8s} │" + "".join(row) + "│")
    print(f"    {y0:8.0f} └" + "─" * (width - 2) + "┘")
    print(f"    {'':8s}  0{' ' * (width - 12)}{samples[-1][0]:.1f}s")
    print(f"    {'':8s}  （虚线 = 目标 {tgt:+.0f}，★ = 实测）")


def report_tune(runs):
    print(f"\n抓到 {len(runs)} 段稳态数据\n")
    for i, run in enumerate(runs, 1):
        a = analyze(run)
        print(f"═══ 第 {i} 段：目标 {a['tgt']:+.0f} counts/s，{a['n']} 个样本 / {a['dur']:.2f} s")
        print(f"    稳态实测      {a['ss']:+.1f}      稳态误差 {a['ss_err']:+.1f} "
              f"({a['ss_err_pct']:+.2f}%)")
        print(f"    峰值          {a['peak']:+.1f}      超调     {a['overshoot']:+.1f}%")
        print(f"    上升时间 tr   {('%.3f s' % a['tr']) if a['tr'] is not None else '—'}"
              f"      调节时间 ts {('%.3f s' % a['ts']) if a['ts'] is not None else '—'}")
        print(f"    两轮差        平均 {a['d_avg']:.1f}  最大 {a['d_max']:.1f} counts/s")
        print()
        ascii_plot(a['samples'], a['tgt'])
        print()

    print("怎么判断好坏：")
    print("  · 稳态误差 ≈ 0      → 积分在起作用（这个项目实测能到 0.01%）")
    print("  · 超调 < 10%        → 可以接受；> 30% 说明 P 太大或没有 D")
    print("  · 上升时间          → 这是被控对象的性格，改 PID 只能小幅影响")
    print("  · 两轮差            → 应该很小；大了说明某一轮摩擦/接线有问题")


def report_deadzone(lines):
    pts = []
    for ln in lines:
        m = DZ_RE.search(ln)
        if m:
            pts.append((float(m.group(1)), float(m.group(2)), float(m.group(3))))
    done = None
    for ln in lines:
        m = DZ_DONE_RE.search(ln)
        if m:
            done = (float(m.group(1)), float(m.group(2)))

    if not pts:
        print("✗ 没找到死区数据（先在车上发 M D，且轮子必须架空）")
        return

    print(f"\n抓到 {len(pts)} 档死区数据\n")
    print(f"  {'占空比':>7} {'左轮 counts/s':>14} {'右轮 counts/s':>14}")
    for d, vl, vr in pts:
        mark = ''
        if abs(vl) > 60:
            mark = '  ← 左轮起转'
        print(f"  {d:>7.2f} {vl:>14.0f} {vr:>14.0f}{mark}")

    if done:
        print(f"\n固件结论：左轮 {done[0]:.2f} / 右轮 {done[1]:.2f}")
        print(f"（速度环前馈 SPD_FF_DUTY 现在用的是 0.38）")
    else:
        lo = next((d for d, vl, _ in pts if abs(vl) > 60), None)
        hi = next((d for d, _, vr in pts if abs(vr) > 60), None)
        if lo is not None:
            print(f"\n从数据看：左轮起转 ≈ {lo:.2f}，右轮起转 ≈ {hi if hi else '未测出'}")
    print("\n怎么用这个数：")
    print("  · 死区 ≈ 0.35~0.40 是正常的（这个项目实测值）")
    print("  · 明显变大（>0.5）→ 查电池电压、轮子是否卡、接线")
    print("  · 前馈 SPD_FF_DUTY 要取死区中点，变了就跟着改 speed.c")


def main():
    ap = argparse.ArgumentParser(description="调参助手：从桥接日志抓数据算指标")
    ap.add_argument("--log", default=os.path.join(os.path.dirname(__file__), "web_debug.log"),
                    help="桥接日志路径（默认 tools/web_debug.log）")
    ap.add_argument("--tail", type=int, default=20000, help="只看日志最后 N 行（默认 20000）")
    ap.add_argument("--csv", default=None, help="把抓到的数据导出成 CSV")
    ap.add_argument("--deadzone", action="store_true", help="分析死区自测（DZ 行）而不是阶跃响应")
    args = ap.parse_args()

    lines = read_log(args.log, args.tail)

    if args.deadzone:
        report_deadzone(lines)
        return

    rows = parse_tune(lines)
    if not rows:
        print("✗ 没找到调参数据（T 行）")
        print("\n在车上这样操作：")
        print("  1. 发 M 1      开调参模式")
        print("  2. 发 V 0.5    给一个阶跃（或 U B 3000）")
        print("  3. 等 3 秒")
        print("  4. 发 M 0      关掉")
        print("  5. 重跑本脚本")
        return

    runs = split_runs(rows)
    if args.csv:
        with io.open(args.csv, 'w', encoding='utf-8') as f:
            f.write("t_ms,tgt,actL,outL,actR,outR,err,yaw,turning\n")
            for r in rows:
                f.write(",".join(str(x) for x in r) + "\n")
        print(f"✓ 已导出 {len(rows)} 行到 {args.csv}")

    report_tune(runs)


if __name__ == "__main__":
    main()
