#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""bd_test.py —— 蓝牙 SPP 链路体检（判据用桥接日志，不靠 last_line）。

为什么这么写（2026-10-05 两次实测的教训）：
  ① 判据必须是**车端日志里出现 `OK  按键 raw=…`**（K 的回执）。
     读 /state 的 last_line 不行 —— 遥测每秒覆盖它，Q 的回执转眼就没了。
     ⇒ 这里直接看 tools/web_debug.log 的新增行（桥接把每条 RX 都写进去）。
  ② **打开端口后必须等几秒**：SPP 是"打开端口才开始建 RF 链路"的，实测开完 0.3 s
     就写，数据直接丢（车端计数不动）；而同一个口在车复位时却能收到 2925 字节。
     ⇒ 这里等 5 s 再写，并且写 3 次。

用法：
    python tools/bd_test.py                # 默认试 COM10 COM12
    python tools/bd_test.py COM10
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import os
import pathlib
import sys
import time

try:
    import serial
except ImportError:
    print('❌ 没装 pyserial')
    sys.exit(1)

LOG = pathlib.Path(__file__).resolve().parent / 'web_debug.log'
WAIT_LINK_S = 5.0          # 打开端口后等多久再写（等 RF 链路建立）


def log_tail_size():
    try:
        return LOG.stat().st_size
    except OSError:
        return 0


def new_lines(since):
    """读日志里 since 之后的新增行"""
    try:
        with LOG.open('r', encoding='utf-8', errors='replace') as f:
            f.seek(since)
            return f.read().split('\n')
    except OSError:
        return []


def test(port, baud=9600):
    print(f'--- {port} @{baud} ---', flush=True)
    mark = log_tail_size()
    try:
        s = serial.Serial(port, baud, timeout=0.3, write_timeout=3.0)
    except Exception as e:
        print(f'  ❌ 打不开：{type(e).__name__}: {e}', flush=True)
        return False
    print(f'  已打开，等 {WAIT_LINK_S:.0f} s 让 SPP 链路建起来 …', flush=True)
    try:
        time.sleep(WAIT_LINK_S)
        try:
            s.reset_input_buffer()
        except Exception:
            pass
        for i in range(3):
            try:
                s.write(b'K\r\n')
                s.flush()
            except Exception as e:
                print(f'  ❌ 第 {i+1} 次写失败：{type(e).__name__}: {e}', flush=True)
                return False
            time.sleep(0.4)
        try:
            got = s.read(512)
        except Exception:
            got = b''
        print(f'  写了 3 次 K；此口收到 {len(got)} 字节（蓝牙这条是只写的，收到 0 正常）', flush=True)
    finally:
        try:
            s.close()
        except Exception:
            pass

    time.sleep(1.2)
    lines = [l for l in new_lines(mark) if l.strip()]
    hits = [l for l in lines if '按键 raw=' in l]
    if hits:
        print('  ✅✅ 车端收到了！证据（车端日志）：', flush=True)
        for h in hits[:3]:
            print('      ' + h.strip()[:110], flush=True)
        return True
    print('  ❌ 车端日志里没有 `按键 raw=` ⇒ 这条蓝牙路还没通（车收不到 PC 的数据）', flush=True)
    tail = [l for l in lines if 'RX' in l][-2:]
    for t in tail:
        print('     车端最近: ' + t.strip()[:100], flush=True)
    return False


def main():
    ports = sys.argv[1:] or ['COM10', 'COM12']
    print(f'桥接日志：{LOG}', flush=True)
    ok_ports = []
    for p in ports:
        if test(p):
            ok_ports.append(p)
    print(flush=True)
    if ok_ports:
        print(f'★ 通了：{ok_ports[0]} —— 直接开车：', flush=True)
        print(f'    python tools\\bt_drive.py --port {ok_ports[0]} --baud 9600', flush=True)
    else:
        print('都没通。按顺序查：', flush=True)
        print('  ① Windows 里 JDY-31-SPP 是不是真配对成功（设置→蓝牙，显示"已连接"才算）', flush=True)
        print('  ② 模块是不是被手机占着（JDY-31 只允许一个连接）', flush=True)
        print('  ③ 模块 UART 波特率是不是 9600（不匹配 ⇒ 车只能收到 0x00 垃圾）', flush=True)
        print('  ④ 有线备选：CH340(COM3) 或烧录器串口(COM7) 直接接车上的蓝牙座', flush=True)


if __name__ == '__main__':
    main()
