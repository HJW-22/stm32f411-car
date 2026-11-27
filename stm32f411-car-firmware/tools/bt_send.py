#!/usr/bin/env python3
"""bt_send.py —— 从蓝牙口发一条**查询类**命令，用来验证"蓝牙链路通不通"。

为什么需要它（而不是直接跑 bt_drive.py）：
    bt_drive.py 是键盘遥控（**会让轮子转**）。要确认"哪个 COM 口 + 哪个波特率"
    只需要发一条查询命令 —— 失败了没有代价，成功了还能看到车的回执
    （回执会经 WiFi 出现在 tools/web_debug.log 里，那就是"车收到了"的铁证）。

用法：
    python tools/bt_send.py COM5 9600 "Q"        # 发一条 Q
    python tools/bt_send.py COM5 9600 "M W"      # 也可以发别的**查询**命令

⚠️ 只发查询命令。别拿它发 L/R/D/V/G 1/A 1 —— 那些会让轮子转。
⚠️ WiFi 在线时车的 printf 全走 TCP ⇒ 蓝牙这边**看不到回执**，这是正常的；
   要确认收到没有，看 tools/web_debug.log 里有没有出现这条命令的回显。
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


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    port = sys.argv[1]
    baud = int(sys.argv[2]) if len(sys.argv) > 2 else 9600
    cmds = sys.argv[3:] or ['Q']

    # 只放行查询类命令（防止手滑把车开起来）
    for c in cmds:
        head = c.strip().upper()[:1]
        if head in ('L', 'R', 'V', 'G', 'A', 'F', 'Y', 'N') or c.strip().upper().startswith('D '):
            print(f'⛔ 拒绝发送运动命令「{c}」（这个脚本只用来验证链路）')
            return 2

    try:
        s = serial.Serial(port, baud, timeout=0.05, write_timeout=0.5)
    except Exception as e:
        print(f'❌ 打不开 {port} @{baud}：{e}')
        return 1

    try:
        time.sleep(0.2)
        s.reset_input_buffer()
        for c in cmds:
            n = s.write((c + '\r\n').encode('ascii'))
            print(f'→ 已写 {n} 字节: {c!r}  ({port} @{baud})')
            time.sleep(0.35)
        # 收 1 秒（WiFi 在线时这里是空的）
        got = b''
        t0 = time.time()
        while time.time() - t0 < 1.0:
            got += s.read(512)
        if got:
            print('← 蓝牙收到：')
            print('   ' + got.decode('utf-8', 'replace').replace('\r', ' ').replace('\n', ' | ')[:400])
        else:
            print('← 蓝牙没收到任何字节（WiFi 在线时是正常的：printf 走 TCP）')
        print()
        print('下一步：去 tools/web_debug.log 里看刚才那几条命令的回显 ——')
        print('        出现了 ⇒ 车收到了 ⇒ 这个口/波特率就是蓝牙那条路。')
    finally:
        s.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
