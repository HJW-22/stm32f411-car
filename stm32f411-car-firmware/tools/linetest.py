#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
linetest.py —— 巡线环自动调参分析器

为什么要有它：
    巡线环的"好坏"不是看一两个数字，而是一组指标：
      跟得准不准（偏差 RMS）、会不会冲出去（偏差峰值）、
      修不修得回来（转向饱和占比）、**脱没脱线**（丢线次数，最要命）、
      画不画龙（振荡次数）。
    黑匣子按 100 Hz 把偏差/转向量/压线位图都记下来，本脚本算成这组指标。
    调参就是"一次改一个参数，看这组指标往哪走"。

用法：
    python tools/linetest.py                       # 分析最近一次倾倒
    python tools/linetest.py --log tools/web_debug.log --tail 3000
    python tools/linetest.py --csv line.csv

字段（固件倾倒格式）：
    B,t_ms,tgt,act,out,err,actR,outR,hdg10,yaw10,turn,trkErr,trkSteer,trkBits
    trkErr  = 滤波后偏差 ×1000（+125 = +0.125）
    trkSteer= 转向量 ×1000（m/s，正 = 左轮加速/右转）
    trkBits = 8 路压线位图（bit0 = X1）

指标怎么用（调参方向）：
    · 偏差 RMS 偏大        → 跟不住：kp 调大，或基础速度调小
    · 偏差峰值常打满 ±0.143 → 老是跑到"只剩一路"的边缘：kp 调大或提速前先降低
    · 转向饱和占比高        → 一直在打满修正：kp 太大，或线太急
    · **丢线 > 0**         → 最严重：kp 太小跟不上，或速度太快
    · 振荡次数多            → 画龙：kd 调大，或加长滤波
"""

import argparse
import builtins
import io
import math
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

# 列序的唯一真相源：`tools/黑匣子格式.md`
# 🔴 2026-10-05：改成和 `bb.py` 同款 —— 核心 7 个数字 + 可选尾组 + **吞掉未来新增列**。
#    原来写死 15 组：末尾加列只是丢新数据（不报错），但**中间插一列会把后面的列全部读错位**。
#    现在多出来的列由 `(?:,[-0-9,]*)?` 吞掉，以后加列不用再动这个正则。
BB_RE = re.compile(
    r'(?:RX\s+)?B,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)'
    r'(?:,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+))?'
    r'(?:,[-0-9,]*)?'
)
FIELD_CORE = ('t_ms', 'tgt', 'act', 'out', 'err', 'actR', 'outR')
FIELD_TAIL = ('hdg10', 'yaw10', 'turn', 'trkErr', 'trkSteer', 'trkBits', 'tag')

# 线只压 2 路时的可用偏差上限（8 路权重 ±1.0，线压中间两路）
# 实测：压 3/4 路时偏差最大约 ±0.143，再大就丢线
ERR_LIMIT = 0.143


def read_log(path, tail=0):
    if not os.path.exists(path):
        print(f"✗ 找不到日志：{path}")
        sys.exit(1)
    lines = io.open(path, encoding='utf-8', errors='replace').read().splitlines()
    return lines[-tail:] if tail > 0 else lines


def parse(lines):
    rows = []
    for ln in lines:
        m = BB_RE.search(ln)
        if not m:
            continue
        if m.group(8) is None:
            continue          # 只有核心 7 列的老格式：巡线要用 trkErr/trkSteer/trkBits，跳过
        f = dict(zip(FIELD_CORE + FIELD_TAIL, (int(x) for x in m.groups())))
        rows.append(dict(t=f['t_ms'], tgt=f['tgt'], act=f['act'], out=f['out'], err=f['err'],
                         act_r=f['actR'], out_r=f['outR'], hdg=f['hdg10'] / 10.0,
                         yaw=f['yaw10'] / 10.0, turn=f['turn'],
                         trk=f['trkErr'] / 1000.0, steer=f['trkSteer'] / 1000.0,
                         bits=f['trkBits'], tag=f['tag']))
    return rows


def analyze(rows):
    """只统计**真的在巡线**的段。
    🔴 判据：两轮都在转（轮速非 0）才算"在跑"。
       踩过的坑：一开始用"转向量非 0 或位图非 0"当判据，结果把
       **巡线还没开、车静止**的那几秒（位图 0、转向 0）算成了丢线，
       报出"丢线 131 个周期"的假警 —— 实际那些根本不是脱线，是没在跑。
    """
    seg = [r for r in rows if abs(r['act']) > 50 or abs(r['act_r']) > 50]
    if len(seg) < 10:
        return None

    errs = [r['trk'] for r in seg]
    steers = [r['steer'] for r in seg]
    bits = [r['bits'] for r in seg]
    n = len(seg)

    # 1. 偏差 RMS / 峰值
    rms = math.sqrt(sum(e * e for e in errs) / n)
    peak = max(abs(e) for e in errs)

    # 2. 丢线次数（bits == 0 表示 8 路全白）
    lost = sum(1 for b in bits if b == 0)
    # 统计"连续丢线段"个数
    lost_runs, inrun = 0, False
    for b in bits:
        if b == 0 and not inrun:
            lost_runs += 1
            inrun = True
        elif b != 0:
            inrun = False

    # 3. 转向饱和占比（|steer| >= 0.17，限幅是 0.18）
    sat = sum(1 for s in steers if abs(s) >= 0.17)

    # 4. 压线通道数分布（线压在几路上）
    cnt = {}
    for b in bits:
        k = bin(b).count('1')
        cnt[k] = cnt.get(k, 0) + 1

    # 5. 振荡：偏差穿越 0 的次数 / 秒
    cross = 0
    for i in range(1, n):
        if errs[i - 1] * errs[i] < 0:
            cross += 1
    dur = (seg[-1]['t'] - seg[0]['t']) / 1000.0
    osc = cross / dur if dur > 0 else 0

    # 6. 轮速（counts/s）
    actl = [r['act'] for r in seg if r['act'] > 0]
    actr = [r['act_r'] for r in seg if r['act_r'] > 0]
    sp_l = sum(actl) / len(actl) if actl else 0
    sp_r = sum(actr) / len(actr) if actr else 0

    # 7. 航向漂移（巡线期间转了多少）
    hdg_drift = seg[-1]['hdg'] - seg[0]['hdg']

    return dict(n=n, dur=dur, rms=rms, peak=peak, lost=lost, lost_runs=lost_runs,
                sat_pct=sat / n * 100.0, cnt=cnt, osc=osc,
                sp_l=sp_l, sp_r=sp_r, hdg_drift=hdg_drift,
                errs=errs, steers=steers, ts=[(r['t'] - seg[0]['t']) for r in seg])


def plot(ts, ys, title, ylim, width=72, height=9):
    """把一条曲线画成 ASCII"""
    if not ts:
        return
    tmax = ts[-1] or 1
    lo, hi = -ylim, ylim
    grid = [[' '] * width for _ in range(height)]

    def put(x, y, ch):
        xx = int(x / tmax * (width - 1))
        yy = int((y - lo) / (hi - lo) * (height - 1))
        yy = height - 1 - max(0, min(height - 1, yy))
        if 0 <= xx < width:
            grid[yy][xx] = ch

    mid = height // 2
    for x in range(width):
        grid[mid][x] = '-'
    for t, y in builtins.zip(ts, ys):
        put(t, y, '*')

    print(f"    {title}")
    print(f"    {hi:+7.3f} ┌" + "─" * (width - 2) + "┐")
    for row in grid:
        print(f"    {'':7s} │" + "".join(row) + "│")
    print(f"    {lo:+7.3f} └" + "─" * (width - 2) + "┘")
    print()


def main():
    ap = argparse.ArgumentParser(description="巡线环自动调参分析")
    ap.add_argument("--log", default=os.path.join(os.path.dirname(__file__), "web_debug.log"))
    ap.add_argument("--tail", type=int, default=4000)
    ap.add_argument("--csv", default=None)
    ap.add_argument("--sweep", action="store_true",
                    help="按 tag 分组对比（上车自动扫参的结果）")
    args = ap.parse_args()

    rows = parse(read_log(args.log, args.tail))

    if args.sweep:
        if not rows:
            print("✗ 没找到黑匣子数据")
            return
        report_sweep(rows)
        return

    if not rows:
        print("✗ 没找到黑匣子数据（14 字段的 B 行）")
        print("\n正确操作：")
        print("  1. O 1        开黑匣子")
        print("  2. G 1        开巡线（车开始跑）")
        print("  3. 跑 8~10 秒")
        print("  4. G 0        关巡线")
        print("  5. O 0 / O D  停止并倾倒")
        return

    a = analyze(rows)
    if a is None:
        print(f"✗ 抓到 {len(rows)} 条，但**没有在巡线的段**（转向量全 0、位图全 0）")
        print("  说明这次记录里车没在跟线。请按上面 1~5 顺序重来。")
        return

    if args.csv:
        with io.open(args.csv, 'w', encoding='utf-8') as f:
            f.write("t_ms,trk_err,trk_steer,bits,actL,actR\n")
            for r in rows:
                f.write(f"{r['t']},{r['trk']},{r['steer']},{r['bits']},{r['act']},{r['act_r']}\n")
        print(f"✓ 已导出 {len(rows)} 行到 {args.csv}")

    print(f"\n═══ 巡线跑行分析（{a['n']} 个控制周期 / {a['dur']:.2f} s）")
    print(f"    左轮均速 {a['sp_l']:.0f} counts/s（{a['sp_l']/7130.3:.3f} m/s）"
          f"   右轮 {a['sp_r']:.0f}（{a['sp_r']/7130.3:.3f} m/s）")
    print(f"    航向漂移 {a['hdg_drift']:+.1f}°")
    print()
    print("    ─── 核心指标 ───")
    print(f"    🔴 丢线           {a['lost']} 个周期 / {a['lost_runs']} 次"
          f"   {'← ✗ 有脱线，必须修' if a['lost'] else '← ✓ 全程没脱线'}")
    print(f"    偏差 RMS          {a['rms']:.4f}   ← 跟着线有多准（越小越好）")
    print(f"    偏差峰值          {a['peak']:.4f}   ← 相对可用范围 ±{ERR_LIMIT:.3f}")
    print(f"    转向饱和占比      {a['sat_pct']:.1f}%   ← 打满时间占比")
    print(f"    振荡              {a['osc']:.1f} 次/秒   ← 画龙指标（越低越好）")
    print(f"    压线通道数分布    " + "  ".join(f"{k}路:{v}" for k, v in sorted(a['cnt'].items())))
    print()
    plot(a['ts'], a['errs'], "偏差（-1~+1，0 = 线居中）", 0.20)
    plot(a['ts'], a['steers'], "转向量（m/s，限幅 ±0.18）", 0.20)
    print("怎么调（一次只改一个）：")
    print("  · 丢线 > 0        → kp 调大（跟不上）或基础速度调小")
    print("  · 偏差 RMS 大     → kp 调大")
    print("  · 偏差峰值贴 ±0.143 → 已在丢线边缘，先降速或加大 kp")
    print("  · 饱和占比 >20%   → kp 太大 / 速度太快")
    print("  · 振荡 >5 次/秒   → kd 调大")


def report_sweep(rows):
    """上车自动扫参的结果对比（按 tag 分组）。
    治的是"烧录 5 分钟、写代码 10 秒"的反馈环 —— 一组参数跑一次、
    一次倾倒全部对比完，不用来回改参数等串口。"""
    groups = {}
    for r in rows:
        groups.setdefault(r['tag'], []).append(r)

    print(f"\n═══ 上车扫参对比（{len(groups)} 组）")
    print("=" * 78)
    print(f"{'组':>3} {'tag':>6} {'kp':>6} {'周期':>6} {'丢线':>6} {'丢线次':>7} "
          f"{'RMS':>8} {'峰值':>7} {'饱和%':>7} {'振荡/s':>7}")
    print("-" * 78)
    best = None
    for tag in sorted(groups):
        g = groups[tag]
        a = analyze(g)
        if a is None:
            print(f"{'?':>3} {tag:>6}  (无有效数据)")
            continue
        kp = (tag % 1000) / 100.0
        grp = tag // 1000
        print(f"{grp+1:>3} {tag:>6} {kp:>6.2f} {a['n']:>6} {a['lost']:>6} "
              f"{a['lost_runs']:>7} {a['rms']:>8.4f} {a['peak']:>7.3f} "
              f"{a['sat_pct']:>7.1f} {a['osc']:>7.1f}")
        # 打分：丢线最重，其次 RMS
        score = a['lost'] * 1000 + a['rms'] * 100 + a['sat_pct'] * 0.1
        if best is None or score < best[0]:
            best = (score, kp, a)
    print("=" * 78)
    if best:
        print(f"✅ 最好的一组：kp={best[1]:.2f}"
              f"（丢线 {best[2]['lost']}、RMS {best[2]['rms']:.4f}、"
              f"饱和 {best[2]['sat_pct']:.1f}%、振荡 {best[2]['osc']:.1f}/s）")
        print(f"   下一轮就用它：G K {best[1]:.2f} <kd>")
    print("\n判读：")
    print("  · 先看丢线 —— 丢线多说明跟不上，把 kp 往丢线少的方向挪")
    print("  · 再看 RMS —— 同样不丢线时越小越好")
    print("  · 最后看饱和/振荡 —— 饱和高说明修过头，振荡高说明该加 kd")
    print()
    print("⚠️ 扫参的顺序偏见（2026-10-02 实测，很重要）：")
    print("  一次扫描 20 秒里车越跑越靠赛道末端，而**数据质量随位置下降** ——")
    print("  表现为前几组差、后面组好，但那不是参数差异，是**位置差异**。")
    print("  实例：同一轮里 v=0.25 两组丢线 4/35、RMS 0.14/0.30（跑在起点附近）；")
    print("        v=0.18 与 v=0.20 两组丢线 0、RMS 完全一致 0.0320（跑在末端）。")
    print("  ⇒ 规矩：每轮扫参前把车放回**同一个起点**，否则组间不可比；")
    print("         某组特别好/特别差时，先怀疑位置，再怀疑参数。")


if __name__ == "__main__":
    main()
