#!/usr/bin/env python3
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
# -*- coding: utf-8 -*-
"""P8 连续绕圈（发夹弯验收，历史验收见 `归档/2026-10/国庆练习赛道/赛道说明.md` §7）

用法:
    python tools/multilap.py [总秒数] [速度]

做的事：`A C` 清防撞锁存 → `G S <速度>` → `G 1` **一直跑**（不数到几条停），
        盯日志统计 **每圈用时 / 丢线事件 / 自旋次数 / 黑横带间隔**，到点后 `G 0` + `X`。

为什么不用 laplog.py：那个是"跑一圈就停"（数到第 3 条黑横带自停）。
P8 要的是**连续绕圈**（椭圆闭环）⇒ 不能用"数到 N 条就停"的判据。

⚠️ 赛道文档两条纪律：
  · 椭圆离环线近 ⇒ **别在椭圆上做"故意推离黑线"的 P4 测试**（那要空地）
  · 手工赛道椭圆不圆（半径 14~20 波动）⇒ **速度上限由最紧那段决定**，测出的是"下界"
"""
import io
import json
import re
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


def bench_bitmap():
    """发 `G` 现读一次灰度，返回 (压线路数, 位图)。

    ⚠️⚠️ 为什么必须在起跑前查（2026-10-06 晚血的教训）：
      丢线停车后，车停在"偏出线"的姿态（车头歪、传感器在线的边上）。
      这时直接 `G 1` ⇒ **一上来就处于半丢线状态** ⇒ 几拍就攒够"反复 5 次" ⇒ 10 秒内崩。
      今晚多次把这种失败误判成"速度不行/代码不行"。
      ⇒ **每次测试前必须重新摆车**；这个函数就是那个"检查门"。"""
    n0 = len(lines())
    cmd("G")
    t0 = time.time()
    while time.time() - t0 < 4.0:
        time.sleep(0.3)
        for l in lines()[n0:]:
            m = re.search(r"压线通道数 = (\d+)", l)
            if m:
                m2 = re.search(r"位图\s*0x([0-9A-Fa-f]{2})", l)
                return int(m.group(1)), (int(m2.group(1), 16) if m2 else None)
    return None, None


def main():
    total = float(sys.argv[1]) if len(sys.argv) > 1 else 90.0
    v = float(sys.argv[2]) if len(sys.argv) > 2 else 0.45

    n, bm = bench_bitmap()
    print("起跑前灰度：压线 %s 路（位图 %s）" %
          (n, ("0x%02X" % bm) if bm is not None else "?"))
    if n is None or n == 0:
        print("🔴 **车现在不在线上**（压线 0 路）—— 请把它摆到赛道上（压着线、车头朝前）再跑。")
        print("   （直接跑的话，它会在 10 秒内因'丢线反复'崩掉 —— 今晚已经误判过好几次。）")
        return 2

    cmd("A C"); time.sleep(0.4)
    cmd("G S %.2f" % v); time.sleep(0.4)

    n0 = len(lines())
    t0 = time.time()
    cmd("G 1")
    print("开跑：速度 %.2f m/s，跑 %.0f 秒（车要在椭圆上、闭环）…" % (v, total))

    bands = 0        # 黑横带计数
    laps = []        # 到达每条带的时刻（用于算圈间隔）
    lost_ev = 0      # "丢线超过"事件
    relost_ev = 0    # "丢线反复"事件
    p4_ev = 0        # P4 自旋事件
    while time.time() - t0 < total:
        time.sleep(0.5)
        fresh = lines()[n0:]
        n0 += len(fresh)
        for l in fresh:
            s = l.split("RX")[-1].strip()
            if "第 " in s and "条黑横带" in s:
                bands += 1
                laps.append(time.time() - t0)
                print("  [%5.1fs] %s" % (time.time() - t0, s[:60]))
            if "丢线超过" in s:
                lost_ev += 1; print("  [%5.1fs] ⚠️ %s" % (time.time() - t0, s[:60]))
            if "追不回来" in s:
                relost_ev += 1; print("  [%5.1fs] ⚠️ %s" % (time.time() - t0, s[:60]))
            if s.startswith("TRK: P4 "):
                p4_ev += 1

    cmd("G 0"); time.sleep(0.3)
    cmd("X")
    d = tele()
    print("\n==== 结果（%.2f m/s，跑了 %.0f 秒）====" % (v, time.time() - t0))
    print("  黑横带（圈事件）: %d 次  ⇒ 约 %.1f 圈" % (bands, bands / 3.0))
    print("  丢线超时事件    : %d 次" % lost_ev)
    print("  丢线反复保护    : %d 次" % relost_ev)
    print("  P4 自旋事件     : %d 次" % p4_ev)
    if len(laps) >= 2:
        gaps = [laps[i + 1] - laps[i] for i in range(len(laps) - 1)]
        print("  事件间隔        : " + " ".join("%.1fs" % g for g in gaps))
    print("  里程            : %s / %s mm" % (d.get("distl"), d.get("distr")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
