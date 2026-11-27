#!/usr/bin/env python3
"""bt_scan.py —— 逐个 COM 口 × 波特率试"能不能写出去"，**带异常捕获、绝不卡住**。

为什么不用 bt_probe.py 了（2026-10-04 实测）：
    bt_probe.py 会**短听**车的遥测（每口 listen 0.4 s + 发 AT 再等 0.35 s），
    7 个口 × 2 个波特率 = 每次二十多秒，而且没有输出缓冲刷新 ⇒ 在管道里看起来像
    "卡住了"（实测跑了两分多钟没有一行输出）。
    这里改成：**只写不读**，每条 0.3 秒上限，并且每行都 flush。
    判据也换了：不要求收到回执 —— WiFi 在线时车的 printf 全走 TCP，
    蓝牙口本来就是**只写**的。写成功 + 日志里出现回显 = 通了。

用法：
    python tools/bt_scan.py             # 扫全部口 × 9600/115200
    python tools/bt_scan.py COM5        # 只试一个口

⚠️ 只发查询命令（`M W`），不会让轮子转。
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
    from serial.tools import list_ports
except ImportError:
    print('❌ 没装 pyserial')
    sys.exit(1)

BAUDS = (9600, 115200)
CMD = b'M W\r\n'      # 纯查询：回显里带"看门狗"，在 web_debug.log 里好认


def try_port(port: str, baud: int) -> tuple[bool, str]:
    t0 = time.time()
    try:
        s = serial.Serial(port, baud, timeout=0.05, write_timeout=0.6)
    except Exception as e:
        return False, f'打不开：{type(e).__name__}: {e}'
    try:
        time.sleep(0.15)
        try:
            s.reset_input_buffer()
        except Exception:
            pass
        try:
            s.write(CMD)
            s.flush()
        except Exception as e:
            return False, f'写失败：{type(e).__name__}: {e}'
        got = b''
        try:
            got = s.read(256)
        except Exception:
            pass
        dt = time.time() - t0
        txt = got.decode('utf-8', 'replace').strip().replace('\r', ' ').replace('\n', ' | ')
        return True, f'写入 OK（{dt*1000:.0f} ms）' + (f'  收到: {txt[:120]}' if txt else '  没收到字节（WiFi 在线时正常）')
    finally:
        try:
            s.close()
        except Exception:
            pass


def main() -> int:
    if len(sys.argv) > 1:
        ports = sys.argv[1:]
    else:
        ports = [p.device for p in list_ports.comports()]
    print(f'扫 {len(ports)} 个口 × {len(BAUDS)} 个波特率，命令 {CMD!r}（查询类，不会让轮子转）')
    print(flush=True)
    results = []
    for p in ports:
        desc = ''
        for info in list_ports.comports():
            if info.device == p:
                desc = info.description or ''
        for b in BAUDS:
            ok, msg = try_port(p, b)
            mark = '✅' if ok else '❌'
            print(f'  {mark} {p:6} @{b:<6} {msg}', flush=True)
            if ok:
                results.append((p, b))
    print(flush=True)
    if results:
        print('★ 能写出去的口：')
        for p, b in results:
            print(f'    {p} @{b}')
        print()
        print('下一步：确认是不是蓝牙那条路 —— 看 tools/web_debug.log 里有没有 `M W` 的回显')
        print('        （车收到就会回 `OK  指令看门狗 = …`；回执走 WiFi 那条，不走蓝牙）')
    else:
        print('❌ 一个口都写不出去。检查：① 车/蓝牙模块上电了吗 ② 手机/PC 跟 JDY-31 配对了吗')
        print('   （"蓝牙链接上的标准串行"要**配对成功**才能打开，没配对时是 ERROR_SEM_TIMEOUT）')
    return 0


if __name__ == '__main__':
    sys.exit(main())
