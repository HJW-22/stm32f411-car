#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""跑一圈就退出（正式工具）

用法：
    python tools/laprun.py <kp> <kd> [速度] [超时秒]

只做一件事：**跑一圈，报"用时 / 里程 / 为什么停"，然后退出**。
绝不连环跑 —— 下一圈必须由人把车放回起点再手动调用。

每一步都必要（都是实车踩出来的）：
  · `A C`  —— 清防撞锁存。`s_wall_stop` 一旦置 1，`task_steer()` 直接 return
              ⇒ **车一动不动**，而且只在锁存那一刻打印一次，看起来像"车坏了"。
  · `X`    —— 解锁（丢线停车后会上锁，不解锁给不了动力）。
  · `G K`  —— 设 kp/kd（运行时可改，不用重烧）。
  · `G S`  —— 设基础速度；**转向限幅会自动跟成 0.9×速度**（见 track.c）。
  · `O M`  —— 里程清零，方便看"停在哪一米"。
  · `G 1`  —— 起巡线；`G 0` + `X` 收尾。

停止原因会打印车端原话：`跑完一圈` / `丢线超过 …ms` / `丢线反复 N 次` / `[防撞] …`。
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
STOP_KEYS = ("跑完一圈", "丢线超过", "追不回来", "防撞]")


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
    return len(io.open(LOG, encoding="utf-8", errors="replace").read().splitlines())


def tail(n0):
    return io.open(LOG, encoding="utf-8", errors="replace").read().splitlines()[n0:]


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    kp, kd = float(sys.argv[1]), float(sys.argv[2])
    v = float(sys.argv[3]) if len(sys.argv) > 3 else 0.25
    timeout = float(sys.argv[4]) if len(sys.argv) > 4 else 75.0

    cmd("A C"); time.sleep(0.4)      # 清防撞锁存（不做的话车根本不动）
    cmd("X"); time.sleep(0.4)        # 解锁
    cmd("G K %.2f %.2f" % (kp, kd)); time.sleep(0.2)
    cmd("G S %.2f" % v); time.sleep(0.2)
    cmd("O M"); time.sleep(0.2)

    n0 = lines()
    t0 = time.time()
    cmd("G 1")
    why = "?? 超时（还在跑？）"
    while time.time() - t0 < timeout:
        time.sleep(1.0)
        hits = [l for l in tail(n0) if any(k in l for k in STOP_KEYS)]
        n0 += len(tail(n0))
        if hits:
            why = hits[-1].split("RX  ")[-1].strip()
            break
        sp = tele().get("spd") or {}
        if (sp.get("act") or [1])[0] == 0 and time.time() - t0 > 4:
            why = "?? 停了但没有原因行"
            break
    dt = time.time() - t0
    d = tele().get("distl")
    cmd("G 0"); time.sleep(0.3)
    cmd("X"); time.sleep(0.2)
    print("kp=%.2f kd=%.2f v=%.2f | %.1f s | 里程 %s mm | %s" % (kp, kd, v, dt, d, why))
    return 0


if __name__ == "__main__":
    sys.exit(main())
