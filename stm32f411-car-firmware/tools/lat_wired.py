#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""lat_wired.py —— 量**有线遥控这条链路**的往返延迟（用户："稍微有点不跟手"）。

前提：**桥接停掉**（这样车的 printf 走 USART1 = 同一条线，回执才回得来；
      WiFi 在线时回执走 TCP，这条口是只写的，量不到）。

做法：发一条 `K`（读按键，不动轮子），量到收到 `OK  按键 …` 为止。
      这段 = PC→无线DAP→车 → 车解析 → 车 printf→DAP→PC，**不含**WiFi/TCP，
      正是"遥控跟不跟手"的那一段（再叠加电机起转 ~50 ms）。

用法：
    ① 先停桥接（我这边 job_kill，或你关掉 pc_web.py）
    ② python tools\\lat_wired.py COM7 115200 10
    ③ 记得把桥接起回来
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import sys
import time

try:
    import serial
except ImportError:
    print('❌ 没装 pyserial')
    sys.exit(1)

port = sys.argv[1] if len(sys.argv) > 1 else 'COM7'
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200
n = int(sys.argv[3]) if len(sys.argv) > 3 else 10

s = serial.Serial(port, baud, timeout=0.05, write_timeout=2.0)
time.sleep(1.0)
print(f'{port}@{baud} 已开，发 {n} 条 K，量往返延迟（前提：桥接已停）…')
lat = []
for i in range(n):
    try:
        s.reset_input_buffer()
    except Exception:
        pass
    t0 = time.time()
    s.write(b'K\r\n')
    s.flush()
    buf = b''
    while time.time() - t0 < 1.0:
        try:
            chunk = s.read(256)
        except Exception:
            chunk = b''
        if chunk:
            buf += chunk
            if b'\xe6\x8c\x89\xe9\x94\xae' in buf or b'OK' in buf:   # "按键" 或 OK
                lat.append((time.time() - t0) * 1000.0)
                break
        else:
            time.sleep(0.001)
    else:
        lat.append(None)
    time.sleep(0.25)
s.close()

print('  样本(ms):', ['%.0f' % x if x else 'miss' for x in lat])
ok = [x for x in lat if x]
if ok:
    print('  最小 %.1f / 中位 %.1f / 最大 %.1f ms' % (min(ok), sorted(ok)[len(ok) // 2], max(ok)))
    print('  ⚠️ 还要叠加电机起转（机械）≈ 50~100 ms —— 那部分改不了（死区 0.42 以下不动）')
else:
    print('  一条都没量到：桥接是不是还开着？（开着的话回执走 TCP，这条口收不到）')
