#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""跑一圈 + 盯 P4（正式工具，一次一圈，绝不连环跑）

用法：
    python tools/laplog.py [超时秒] [--cal]

做的事：`A C` 清防撞锁存 → `X` 解锁 →（`--cal` 时先 `J C` 零偏标定，车静止 2.5 s）
        → `G 1` 起巡线 → 盯日志报"P4 / 一圈 / 为什么停"→ `G 0` + `X`。

⚠️ **每次烧录/上电后必须先 `--cal`**：`J C` 零偏标定**不持久**，
   未标定时航向恒 0 ⇒ P4 的角度判据失效、角速度闭环失真（实测直接停车报错）。

为什么单独做：P4 的验收要在**真跑**里看（离线摆车验证被用户否决：
地面有纵横地板缝 + 地面不平，自旋必然扫到假黑线）。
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
KEYS = ("P4 ", "丢线", "防撞]", "跑完一圈", "巡线 OFF")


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


def q_p4():
    """发 Q，回读 P4 行的 找到/失败 次数。"""
    n0 = len(lines())
    cmd("Q")
    t0 = time.time()
    while time.time() - t0 < 4.0:
        time.sleep(0.3)
        for l in lines()[n0:]:
            if ("P4 脱线找回" in l) and ("找到=" in l) and ("失败=" in l):
                s = l.split("RX")[-1]
                ok = int(s.split("找到=")[1].split()[0])
                fail = int(s.split("失败=")[1].split()[0])
                return ok, fail
    return None, None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    do_cal = "--cal" in sys.argv
    timeout = float(args[0]) if args else 70.0
    ok0, fail0 = q_p4()
    print("起始 P4：找到=%s 失败=%s" % (ok0, fail0))

    cmd("A C"); time.sleep(0.4)
    cmd("X");   time.sleep(0.4)
    if do_cal:
        print("→ J C 零偏标定（车必须静止，2.5 s）…")
        cmd("J C"); time.sleep(2.5)
        cmd("J R"); time.sleep(0.4)
        print("→ 已标定 + 航向清零（电机没动）")

    n0 = len(lines())
    t0 = time.time()
    cmd("G 1")
    events = []
    while time.time() - t0 < timeout:
        time.sleep(0.5)
        fresh = lines()[n0:]
        n0 += len(fresh)
        for l in fresh:
            s = l.split("RX")[-1].strip()
            if any(k in s for k in KEYS):
                events.append(s)
        if any(("跑完一圈" in e) or ("防撞]" in e) or ("丢线超过" in e) or ("追不回来" in e)
               or ("需要 IMU" in e) for e in events):
            break

    cmd("G 0"); time.sleep(0.3)
    cmd("X")
    dt = time.time() - t0
    d = tele()
    ok1, fail1 = q_p4()
    print("用时 %.1fs · 里程 %s/%s mm · 结束航向 %s°" %
          (dt, d.get("distl"), d.get("distr"), d.get("yaw")))
    print("结束 P4：找到=%s（本轮 +%s）失败=%s（本轮 +%s）" %
          (ok1, (None if None in (ok0, ok1) else ok1 - ok0),
           fail1, (None if None in (fail0, fail1) else fail1 - fail0)))
    print("---- 本轮事件（最多 25 行）----")
    for e in events[:25]:
        print("  ", e)
    if not events:
        print("   （什么事件都没有 —— 车可能没动/没连上）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
