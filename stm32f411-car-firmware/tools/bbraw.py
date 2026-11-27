#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""黑箱：把**最后一段连续记录**的**每一拍**打出来（不看汇总，看原始节奏）。

用法:
    python tools/bbraw.py [从第几拍开始] [打多少拍]
默认：找最后一段"丢线（bits=0）超过 10 拍"的地方开始打 60 拍。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import io
import re
import sys

LOG = "tools/web_debug.log"
RE = re.compile(r"B,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),"
                r"(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)")

lines = io.open(LOG, encoding="utf-8", errors="replace").read().splitlines()
start = None
for i, l in enumerate(lines):
    if "BB: 格式" in l:
        start = i
if start is None:
    print("没有黑箱数据")
    sys.exit(1)
seg = []
for l in lines[start:]:
    if "BB: 倾倒完毕" in l:
        break
    m = RE.search(l)
    if m:
        seg.append([int(x) for x in m.groups()])
seg.reverse()                      # 时间正序
n = len(seg)
print("本次倾倒 %d 拍（%.1f s）" % (n, n * 0.01))

# 找"最像自旋"的起点：连续 >=10 拍 bits==0
best = None
run = 0
for i, r in enumerate(seg):
    if r[12] == 0:
        run += 1
        if run >= 10 and best is None:
            best = i - run + 1
    else:
        run = 0
if best is None:
    best = 0
a = int(sys.argv[1]) if len(sys.argv) > 1 else best
b = int(sys.argv[2]) if len(sys.argv) > 2 else 60
a = max(0, min(a, n - 1))
b = min(b, n - a)
print("从第 %d 拍开始，打 %d 拍（丢线段起点）\n" % (a, b))
print("  %8s %6s %6s %6s %6s %6s %6s %5s" %
      ("t_ms", "yaw", "ω目标?", "outL", "outR", "差动", "trkErr", "bits"))
for j in range(a, a + b):
    r = seg[j]
    print("  %8d %+6.0f %6s %+6.3f %+6.3f %+6.3f %+6.3f  0x%02X" %
          (r[0], r[8] / 10.0, "-", r[3] / 1000.0, r[6] / 1000.0,
           (r[3] - r[6]) / 1000.0, r[10] / 1000.0, r[12]))
sys.exit(0)
