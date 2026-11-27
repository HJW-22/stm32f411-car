#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""bt_listen.py —— 盯着某个 COM 口听 N 秒，看有没有字节进来。

为什么需要它：判断"蓝牙 RF 链路通没通"最硬的证据是**车主动说话时 PC 能不能收到**。
车的启动信息走 USART1（蓝牙座），所以「先开始听 → 复位车 → 看有没有字节」是决定性的。

用法：
    python tools/bt_listen.py COM10 25        # 听 COM10 共 25 秒
（然后另开一个终端/让我这边复位车）
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else 'COM10'
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0

try:
    s = serial.Serial(port, 9600, timeout=0.2)
except Exception as e:
    print(f'❌ 打不开 {port}: {type(e).__name__}: {e}', flush=True)
    sys.exit(1)

print(f'✅ {port} @9600 已打开，听 {secs:.0f} 秒 …（现在去复位车）', flush=True)
try:
    s.reset_input_buffer()
except Exception:
    pass
t0 = time.time()
got = b''
while time.time() - t0 < secs:
    try:
        chunk = s.read(4096)
    except Exception as e:
        print(f'读异常：{type(e).__name__}: {e}', flush=True)
        break
    if chunk:
        got += chunk
        print(f'  [+{time.time()-t0:5.1f}s] 收到 {len(chunk)} 字节：{chunk[:120]!r}', flush=True)
s.close()
print(f'--- 共收到 {len(got)} 字节 ---', flush=True)
if got:
    txt = got.decode('utf-8', 'replace')
    printable = sum(1 for c in txt if 32 <= ord(c) < 127 or c in '\r\n')
    zeros = sum(1 for b in got if b == 0)
    print('内容预览：', txt[:600].replace('\r', ' ').replace('\n', ' | '), flush=True)
    print(f'（可打印字符 {printable}/{len(got)}，0x00 {zeros}/{len(got)}）', flush=True)
    if zeros > len(got) * 0.9:
        print('⚠️ 几乎全是 0x00 ⇒ **不是数据**：对端没上电（或只靠烧录器的 3.3 V 半供电）时', flush=True)
        print('   TX 线被拉低，接收端就一直读到 0x00。先确认车**电池开着**、模块/串口线接对。', flush=True)
    elif printable > len(got) * 0.7:
        print('✅ 是可读文本 ⇒ 这条线（对端 TX → 本口 RX）是通的，方向/波特率都对', flush=True)
    else:
        print('🟡 有字节但不是可读文本 ⇒ 多半是**波特率不匹配**（车端 USART1 默认 9600）', flush=True)
else:
    print('❌ 一个字节都没收到 ⇒ 对端根本没在发（没上电 / TX 没接上 / 没在广播）', flush=True)
