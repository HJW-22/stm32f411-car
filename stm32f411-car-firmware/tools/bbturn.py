#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""黑箱转弯分析（正式工具）：只取**最后一次倾倒**的数据，算"顿挫"指标。

用法:
    python tools/bbturn.py            # 分析日志里最后一次倾倒
    python tools/bbturn.py --show     # 另附最猛转弯那 1 秒的逐拍明细
    python tools/bbturn.py --match-remote --steer 0.38  # 比较 A、D、W+A、W+D 的实测偏航率

为什么必须按"倾倒边界"取：
  · 日志里混着多次倾倒；不同版本的固件倾倒顺序可能不同。
  · `t_ms` 是运行毫秒数，跨上电周期会回绕（实测见过 2268789 和 53853 混在一起）。
  ⇒ 只能靠 `BB: 格式`（倾倒开始）/`BB: 倾倒完毕`（结束）这对标记切。

指标定义（回答用户的问题："为什么我能看出它停下来"）：
  · 差动 = (outL − outR)/1000，单位 m/s；它就是"横向控制"的输出。
  · 差动换向次数 = 一次顿挫（"转着转着又往另一边转"）。
  · 差动 <0.02 的占比 = "没在转向"的时间——**这个数字高，就说明车在"转-停-转"**。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import argparse
import io
import re
import sys
from itertools import groupby
from statistics import median

LOG = "tools/web_debug.log"
RE = re.compile(r"B,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),"
                r"(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)")


def last_dump(lines):
    """返回最后一次倾倒的记录（时间正序 = 倾倒顺序反过来）。"""
    start = None
    for i, ln in enumerate(lines):
        if "BB: 格式" in ln:
            start = i
    if start is None:
        return []
    out = []
    for ln in lines[start:]:
        if "BB: 倾倒完毕" in ln:
            break
        m = RE.search(ln)
        if m:
            out.append([int(x) for x in m.groups()])
    if out and out[0][0] > out[-1][0]:
        out.reverse()
    return out


def remote_segment_key(row):
    left, right = row[2], row[5]
    if min(abs(left), abs(right)) < 100 or abs(right - left) < 350 or abs(row[8]) < 50:
        return None
    if max(left, right) < 0:
        return None
    direction = 'A' if right > left else 'D'
    # 左轮目标固定的区段才用于比较，跳过起步、转向建立和松手。
    return (('W+' if min(left, right) > 0 else '') + direction, row[1])


def match_remote_turns(rows, steer):
    rates = {key: [] for key in ('A', 'D', 'W+A', 'W+D')}
    for key, samples in groupby(rows, remote_segment_key):
        if key is None:
            continue
        segment = list(samples)
        steady = [abs(row[8]) / 10 for row in segment if row[0] - segment[0][0] >= 300]
        if len(steady) >= 25:
            rates[key[0]].append(median(steady))

    missing = [key for key, values in rates.items() if not values]
    if missing:
        print('未找到持续足够久的转向段：' + '、'.join(missing))
        print('同一趟录像中分别保持 A、D、W+A、W+D 约 1.2 秒，动作之间松手等车停稳。')
        return 1

    suggested = []
    for key in ('A', 'D'):
        pivot = median(rates[key])
        moving = median(rates['W+' + key])
        estimate = steer * pivot / moving
        suggested.append(estimate)
        print(f'{key}: 原地 {pivot:.1f} °/s，行进 {moving:.1f} °/s，换算 --steer {estimate:.3f}')
    shared = median(suggested)
    bounded = max(0.05, min(0.50, shared))
    print(f'左右共用的试跑值 --steer {bounded:.3f}（按这一趟的稳态偏航率估算）')
    if bounded != shared:
        print('共用估值超过脚本允许范围。')
    return 0


def main():
    parser = argparse.ArgumentParser(description='黑匣子转弯分析')
    parser.add_argument('--show', action='store_true', help='显示转弯最猛那一秒的逐拍明细')
    parser.add_argument('--match-remote', action='store_true', help='从四个手动转向动作估算 --steer')
    parser.add_argument('--steer', type=float, default=0.38, help='录制时遥控脚本使用的 --steer')
    args = parser.parse_args()
    if not 0.05 <= args.steer <= 0.50:
        parser.error('--steer 必须在 0.05 到 0.50 之间')
    lines = io.open(LOG, encoding="utf-8", errors="replace").read().splitlines()
    seg = last_dump(lines)
    if len(seg) < 10:
        print("没找到黑箱倾倒数据（先 O 1 → 跑 → O 0 → O D）")
        return 1
    if args.match_remote:
        return match_remote_turns(seg, args.steer)
    n = len(seg)
    T = [r[0] for r in seg]
    dur = (T[-1] - T[0]) / 1000.0
    print("最后一次倾倒：%d 条，t_ms %d → %d（%.1f s，周期均值 %.2f ms）" %
          (n, T[0], T[-1], dur, dur * 1000.0 / max(1, n - 1)))

    diff = [(r[3] - r[6]) / 1000.0 for r in seg]
    sig = [1 if d > 0.02 else (-1 if d < -0.02 else 0) for d in diff]
    flip = sum(1 for j in range(1, n) if sig[j] and sig[j - 1] and sig[j] != sig[j - 1])
    dead = (n - sum(1 for s in sig if s)) / n
    yaw = [r[8] / 10.0 for r in seg]
    bits = [r[12] for r in seg]

    print("\n=== 顿挫指标 ===")
    print("  差动换向次数        %d 次    （每 %.2f s 换一次 ⇒ 一次'顿挫'）" %
          (flip, dur / max(1, flip)))
    print("  差动<0.02（没在转） %.1f%%   ← 这个高就是'转-停-转'" % (100.0 * dead))
    print("  偏航率 |yaw| 平均   %.0f °/s，最大 %.0f °/s" %
          (sum(abs(y) for y in yaw) / n, max(abs(y) for y in yaw)))
    print("  丢线(0x00)          %.1f%%" % (100.0 * bits.count(0) / n))

    if args.show:
        W = 100
        best, bi = -1, 0
        for i in range(n - W):
            s = sum(abs(diff[j]) for j in range(i, i + W))
            if s > best:
                best, bi = s, i
        print("\n=== 转弯最猛的 1 秒（%d → %d ms）===" % (T[bi], T[bi + W - 1]))
        print("  %8s %6s %8s %7s %7s %7s %5s" %
              ("t_ms", "yaw", "trkErr", "outL", "outR", "差动", "bits"))
        for j in range(bi, bi + W, 5):
            r = seg[j]
            print("  %8d %+6.0f %+8.3f %+7.3f %+7.3f %+7.3f  0x%02X" %
                  (r[0], r[8] / 10.0, r[10] / 1000.0, r[3] / 1000.0, r[6] / 1000.0,
                   (r[3] - r[6]) / 1000.0, r[12]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
