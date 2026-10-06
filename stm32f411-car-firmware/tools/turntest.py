#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
turntest.py —— 转向环 100 Hz 波形分析（专治"只看终点误差、漏掉超调"）

为什么要有它：
    转向环每 10 ms 算一次，而它最关键的指标是**超调**（过程量）。
    之前只看"停稳后的终点误差"（−3°/−1°/−1°），
    整个"冲过头再荡回来"的过程完全被漏掉了 —— 这是用户点破的问题。

    黑匣子在转弯时会自动按 100 Hz 记录航向/偏航率/输出（见 turn.c 的 bb_start()），
    本脚本把它算成能判断好坏的数，并画出真实曲线。

用法：
    python tools/turntest.py                    # 分析最近一次倾倒
    python tools/turntest.py --log tools/web_debug.log --tail 4000
    python tools/turntest.py --csv turn.csv

它算什么（全部基于**逐周期**数据）：
    · **超调**：冲过目标的最大角度（这是核心指标）
    · 上升时间 / 调节时间
    · **回摆次数**：过冲后来回摆了几次（0 次 = 干净）
    · 终点误差 / 惯性续转
    · 逐周期实测控制周期（转向环是不是稳定 10 ms）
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

# 列序的唯一真相源：`tools/黑匣子格式.md`
# 🔴 2026-10-05：和 `bb.py` 同款 —— 分层可选 + **吞掉未来新增列**（原来写死 11 组：
#    末尾加列只是丢新数据，中间插一列会把后面的列全读错位）。
BB_RE = re.compile(
    r'(?:RX\s+)?B,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)'
    r'(?:,(-?\d+),(-?\d+),(-?\d+))?'
    r'(?:,(-?\d+),(-?\d+),(-?\d+),(-?\d+))?'
    r'(?:,[-0-9,]*)?'
)
FIELD_ALL = ('t_ms', 'tgt', 'act', 'out', 'err', 'actR', 'outR',
             'hdg10', 'yaw10', 'turn', 'trkErr', 'trkSteer', 'trkBits', 'tag')
# 固件的转弯完成行：TURN: 完成 起始 -0.5° → 现在 87.7°（目标 89.5°，误差 -1.8°）
TURN_DONE_RE = re.compile(r'TURN:.*?起始\s*([+-][\d.]+).*?现在\s*([+-][\d.]+).*?目标\s*([+-][\d.]+).*?误差\s*([+-][\d.]+)')


def read_log(path, tail=0):
    if not os.path.exists(path):
        print(f"✗ 找不到日志：{path}")
        sys.exit(1)
    lines = io.open(path, encoding='utf-8', errors='replace').read().splitlines()
    if tail > 0:
        lines = lines[-tail:]
    return lines


def parse(lines):
    rows = []
    for ln in lines:
        m = BB_RE.search(ln)
        if not m:
            continue
        if m.group(8) is None:
            continue          # 没有 hdg10/yaw10/turn 的行：转弯分析用不上
        f = dict(zip(FIELD_ALL, (int(x) if x is not None else 0 for x in m.groups())))
        rows.append(dict(t=f['t_ms'], tgt=f['tgt'], act=f['act'], out=f['out'], err=f['err'],
                         act_r=f['actR'], out_r=f['outR'],
                         hdg=f['hdg10'] / 10.0, yaw=f['yaw10'] / 10.0, turn=f['turn']))
    return rows


def find_turn(rows):
    """截出"turn 由 0 变 1"到"turn 回 0 之后几秒"的那一段"""
    i0 = None
    for i, r in enumerate(rows):
        if r['turn'] == 1:
            i0 = i
            break
    if i0 is None:
        return None
    i1 = len(rows) - 1
    for i in range(i0, len(rows)):
        if rows[i]['turn'] == 0 and i > i0 + 5:
            i1 = min(len(rows) - 1, i + 200)   # 停下后再看 2 秒（惯性续转）
            break
    return rows[max(0, i0 - 5):i1 + 1]


def analyze(seg):
    t0 = seg[0]['t']
    ts = [(r['t'] - t0) for r in seg]
    hdg = [r['hdg'] for r in seg]
    yaw = [r['yaw'] for r in seg]
    outs = [r['out'] for r in seg]
    turns = [r['turn'] for r in seg]

    # 起点/目标：用 turn=1 的第一个点作为起点，目标 = 起点 + 指令角度
    i_start = next((i for i, x in enumerate(turns) if x == 1), 0)
    start = hdg[i_start]
    # 目标从"最后稳定值"反推更可靠：取 turn 变 0 之后 1 秒处的航向
    i_end = len(seg) - 1
    for i in range(len(seg) - 1, -1, -1):
        if turns[i] == 1:
            i_end = i
            break
    final = hdg[min(len(hdg) - 1, i_end + 100)]
    direction = 1.0 if final > start else -1.0
    target = final                                  # 用实际停下的位置当目标参照
    delta_cmd = final - start

    # 超调：朝目标方向冲过头的最大值
    peak = start
    for h in hdg[i_start:i_end + 1]:
        if direction > 0:
            peak = max(peak, h)
        else:
            peak = min(peak, h)
    overshoot = (peak - final) * direction          # >0 表示冲过头了

    # 上升时间：从起点到 90% 指令量
    tr = None
    need = start + 0.9 * delta_cmd
    for t, h in builtins.zip(ts[i_start:], hdg[i_start:]):
        if (direction > 0 and h >= need) or (direction < 0 and h <= need):
            tr = t - ts[i_start]
            break

    # 调节时间：最后一次离开 ±2° 带
    # ⚠️ 起点必须**夹在数组范围内**：数据只倒了很短一段时（黑匣子 20 s、
    #    倾倒本身要 26 s，转弯段常被覆盖掉大半）`i_end + 100` 会越过末尾 ⇒ 下标越界。
    band = 2.0
    ts_settle = None
    idx = None
    for i in range(min(i_end + 100, len(hdg) - 1), i_start, -1):
        if abs(hdg[i] - final) > band:
            idx = i + 1
            break
    if idx is not None:
        ts_settle = ts[min(idx, len(ts) - 1)] - ts[i_start]

    # 回摆次数：航向穿越终值的次数（0 = 干净，1~2 = 轻微回摆，多次 = 振荡）
    swings = 0
    for i in range(i_start + 1, len(hdg)):
        if (hdg[i - 1] - final) * (hdg[i] - final) < 0:
            swings += 1

    # 惯性续转：停手后 2 秒内还能转多少
    drift = 0.0
    if i_end + 200 < len(hdg):
        drift = hdg[i_end + 200] - hdg[i_end]
    else:
        drift = hdg[-1] - hdg[i_end]

    # 峰值偏航率
    peak_yaw = max((abs(y) for y in yaw), default=0.0)

    dts = [ts[i] - ts[i - 1] for i in range(1, len(ts))]
    dt_avg = sum(dts) / len(dts) if dts else 0

    return dict(start=start, final=final, target=target, overshoot=overshoot,
                tr=tr, ts=ts_settle, swings=swings, drift=drift,
                peak_yaw=peak_yaw, dt_avg=dt_avg, n=len(seg),
                dur=ts[-1] / 1000.0 if ts else 0, seg=seg, t0=t0)


def plot(seg, final, width=74, height=13):
    hdg = [r['hdg'] for r in seg]
    t0 = seg[0]['t']
    ts = [r['t'] - t0 for r in seg]
    tmax = ts[-1] or 1
    lo = min(min(hdg), final) - 2
    hi = max(max(hdg), final) + 2
    if hi - lo < 4:
        hi = lo + 4
    grid = [[' '] * width for _ in range(height)]

    def put(x, y, ch):
        xx = int(x / tmax * (width - 1))
        yy = int((y - lo) / (hi - lo) * (height - 1))
        yy = height - 1 - max(0, min(height - 1, yy))
        if 0 <= xx < width:
            grid[yy][xx] = ch

    tl = int((final - lo) / (hi - lo) * (height - 1))
    tl = height - 1 - max(0, min(height - 1, tl))
    for x in range(width):
        if grid[tl][x] == ' ':
            grid[tl][x] = '-'
    for t, h in builtins.zip(ts, hdg):
        put(t, h, '*')

    print(f"    {hi:7.0f}° ┌" + "─" * (width - 2) + "┐")
    for row in grid:
        print(f"    {'':7s}  │" + "".join(row) + "│")
    print(f"    {lo:7.0f}° └" + "─" * (width - 2) + "┘")
    print(f"    {'':7s}   0{' ' * max(0, width - 14)}{tmax / 1000.0:.2f}s")
    print(f"    {'':7s}   虚线 = 最终航向 {final:+.1f}°；★ = 逐周期采样（100 Hz）")


def main():
    ap = argparse.ArgumentParser(description="转向环 100 Hz 波形分析")
    ap.add_argument("--log", default=os.path.join(os.path.dirname(__file__), "web_debug.log"))
    ap.add_argument("--tail", type=int, default=5000)
    ap.add_argument("--csv", default=None)
    args = ap.parse_args()

    lines = read_log(args.log, args.tail)
    rows = parse(lines)
    if not rows:
        print("✗ 没找到黑匣子数据（B,... 行，11 个字段）")
        print("\n正确操作顺序（每条命令之间要留时间！）：")
        print("  1. J C       标定（车静止，等 1 秒）")
        print("  2. J R       航向清零")
        print("  3. Y 90      转弯（自动开始记录）")
        print("  4. 等 8 秒")
        print("  5. O D       倾倒")
        return

    seg = find_turn(rows)
    if seg is None:
        print(f"✗ 抓到 {len(rows)} 条数据，但里面**没有 turn=1 的段**")
        print("  说明记录的不是一次转弯。请按上面 1~5 的顺序重来。")
        return

    if args.csv:
        with io.open(args.csv, 'w', encoding='utf-8') as f:
            f.write("t_ms,hdg,yaw,out,turn\n")
            for r in seg:
                f.write(f"{r['t']},{r['hdg']},{r['yaw']},{r['out']},{r['turn']}\n")
        print(f"✓ 已导出 {len(seg)} 行到 {args.csv}")

    a = analyze(seg)
    print(f"\n═══ 转弯波形分析（{a['n']} 个控制周期 / {a['dur']:.2f} s）")
    print(f"    起点 {a['start']:+.1f}°  →  终点 {a['final']:+.1f}°"
          f"（转了 {a['final'] - a['start']:+.1f}°）")
    print(f"    🔴 超调        {a['overshoot']:+.1f}°"
          f"    ← 冲过目标的最大角度（核心指标）")
    print(f"    上升时间       {('%.0f ms' % a['tr']) if a['tr'] is not None else '—'}")
    print(f"    调节时间       {('%.0f ms' % a['ts']) if a['ts'] is not None else '—'}")
    print(f"    🔴 回摆次数    {a['swings']} 次"
          f"    ← 0 = 干净；多次 = 在目标附近来回摆（抖）")
    print(f"    惯性续转       {a['drift']:+.1f}°  （停手后 2 秒内）")
    print(f"    峰值偏航率     {a['peak_yaw']:.0f} °/s")
    print(f"    控制周期       平均 {a['dt_avg']:.1f} ms（应稳定 10）")
    print()
    plot(seg, a['final'])
    print()
    print("怎么判断：")
    print("  · 超调 ≤3°     → 很好（转向环基本不过冲）")
    print("  · 超调 5~15°   → 要压：pred 系数（turn.c 的 0.15）调大 = 更早收油")
    print("  · 回摆 0~1 次  → 干净；≥3 次说明增益偏高或滤波滞后")
    print("  · 惯性续转 ≤2° → 好（说明预测阻尼在工作）")


if __name__ == "__main__":
    main()
