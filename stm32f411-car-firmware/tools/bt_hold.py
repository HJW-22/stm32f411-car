#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""bt_hold.py —— 把蓝牙 SPP 口**保持打开** N 秒（= 保持 RF 链路连接），方便做硬件判定。

为什么需要它：2026-10-05 查明「配对/链路」和「数据能不能到车」是两件事 ——
  开着 COM10 时 Windows 里那个 JDY-31-SPP 会变成"已连接"（链路真通），
  但车端一条命令都收不到 ⇒ 问题在**模块↔车那一段**（接线 / 模块 UART 波特率 / AT 模式），
  或者 **PC 连的根本不是车上那个模块**。

用它做的两个判定（都在本工具运行期间进行）：
  ① **车上模块的灯**：JDY-31 未连接时闪烁、连接后常亮 ⇒ 常亮说明连的就是它
  ② **把车上模块拔下来**：链路立刻变"未连接" ⇒ 连的是车上那个；
     链路**照样**是"已连接" ⇒ PC 连的是另一个模块（车里那个没配对过）

用法：
    python tools\\bt_hold.py COM10 45        # 保持 45 秒（期间去做上面两个判定）
    python tools\\bt_hold.py COM10 45 --send # 顺便每 3 秒发一条 K（看车端有没有反应）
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

port = sys.argv[1] if len(sys.argv) > 1 else 'COM10'
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 45.0
also_send = '--send' in sys.argv

try:
    s = serial.Serial(port, 9600, timeout=0.2)
except Exception as e:
    print(f'❌ 打不开 {port}: {type(e).__name__}: {e}')
    sys.exit(1)

print(f'✅ {port} @9600 已打开，保持 {secs:.0f} 秒（现在 Windows 里那个 JDY-31-SPP 应该是"已连接"）')
print('   请同时看：① 车上模块的灯是常亮还是闪  ② 拔掉车上模块，看"已连接"会不会消失')
t0 = time.time()
n = 0
try:
    while time.time() - t0 < secs:
        time.sleep(1.0)
        if also_send and int(time.time() - t0) % 3 == 0:
            try:
                s.write(b'K\r\n')
                s.flush()
                n += 1
            except Exception as e:
                print(f'  写失败：{type(e).__name__}: {e}')
        if int(time.time() - t0) % 10 == 0:
            print(f'  …已保持 {time.time()-t0:.0f} s（发过 {n} 条 K）')
finally:
    s.close()
    print('已关闭端口（链路会在几秒后回到"未连接"）')
