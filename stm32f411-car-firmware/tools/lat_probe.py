#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""lat_probe.py —— 量"手动遥控"的端到端延迟（用户："稍微有点不跟手"）。

做法：从串口发一条 `D`，同时记时间；然后盯桥接日志（web_debug.log），
      等车的 `OK  D  L=…` 回执出现 —— 两者之差 = 串口→车→printf→TCP→桥接 的总延迟。
      （车的回执走 WiFi/TCP；串口这边是只写的，所以用它当"车什么时候真的收到了"的探针。）

用法：python tools\\lat_probe.py COM7 115200 5     # 发 5 次，每次间隔 0.5 s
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

try:
    import serial
except ImportError:
    print('❌ 没装 pyserial')
    sys.exit(1)

port = sys.argv[1] if len(sys.argv) > 1 else 'COM7'
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200
n = int(sys.argv[3]) if len(sys.argv) > 3 else 5
LOG = pathlib.Path(__file__).resolve().parent / 'web_debug.log'

s = serial.Serial(port, baud, timeout=0.1, write_timeout=2.0)
time.sleep(0.5)
print(f'{port}@{baud} 已开。发 {n} 条 D，量"车什么时候收到"…')
lat = []
for i in range(n):
    duty = 0.30 + 0.02 * (i % 5)
    cmd = f'D +{duty:.2f} +{duty:.2f}'
    pos = LOG.stat().st_size
    t0 = time.time()
    s.write((cmd + '\r\n').encode())
    s.flush()
    got = None
    while time.time() - t0 < 1.5:
        with LOG.open('r', encoding='utf-8', errors='replace') as f:
            f.seek(pos)
            txt = f.read()
        m = re.search(r'\[(\d\d:\d\d:\d\d\.\d+)\].*OK  D', txt)
        if m:
            got = m.group(1)
            break
        time.sleep(0.01)
    if got:
        # 日志里是 HH:MM:SS.mmm，换算成今天的秒数比
        h, mi, sec = got.split(':')
        t_log = int(h) * 3600 + int(mi) * 60 + float(sec)
        lt = time.localtime(t0)
        t_send = lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec + (t0 % 1)
        d = (t_log - t_send) * 1000.0
        lat.append(d)
        print(f'  第 {i+1} 次 {cmd} → 回执 {got}  延迟 ≈ {d:.0f} ms')
    else:
        print(f'  第 {i+1} 次 {cmd} → 1.5 s 内没看到回执')
    time.sleep(0.5)
s.write(b'D +0.00 +0.00\r\n')
s.close()
if lat:
    print(f'\n延迟：最小 {min(lat):.0f} ms / 中位 {sorted(lat)[len(lat)//2]:.0f} ms / 最大 {max(lat):.0f} ms')
    print('（这段包含：串口→车、车解析、printf→TCP→桥接落盘。真正的"手感"还叠加电机起转）')
