#!/usr/bin/env python3
"""
bt_probe.py —— 找出"JDY-31 蓝牙是哪个 COM 口 + 哪个波特率能通"

为什么要有它：
    `Q B` 能把车的蓝牙波特率切成 9600/115200，但**前提是先知道 PC 这边该用哪个
    COM 口、哪个波特率**。手上的 JDY-31 有俩、其中一个改过波特率，
    靠猜是浪费时间的 —— 直接扫：每个 COM 口 × 每个波特率，看谁能收到数据、谁能回 OK。

判据（在车已上电、WiFi 不通的前提下 —— WiFi 通时 printf 走 TCP，串口是安静的）：
    · **收到 `VBAT=` 的遥测行** ⇒ 波特率对了（车的 printf 正走 USART1）
    · **发 `AT` 收到 `OK`**     ⇒ 链路双向通，这就是蓝牙口

用法：
    python bt_probe.py              # 扫全部 COM 口 × 9600/115200
    python bt_probe.py COM5         # 只试一个口

⚠️ 只读不写固件，不会让轮子转（只发 AT / Q / E 这种查询命令）。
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
    import serial.tools.list_ports  # noqa: F401
except ImportError:
    print('❌ 没装 pyserial。装：python -m pip install pyserial')
    sys.exit(1)

BAUDS = (115200, 9600)
# 只发**查询类**命令，绝不发会让轮子转的（L/R/V/G/A/Y/F）
PROBE_CMDS = (b'AT\r\n', b'Q\r\n')     # 注意：Q 会回状态，但不驱动电机


def try_port(port, baud, listen=0.4):
    """快速试一个口。

    ⚠️ 时间必须短 —— 3 个口 × 2 个波特率，每个拖 2 秒就是 12 秒，
       2026-10-04 就是因此让命令看起来像卡死。这里压到每口 < 1 秒。
    """
    try:
        s = serial.Serial(port, baud, timeout=0.15)
    except Exception as e:
        return None, f'打不开({e.__class__.__name__})'
    try:
        time.sleep(0.12)                 # 等口稳定
        s.reset_input_buffer()

        # ① 短听：车在主动推遥测吗？（WiFi 不通时 printf 走 USART1）
        got = b''
        t0 = time.time()
        while time.time() - t0 < listen:
            got += s.read(512)

        # ② 发一条 AT，看回不回（AT 是查询，不会驱动电机）
        s.write(b'AT\r\n')
        t0 = time.time()
        while time.time() - t0 < 0.35:
            got += s.read(512)
        return got.decode('utf-8', 'replace').strip(), None
    finally:
        try:
            s.close()
        except Exception:
            pass


def main():
    if len(sys.argv) > 1:
        ports = [sys.argv[1]]
    else:
        ports = [p.device for p in serial.tools.list_ports.comports()]
        if not ports:
            ports = ['COM4', 'COM5', 'COM7']      # 本机已知的三个

    print(f'扫 {len(ports)} 个 COM 口 × {len(BAUDS)} 个波特率')
    print(f'口令: {[c.strip().decode() for c in PROBE_CMDS]}（都是查询类，不会让轮子转）')
    print()
    hit = []
    for p in ports:
        for b in BAUDS:
            txt, err = try_port(p, b)
            if err:
                print(f'  {p} @{b:<6} — {err}')
                continue
            if not txt:
                print(f'  {p} @{b:<6} — 静默（没数据、没回执）')
                continue
            ok = 'OK' in txt
            tele = 'VBAT=' in txt
            mark = '✅' if (ok or tele) else '⚠️'
            print(f'  {mark} {p} @{b:<6} — 收到 {len(txt)} 字符'
                  f'{" [遥测流]" if tele else ""}{" [回 OK]" if ok else ""}')
            print('        ' + txt.replace('\r', ' ').replace('\n', ' | ')[:220])
            if ok or tele:
                hit.append((p, b))
    print()
    if hit:
        print('★ 找到了：')
        for p, b in hit:
            print(f'    {p} @ {b} bps')
        print()
        print('下一步：如果车当前是 115200 而你连的是 9600 那个模块，')
        print('        用 115200 那条发  Q B 0   把车切成 9600；或反之。')
    else:
        print('❌ 没找到。检查：① 车上电了吗 ② 蓝牙配对了吗 ③ 模块是不是 128000 或其它档')


if __name__ == '__main__':
    main()
