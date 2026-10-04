#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""bt_listen.py —— 盯着某个 COM 口听 N 秒，看有没有字节进来。

为什么需要它：判断"蓝牙 RF 链路通没通"最硬的证据是**车主动说话时 PC 能不能收到**。
车的启动信息走 USART1（蓝牙座），所以「先开始听 → 复位车 → 看有没有字节」是决定性的。

用法：
    python tools/bt_listen.py COM10 25        # 听 COM10 共 25 秒
（然后另开一个终端/让我这边复位车）
"""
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
    print('内容预览：', txt[:600].replace('\r', ' ').replace('\n', ' | '), flush=True)
    print('✅ 有字节 ⇒ 模块→PC 这条 RF 链路是通的（那问题就只在"PC→模块"或者波特率）', flush=True)
else:
    print('❌ 一个字节都没收到 ⇒ 模块根本没在跟 PC 说话（未配对 / 连到别的设备 / 没在广播）', flush=True)
