"""
pc_tcp.py —— 电脑侧 TCP 服务器，对接小车的 WiFi 调试通道（ESP8266 透传）

小车上电后会主动连到 本机IP:8080（见固件 src/wifi_config.h），连上后：
  · 小车的 printf 全部从这里出来（带时间戳）
  · 你发过去的每一行，都会被小车当成命令执行（L / R / X / T / ?）

用法：
  python pc_tcp.py            # 后台模式：记录到 tcp_debug.log；命令从 tcp_cmd.txt 里读“新增的行”
  python pc_tcp.py -i         # 交互模式：直接在终端里敲命令，回车即发

命令（小车侧固件 v0.2）：
  L 0.3    左轮占空比 (-0.5 ~ +0.5)
  R -0.3   右轮占空比
  X        急停
  T        遥测开关（每秒一行）
  ?        帮助

v2: 用 select 同时盯着「监听口」和「当前连接」——
    旧连接半死（小车复位没发 FIN）时，新连接照样能被接进来。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import os
import select
import socket
import sys
import threading
from datetime import datetime

HERE = os.path.dirname(os.path.abspath(__file__))
LOG = os.path.join(HERE, 'tcp_debug.log')
CMDF = os.path.join(HERE, 'tcp_cmd.txt')
PORT = 8080

INTERACTIVE = ('-i' in sys.argv) or ('--interactive' in sys.argv)


def log(msg: str) -> None:
    ts = datetime.now().strftime('%H:%M:%S.%f')[:-3]
    line = f'[{ts}] {msg}'
    print(line, flush=True)
    try:
        with open(LOG, 'a', encoding='utf-8') as f:
            f.write(line + '\n')
    except OSError:
        pass


def stdin_reader(send_q: list) -> None:
    for raw in sys.stdin:
        s = raw.strip()
        if s:
            send_q.append(s)


def main() -> None:
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        srv.bind(('0.0.0.0', PORT))
    except OSError as e:
        log(f'!! 绑定 {PORT} 失败: {e}（端口被占用？先关掉另一个服务器）')
        return
    srv.listen(4)

    log(f'监听 0.0.0.0:{PORT}，等小车连进来…（{"交互模式" if INTERACTIVE else "后台模式"}）')
    if not INTERACTIVE:
        log(f'发命令：往 {os.path.basename(CMDF)} 里追加一行')

    send_q: list = []
    if INTERACTIVE:
        threading.Thread(target=stdin_reader, args=(send_q,), daemon=True).start()

    # 🔴 启动时先"记账"已有多少行：历史命令一律不重发。
    #    （否则每次小车重连，旧命令会被整批重放 —— 里面有电机命令就危险了）
    sent_from_file = 0
    if not INTERACTIVE and os.path.exists(CMDF):
        try:
            with open(CMDF, 'r', encoding='utf-8') as f:
                sent_from_file = len([l for l in f.read().splitlines() if l.strip()])
        except OSError:
            pass
    if sent_from_file:
        log(f'（历史命令 {sent_from_file} 条已忽略，只发本次新追加的）')

    conn = None
    buf = b''

    while True:
        watch = [srv] + ([conn] if conn else [])
        try:
            r, _, _ = select.select(watch, [], [], 0.2)
        except OSError:
            break

        # ---------- 新连接 ----------
        if srv in r:
            newc, addr = srv.accept()
            if conn is not None:
                log('（来了新连接，丢掉旧的半死连接）')
                try:
                    conn.close()
                except OSError:
                    pass
            conn = newc
            conn.setblocking(False)
            buf = b''
            # ⚠️ 这里【不要】把 sent_from_file 归零，否则历史命令会被重放
            log(f'*** 小车已连接 {addr[0]}:{addr[1]} ***')

        # ---------- 收数据 ----------
        if conn is not None and conn in r:
            try:
                data = conn.recv(4096)
            except (BlockingIOError, InterruptedError):
                data = b''
            except OSError as e:
                log(f'*** 接收异常: {e}')
                data = b''
                conn.close()
                conn = None
            if conn is not None:
                if not data:
                    log('*** 对端关闭连接 ***')
                    conn.close()
                    conn = None
                else:
                    buf += data
                    while b'\n' in buf:
                        line, buf = buf.split(b'\n', 1)
                        log('RX  ' + line.decode('utf-8', 'replace').rstrip('\r'))

        # ---------- 发命令 ----------
        if conn is not None:
            out = []
            if send_q:
                out += send_q[:]
                send_q.clear()
            if not INTERACTIVE and os.path.exists(CMDF):
                try:
                    with open(CMDF, 'r', encoding='utf-8') as f:
                        lines = [l.strip() for l in f.read().splitlines() if l.strip()]
                    if len(lines) > sent_from_file:
                        out += lines[sent_from_file:]
                        sent_from_file = len(lines)
                except OSError:
                    pass
            for s in out:
                try:
                    conn.sendall((s + '\r\n').encode())
                    log('TX  ' + s)
                except OSError as e:
                    log(f'*** 发送失败: {e}')
                    conn.close()
                    conn = None
                    break


if __name__ == '__main__':
    main()
