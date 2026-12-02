#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""P8 速度上限扫描（椭圆/发夹用，历史验收见 `归档/2026-10/国庆练习赛道/赛道说明.md` §7）

用法:
    python tools/sweep_speed.py 0.15 0.18 0.20 0.25
    python tools/sweep_speed.py --secs 20 0.15 0.18 0.20

对每个速度：`A C` → `G S <v>` → `O M`(清里程) → `G 1` 跑 N 秒 → `G 0`+`X`，
统计 **丢线超时次数 / 丢线反复次数 / 黑横带圈事件 / 走了多远**，最后列表对比。

判据（文档的球门）：**"每圈都贴线不丢"** ⇒ 找**丢线=0**的最高速度。
⚠️ 一圈不到也算：20 秒里走多远、丢不丢，足够看出趋势。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import io
import json
import sys
import time
import urllib.request

LOG = "tools/web_debug.log"
CAR = "http://127.0.0.1:8000"


def cmd(c):
    return urllib.request.urlopen(
        urllib.request.Request(CAR + "/cmd", data=c.encode()), timeout=8).read().decode()


def tele():
    try:
        return (json.load(urllib.request.urlopen(CAR + "/state", timeout=5))
                .get("last_telem") or {})
    except Exception:
        return {}


def lines():
    return io.open(LOG, encoding="utf-8", errors="replace").read().splitlines()


def one_run(v, secs):
    cmd("A C"); time.sleep(0.3)
    cmd("G S %.2f" % v); time.sleep(0.3)
    cmd("O M"); time.sleep(0.3)
    n0 = len(lines())
    t0 = time.time()
    cmd("G 1")
    lost = relost = bands = 0
    while time.time() - t0 < secs:
        time.sleep(0.5)
        fresh = lines()[n0:]
        n0 += len(fresh)
        for l in fresh:
            s = l.split("RX")[-1].strip()
            if "条黑横带" in s:
                bands += 1
            if "丢线超过" in s:
                lost += 1
            if "追不回来" in s:
                relost += 1
        # 已经停了就提前结束（丢线超时/反复都会停）
        if lost or relost:
            break
    cmd("G 0"); time.sleep(0.2)
    dt = time.time() - t0
    d = tele().get("distl")
    return dict(v=v, secs=dt, lost=lost, relost=relost, bands=bands, dist=d)


def main():
    args = sys.argv[1:]
    secs = 20.0
    if "--secs" in args:
        i = args.index("--secs")
        secs = float(args[i + 1])
        args = args[:i] + args[i + 2:]
    speeds = [float(a) for a in args] or [0.15, 0.18, 0.20, 0.25]

    print("=== P8 速度上限扫描（每个速度 %.0f 秒，车要在椭圆上）===" % secs)
    res = []
    for v in speeds:
        r = one_run(v, secs)
        res.append(r)
        print("  %.2f m/s → 跑了 %4.1fs  丢线超时 %d  反复 %d  圈事件 %d  里程 %smm"
              % (r["v"], r["secs"], r["lost"], r["relost"], r["bands"], r["dist"]))
    print("\n---- 汇总（丢线=0 的最高速度就是能稳定绕圈的上限）----")
    best = None
    for r in res:
        ok = (r["lost"] == 0 and r["relost"] == 0)
        print("  %.2f m/s  %s  走了 %s mm" % (r["v"], "✅ 没丢线" if ok else "❌ 丢线", r["dist"]))
        if ok:
            best = r["v"]
    print("  ⇒ 稳定上限 = %s m/s" % (best if best is not None else "无（全都丢线）"))
    cmd("X")
    return 0


if __name__ == "__main__":
    sys.exit(main())
