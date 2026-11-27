#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""lat_cmp.py —— 对比"下行链路"的延迟：WiFi(HTTP→桥接→TCP) vs 有线(COM7→DAP→无线→UART)

关键设计：**两条路的回执都从 WiFi/TCP 回来**（同一个介质），所以两者之差
只反映"下行"那一段的差别 —— 这正是遥控跟不跟手的根源之一。
（有线那条只有 TX 接过来了，RX 没接 ⇒ 回执回不来，所以只能这样比。）

用法：python tools\\lat_cmp.py COM7 115200 8
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import pathlib
import re
import sys
import time
import urllib.request

try:
    import serial
except ImportError:
    print('❌ 没装 pyserial')
    sys.exit(1)

port = sys.argv[1] if len(sys.argv) > 1 else 'COM7'
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200
n = int(sys.argv[3]) if len(sys.argv) > 3 else 8
LOG = pathlib.Path(__file__).resolve().parent / 'web_debug.log'


def wait_reply(pos, t0, timeout=1.0):
    while time.time() - t0 < timeout:
        with LOG.open('r', encoding='utf-8', errors='replace') as f:
            f.seek(pos)
            txt = f.read()
        m = re.search(r'\[(\d\d):(\d\d):(\d\d\.\d+)\].*OK  按键', txt)
        if m:
            t_log = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
            lt = time.localtime(t0)
            return (t_log - (lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec + (t0 % 1))) * 1000.0
        time.sleep(0.004)
    return None


s = serial.Serial(port, baud, timeout=0.05, write_timeout=2.0)
time.sleep(0.6)
wifi, wired = [], []
print(f'各发 {n} 条 K：一条走 WiFi(HTTP)，一条走 {port}；回执都从 WiFi 回')
for i in range(n):
    pos = LOG.stat().st_size
    t0 = time.time()
    urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:8000/cmd',
                                                  data=b'K', method='POST'), timeout=5).read()
    d = wait_reply(pos, t0)
    wifi.append(d)
    time.sleep(0.35)

    pos = LOG.stat().st_size
    t0 = time.time()
    s.write(b'K\r\n')
    s.flush()
    d = wait_reply(pos, t0)
    wired.append(d)
    time.sleep(0.35)
s.write(b'D +0.00 +0.00\r\n')
s.close()


def stat(name, xs):
    ok = [x for x in xs if x is not None]
    if not ok:
        print(f'  {name}: 全部超时')
        return None
    print(f'  {name}: 最小 {min(ok):.0f} / 中位 {sorted(ok)[len(ok)//2]:.0f} / 最大 {max(ok):.0f} ms'
          f'   样本 {["%.0f" % x if x else "miss" for x in xs]}')
    return sorted(ok)[len(ok) // 2]


print()
mw = stat('WiFi 下行 ', wifi)
md = stat('有线下行 ', wired)
if mw and md:
    print(f'\n⇒ 有线比 WiFi {"快" if md < mw else "慢"} {abs(md-mw):.0f} ms（中位对比）')
print('注：两者都含"车端处理 + 回执走 WiFi 上行"，差值只反映下行那段')
