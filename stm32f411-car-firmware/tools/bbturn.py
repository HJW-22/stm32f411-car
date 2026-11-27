#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""黑箱转弯分析（正式工具）：只取**最后一次倾倒**的数据，算"顿挫"指标。

用法:
    python tools/bbturn.py            # 分析日志里最后一次倾倒
    python tools/bbturn.py --show     # 另附最猛转弯那 1 秒的逐拍明细

为什么必须按"倾倒边界"取：
  · 日志里混着几小时内的多次倾倒；固件倾倒顺序是**最新在前**；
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
import io
import re
import sys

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
    out.reverse()          # 固件最新在前 ⇒ 反过来是时间正序
    return out


def main():
    lines = io.open(LOG, encoding="utf-8", errors="replace").read().splitlines()
    seg = last_dump(lines)
    if len(seg) < 10:
        print("没找到黑箱倾倒数据（先 O 1 → 跑 → O 0 → O D）")
        return 1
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

    if "--show" in sys.argv:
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
