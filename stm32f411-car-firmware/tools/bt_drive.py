#!/usr/bin/env python3
"""bt_drive.py —— 键盘遥控（带心跳 + 原子双轮 + 中性优先解锁）

🔴 2026-10-05 定：**驾驶通道 = 无线烧录器（DAP）的虚拟串口 COM7**，不经过 ESP/WiFi。
   蓝牙模块（JDY-31 / COM10）**已取消**，不再作为驾驶通道（见 `看板/待办.md`）。
   ⚠️ WiFi 只用来调试（遥测 / 网页 / 调参）—— 它允许慢响应，驾驶不用它。

为什么要有它（而不是继续用网页）：
    网页那条路要经过 WiFi + ESP 透传，实测"发糊"（重连时主循环被卡住 1~2 秒）。
    串口是**直连 USART1**，不经过 ESP，链路短、延迟确定 —— 现场手动遥控用它更稳。

🔴 三条必须先知道的事实（都是踩出来的）：

  ① **WiFi 在线时，车的 printf 全走 TCP** ⇒ 串口这条口是**只写**的：
     你发什么它都照做，但**看不到回执**（OK/ERR/看门狗那几行全跑去网页了）。
     ⇒ 所以这个工具：显示的全是"**我发了什么**"，车的状态靠**主动问 `Q`** 拿
        （`Q` 的最后一行有 `保护 锁=ON/OFF`）。

  ② 车上现在有 **neutral-first 保护锁**：看门狗（默认 1000 ms 收不到"给动力"的**串口**命令）
     或 TCP 断开触发后，车会斜坡停车并上锁，**只认中位**（`X` 或 `L 0` + `R 0`）。
     ⇒ 本工具：**刚按下键先补一条 `X`**（万一车还锁着，动力命令会被拒），
        然后按 `D <l> <r>` 开车；**松开发 `X`**（停车 + 解锁）；空闲什么都不发。

     🔴 2026-10-05 改（用户："这网页的命令台怎么在传"）：原来空闲每 100 ms 发一条
        `D 0 0`、每秒还发一次 `Q` ⇒ 车的回执把网页命令台刷爆（`Q` 一次回 8 行）。
        其实**都不需要**：车静止时占空比=0，而看门狗只查"占空比/速度环目标非零"
        ⇒ 它根本不会触发；WiFi 在线时车的 printf 全走 TCP，`Q` 的回执这边也看不到。
  ③ **松手发 X**（默认 **1 条**，`--stop-n` 可调）。原来固定连发 3 条是为了防串口丢帧；
     2026-10-05 用户实测："太多急停了,目前很稳定,不需要 3 条" ⇒ 有线链路稳，1 条足够。
     ⚠️ 如果哪天链路开始抖（丢命令），把它加回去：`--stop-n 3`。

  ④ **按着键时也不是每条都发**：占空比**变了才发**（手感不变），没变就只按
     `--hb`（默认 **300 ms**）重复一条来喂狗 ⇒ 网页上的行数少 10 倍。
     🔴 车上看门狗 **1000 ms、且只认串口**（用户 2026-10-05 定）⇒ 300 ms 有 3.3 倍余量。
     驾驶只有这一条链路 ⇒ 看门狗是唯一的失控保护，别把这个值调大。

用法：
    python tools\\bt_drive.py --port COM7 --baud 115200   # ★ 默认用法（DAP 虚拟串口，已实测可用）
    python tools\\bt_drive.py --port COM7 --speed 0.5      # 键盘速度（占空比，默认 0.6）
    python tools\\bt_drive.py --port COM7 --turn 0.45      # 原地转速度（默认 0.50）
    python tools\\bt_probe.py                              # 哪天要换口/换波特率，用它扫

按键：
    W / S      前进 / 后退
    A / D      左转 / 右转（原地转，速度 = --turn，默认 0.50）
    W+A / W+D  前进中左 / 右转（转弯力度 = --steer，默认 0.25）
    Shift      加速（×1.6）
    Space      急停（发 X，硬停）
    Q          退出（退出时按 --stop-n 发 X，默认 1 条）
    Z          归零（发 D 0 0）

⚠️ 安全：这个工具会让轮子转。发车前先确认车是架空还是落地、前方净空多少。
   固件侧还有 CMD_DUTY_MAX（wifi_config.h）兜底，现在是 1.0f（**不要再提"落地跑之前应改成 0.5"**：
那会把本工具的前进 0.60 压到 0.50、Shift 的 0.96 也压到 0.50 —— 2026-10-05 用户决定保持 1.0）。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import argparse
import ctypes
import sys
import threading
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    print('❌ 没装 pyserial。装：python -m pip install pyserial')
    sys.exit(1)

# ---------------------------------------------------------------- 键盘（不装 pynput）
# ctypes + user32.GetAsyncKeyState：物理按键状态，**不受焦点影响**（窗口没激活也能开），
# 但也因此：切到别的窗口时它仍然在动 —— 所以窗口失焦/退出一定要把 X 发出去。
if sys.platform != 'win32':
    print('❌ 这个工具用的是 Windows user32.GetAsyncKeyState，只能在 Windows 上跑')
    sys.exit(1)
_u32 = ctypes.windll.user32
_u32.GetAsyncKeyState.restype = ctypes.c_short
_u32.GetAsyncKeyState.argtypes = [ctypes.c_int]

VK = {'W': 0x57, 'A': 0x41, 'S': 0x53, 'D': 0x44, 'SHIFT': 0x10, 'SPACE': 0x20,
      'Q': 0x51, 'Z': 0x5A, 'ESC': 0x1B}


def down(name: str) -> bool:
    return bool(_u32.GetAsyncKeyState(VK[name]) & 0x8000)


# ---------------------------------------------------------------- 主控
class BtDrive:
    def __init__(self, port: str, baud: int, speed: float, hb_ms: int,
                 turn: float, steer: float, q_s: float = 0.0, stop_n: int = 1):
        self.port = port
        self.baud = baud
        self.speed = max(0.30, min(1.0, speed))   # 低于 0.30 过不了电机死区 0.42 太多
        # 🔴 原地转（只按 A/D）单独一个速度：用户实测"用 speed 当转速太快"。
        #    下限 0.42 是电机死区（低于它轮子不转），上限 0.70 防止原地搓胎。
        self.turn = max(0.42, min(0.70, turn))
        # 🔴 前进+转向（W+A / W+D）的**差速比例**：用户反馈原来的 0.4 偏快。
        #    差速 = 2 × steer × 速度；默认 0.25 ⇒ 速度 0.60 时差速 0.30
        #    （对比：原地转差速 = 2 × turn = 1.00）⇒ 前进转力度约为原地转的 30%。
        self.steer = max(0.05, min(0.50, steer))
        self.hb_ms = hb_ms
        self.q_s = q_s              # 问 Q 的间隔（秒）；0 = 不问
        self.stop_n = max(1, min(5, stop_n))   # 停车时连发几条 X（默认 1）
        self.last_x_at = 0.0        # 最近一次发 X 的时刻（避免按下时重复补 X）
        self.ser = None
        self.tx_count = 0
        self.last_cmd = ''          # 最后一条发出去的命令
        self.last_cmd_at = 0.0      # 发出去的时刻
        self.rx_lines = []          # 车的回话（WiFi 在线时基本是空的）
        self.lock = None            # None = 还不知道；True/False 来自 Q
        self.wd_ms = None
        self.q_pending = False
        self.stop = threading.Event()
        self._rx = bytearray()

    # ---- 串口 ----
    def open(self) -> bool:
        try:
            self.ser = serial.Serial(self.port, self.baud, timeout=0.02,
                                     write_timeout=0.5)
        except Exception as e:
            print(f'❌ 打不开 {self.port} @{self.baud}：{e}')
            print('   先跑 python tools\\bt_probe.py 确认口和波特率（JDY-31 出厂 9600）')
            return False
        time.sleep(0.15)
        try:
            self.ser.reset_input_buffer()
        except Exception:
            pass
        return True

    def send(self, cmd: str) -> None:
        """发一条命令（永远以 \\r\\n 结尾 —— 固件按行切）"""
        if not self.ser:
            return
        try:
            self.ser.write((cmd + '\r\n').encode('ascii', 'ignore'))
        except Exception as e:
            self.rx_lines.append(f'!! 写串口失败：{e}')
            return
        self.tx_count += 1
        self.last_cmd = cmd
        self.last_cmd_at = time.time()

    # ---- 收（车可能主动说话；WiFi 在线时是空的，但不能不读，否则缓冲会满）----
    def poll_rx(self) -> None:
        if not self.ser:
            return
        try:
            n = self.ser.in_waiting
            if n:
                self._rx.extend(self.ser.read(n))
        except Exception:
            return
        while b'\n' in self._rx:
            line, _, rest = bytes(self._rx).partition(b'\n')
            self._rx = bytearray(rest)
            t = line.decode('utf-8', 'replace').strip()
            if not t:
                continue
            self.rx_lines.append(t)
            del self.rx_lines[:-6]
            if '保护 锁=' in t:
                self.lock = '锁=ON' in t
                if '看门狗=' in t:
                    try:
                        self.wd_ms = int(t.split('看门狗=')[1].split('ms')[0])
                    except Exception:
                        pass
            if '保护 锁=' in t or t.startswith('OK  D') or t.startswith('ERR'):
                self.q_pending = False

    # ---- 驾驶 ----
    def keys_to_duty(self):
        thr = (1 if down('W') else 0) - (1 if down('S') else 0)
        st = (1 if down('A') else 0) - (1 if down('D') else 0)   # +1 = 左转
        v = min(1.0, self.speed * (1.6 if down('SHIFT') else 1.0))
        if thr != 0:
            # 🔴 2026-10-05 修正（用户实测："w+d 同时是左转，w+a 同时是右转"）：
            #    **左轮快 = 车往右转**（巡线也是这个约定：线偏右 ⇒ 左轮加速）。
            #    原来写的是 +0.4*st / -0.4*st ⇒ 符号反了，按 D 反而左转。
            l = thr * v - self.steer * st * v
            r = thr * v + self.steer * st * v
        elif st != 0:
            t = self.turn       # 原地转速度（--turn，默认 0.45）
            l, r = -t * st, t * st
        else:
            return None
        return (max(-1.0, min(1.0, l)), max(-1.0, min(1.0, r)))

    def run(self) -> int:
        print(f'✅ 已打开 {self.port} @{self.baud}。')
        print('   ⚠️ WiFi 在线时蓝牙口是**只写**的：看不到车的回执，'
              '状态靠每 1 s 主动问 Q。')
        # 开场先把中位补上：万一是上次留下的非零占空比 / 车还锁着，这一条正好解锁
        self.send('X')
        time.sleep(0.1)
        if self.q_s > 0:            # 只有明确要求才问（默认不问，见 --q）
            self.send('Q')
        self.last_hb = 0.0
        self.last_q = 0.0
        self.last_duty = None       # 上一次发出去的占空比（变了才发）
        self.held_prev = False
        try:
            while not self.stop.is_set():
                now = time.time()
                self.poll_rx()

                if down('ESC') or down('Q'):
                    break
                if down('SPACE'):
                    self.hard_stop('空格')
                    while down('SPACE'):
                        time.sleep(0.02)
                if down('Z'):
                    self.send('D 0.00 0.00')
                    while down('Z'):
                        time.sleep(0.02)

                duty = self.keys_to_duty()
                held = duty is not None

                # ---- 松手的那一刻：X 连发 3 次（停车 + 解锁）----
                if self.held_prev and not held:
                    self.hard_stop('松开')
                    self.last_duty = None

                # ---- 刚按下：补一条 X（万一车还锁着，动力命令会被拒）
                #      但 5 秒内刚发过 X（比如上一个动作是松手停车）就跳过，别刷屏 ----
                if held and not self.held_prev and self.last_duty is None:
                    if (now - self.last_x_at) > 5.0:
                        self.send('X')
                        self.last_x_at = now
                    self.last_duty = duty

                if held:
                    # 占空比**变了立刻发**（手感不变）；没变就按 --hb 重复喂狗
                    if duty != self.last_duty:
                        self.send(f'D {duty[0]:+.2f} {duty[1]:+.2f}')
                        self.last_duty = duty
                        self.last_hb = now
                    elif (now - self.last_hb) * 1000.0 >= self.hb_ms:
                        self.last_hb = now
                        self.send(f'D {duty[0]:+.2f} {duty[1]:+.2f}')

                # ---- 空闲时**什么都不发**（原来每 100 ms 一条 D 0 0，把网页刷爆了）----
                if self.q_s > 0 and (now - self.last_q) >= self.q_s:
                    self.last_q = now
                    self.send('Q')

                self.held_prev = held
                self.draw(duty, held)
                # 🔴 2026-10-05：20 ms → 5 ms。用户反馈"稍微有点不跟手"；实测
                #    （tools/lat_cmp.py）有线下行中位 32 ms，其中"车端处理 + 回执上行"
                #    就占 25~30 ms ⇒ 链路本身只有几 ms，能省的就是这个采样周期。
                time.sleep(0.005)
        except KeyboardInterrupt:
            pass
        finally:
            self.hard_stop('退出')
        print()
        return 0

    def hard_stop(self, why: str) -> None:
        """停车：发 X（默认 1 条，`--stop-n` 可调）。

        🔴 原来固定连发 3 条（怕串口丢帧）。2026-10-05 用户："太多急停了,目前很稳定,
           不需要 3 条" ⇒ 默认改成 1 条。链路开始丢命令时再加回 3 条。
        """
        for _ in range(self.stop_n):
            self.send('X')
            time.sleep(0.06)
        self.last_x_at = time.time()
        w = f'{self.stop_n} 次' if self.stop_n > 1 else '1 次'
        self.rx_lines.append(f'>> 停车（{why}）：已发 {w} X')
        del self.rx_lines[:-6]

    # ---- 屏显 ----
    def draw(self, duty, held) -> None:
        age = (time.time() - self.last_cmd_at) if self.last_cmd_at else 0.0
        if self.lock is None:
            lock_txt = '未知（等 Q）'
        elif self.lock:
            lock_txt = '🔒 已上锁 —— 只认中位（松开按键即自动解锁）'
        else:
            lock_txt = '🔓 未锁'
        keys = ''.join(k for k in ('W', 'A', 'S', 'D') if down(k)) or '-'
        if held:
            want = f'L {duty[0]:+.2f} / R {duty[1]:+.2f}'
        else:
            want = '中位'
        lines = [
            f'蓝牙遥控 {self.port} @{self.baud}   速度 {self.speed:.2f}   '
            f'看门狗 {self.wd_ms if self.wd_ms else "?"} ms',
            f'按键 [{keys:<4}]  Shift={"YES" if down("SHIFT") else " - "}   '
            f'期望 [{want}]',
            f'车端保护：{lock_txt}',
            f'最后一条命令：{self.last_cmd or "(还没发)"}   —— **{age:.1f} 秒前**'
            f'   已发 {self.tx_count} 条',
            '按 W/A/S/D 开车 · Shift 加速 · Space 急停 · Z 归零 · Q 退出',
            '车的回话（WiFi 在线时这里是空的，属正常）：',
        ] + [f'  {t[:110]}' for t in self.rx_lines[-4:]]
        out = '\n'.join(lines)
        # 只清屏、不走 ANSI 光标控制：Windows Terminal / cmd 都稳
        print('\033[2J\033[H' + out, flush=True)


def pick_port() -> str:
    ports = [p.device for p in list_ports.comports()]
    print('可用的 COM 口：')
    for p in list_ports.comports():
        print(f'  {p.device:6} {p.description}')
    print('\n用 --port 指定（通常是"蓝牙链接上的标准串行"那个）。'
          '不确定就先跑：python tools\\bt_probe.py')
    return ports[0] if ports else 'COM5'


def main() -> int:
    ap = argparse.ArgumentParser(description='JDY-31 蓝牙键盘遥控（带心跳 + 原子双轮 + 中性优先）')
    ap.add_argument('--port', default=None, help='COM 口，例 COM5')
    ap.add_argument('--baud', type=int, default=115200,
                    help='波特率，默认 115200（2026-10-05 定：固件 board.h 的 BT_BAUD 已改成 115200，'
                         '与 硬件手册 5.7 的"模块 115200"一致；两边不一致时一个字节都过不去）')
    ap.add_argument('--turn', type=float, default=0.50,
                    help='原地转（只按 A/D）的占空比，默认 0.50（死区 0.42，别低于它）')
    ap.add_argument('--steer', type=float, default=0.25,
                    help='前进中转向（W+A / W+D）的差速比例，默认 0.25；'
                         '差速 = 2×steer×--speed，调大转得急（原来是 0.4，偏快）')
    ap.add_argument('--stop-n', type=int, default=1,
                    help='松开/退出时连发几条 X（默认 1）。链路丢帧时改 3')
    ap.add_argument('--q', type=float, default=0.0,
                    help='每隔几秒问一次车的保护状态（Q，一次回 8 行）。默认 0 = 不问 —— '
                         'WiFi 在线时回执走 TCP，工具这边看不到，只会刷爆网页命令台')
    ap.add_argument('--speed', type=float, default=0.60,
                    help='前进/后退的占空比（键盘速度），默认 0.60；原地转看 --turn')
    ap.add_argument('--hb', type=int, default=300,
                    help='按住键不放时重复发同一条的周期 ms，默认 **300**（用户 2026-10-05 定）。'
                         '固件看门狗 1000 ms ⇒ 3.3 倍余量（连丢 2 帧也不会误停）。'
                         '🔴 车上的看门狗**只认串口**这条线（WiFi 一刀切死、不喂狗）'
                         '⇒ 这个值就是"串口驾驶"的心跳，别调大')
    a = ap.parse_args()

    if not a.port:
        pick_port()
        return 2

    print('⚠️ 这个工具会让轮子转。先确认：车是架空还是落地？前方净空多少？')
    print('   （固件侧 CMD_DUTY_MAX 保持 1.0：改成 0.5 会把 0.60/0.96 一起压到 0.50）')
    d = BtDrive(a.port, a.baud, a.speed, a.hb, a.turn, a.steer, a.q,
                getattr(a, 'stop_n', 1))
    if not d.open():
        return 1
    return d.run()


if __name__ == '__main__':
    sys.exit(main())
