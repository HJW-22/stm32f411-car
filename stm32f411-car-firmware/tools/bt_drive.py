#!/usr/bin/env python3
"""DAP 虚拟串口键盘遥控，使用 V D <左轮 m/s> <右轮 m/s> 设置双轮。

用法：
    python tools\bt_drive.py --port COM7 --baud 115200

W/S 前后，A/D 原地或行进中转向，Shift 前后加速。
起步、加速和转向直接提交轮速目标，由固件处理轮速斜坡。
W/S 交叠时以最后按下的方向为准，换向直接提交反向目标。
松手按斜坡降低目标轮速，到零时发 X，空闲不重复发命令。
Space 立即发 X，Z 立即发 D 0 0，Q 或 Esc 停车并退出。
启动、急停或归零后，须松开方向键才能重新给动力。

动力不变时默认每 300 ms 重复一帧，配合车端 1000 ms 指令看门狗。
车端保护锁只认中位解锁。WiFi 在线时回执走 TCP，默认不主动查询。
键盘采样为全局，切换窗口后按键仍有效。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import argparse
import ctypes
import re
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
# ctypes + user32.GetAsyncKeyState 读取全局物理按键状态。
if sys.platform != 'win32':
    print('❌ 这个工具用的是 Windows user32.GetAsyncKeyState，只能在 Windows 上跑')
    sys.exit(1)
_u32 = ctypes.windll.user32
_u32.GetAsyncKeyState.restype = ctypes.c_short
_u32.GetAsyncKeyState.argtypes = [ctypes.c_int]

VK = {'W': 0x57, 'A': 0x41, 'S': 0x53, 'D': 0x44, 'SHIFT': 0x10, 'SPACE': 0x20,
      'Q': 0x51, 'Z': 0x5A, 'ESC': 0x1B}
DIRECTION_KEYS = ('W', 'A', 'S', 'D')
NEUTRAL = (0.0, 0.0)
CONTROL_PERIOD = 0.02
DECEL_RATE = 1.5
DEFAULT_SPEED = 0.55
DEFAULT_FORWARD_SPEED = 0.65
DEFAULT_TURN = 0.13
DEFAULT_STEER = 0.306
CORNER_SPEED_RATIO = 0.76
MIN_CORNER_WHEEL_SPEED = 0.03  # 紧转时给内侧轮保留正向目标，m/s
MAX_STEER_RATIO = 0.50
MIN_MOVING_STEER_REFERENCE = 0.40  # 低速行进时计算半速差的基准，m/s
MAX_BASE_SPEED = 0.65
LEGACY_WHEEL_SPEED = 0.60
MANEUVER_WHEEL_SPEED = 0.65  # 倒车和转弯保留原单轮上限，m/s
MAX_WHEEL_SPEED = 0.75  # 固件 V D 的单轮速度上限，m/s
BOOST = 1.30
WHEEL_LIMIT_REPLY = re.compile(r'^ERR 用法: V D .*±(\d+(?:\.\d+)?)')


def down(name: str) -> bool:
    return bool(_u32.GetAsyncKeyState(VK[name]) & 0x8000)


def drive_direction(keys, previous_keys, direction):
    forward = 'W' in keys
    reverse = 'S' in keys
    if not forward or not reverse:
        return int(forward) - int(reverse)
    if 'W' not in previous_keys and 'S' in previous_keys:
        return 1
    if 'S' not in previous_keys and 'W' in previous_keys:
        return -1
    return direction


def ramp_motion(current, throttle, steering, speed, turn, steer_ratio, elapsed):
    """更新车体线速度和半速差。正半速差表示左转。"""
    base, steer = current
    # 全松手时保持当前轮速比例降到零。
    if not throttle and not steering:
        peak = abs(base) + abs(steer)
        if peak <= DECEL_RATE * elapsed:
            return NEUTRAL
        scale = 1 - DECEL_RATE * elapsed / peak
        return base * scale, steer * scale

    if not throttle:
        return 0.0, steering * turn
    if not steering:
        return throttle * speed, 0.0

    corner_speed = speed * CORNER_SPEED_RATIO
    steer_limit = max(0.0, corner_speed - MIN_CORNER_WHEEL_SPEED)
    steer_reference = max(corner_speed, MIN_MOVING_STEER_REFERENCE)
    # 倒车时车尾朝按键方向走，车头偏航与前进相反。
    steer = throttle * steering * min(steer_reference * steer_ratio, steer_limit)
    return throttle * corner_speed, steer


# ---------------------------------------------------------------- 主控
class BtDrive:
    def __init__(self, port: str, baud: int, speed: float, hb_ms: int,
                 turn: float, steer: float, q_s: float = 0.0, stop_n: int = 1,
                 wheel_limit: float | None = None, forward_speed: float | None = None):
        self.port = port
        self.baud = baud
        self.speed = max(0.20, min(MAX_BASE_SPEED, speed))
        self.forward_speed = self.speed if forward_speed is None else forward_speed
        self.turn = max(0.11, min(0.30, turn))
        self.steer = max(0.05, min(MAX_STEER_RATIO, steer))
        self.wheel_limit_override = wheel_limit
        self.wheel_limit = wheel_limit if wheel_limit is not None else LEGACY_WHEEL_SPEED
        self.reported_wheel_limit = None
        self.hb_ms = hb_ms
        self.q_s = q_s              # 问 Q 的间隔（秒）；0 = 不问
        self.stop_n = max(1, min(5, stop_n))   # 停车时连发几条 X（默认 1）
        self.last_x_at = float('-inf')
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

    def send(self, cmd: str, *, resync: bool = False) -> None:
        """发一条命令（永远以 \\r\\n 结尾 —— 固件按行切）"""
        if not self.ser:
            return
        prefix = '\r\n' if resync else ''
        frame = (prefix + cmd + '\r\n').encode('ascii')
        if self.ser.write(frame) != len(frame):
            raise serial.SerialException('串口命令未完整写出')
        self.tx_count += 1
        self.last_cmd = cmd
        self.last_cmd_at = time.monotonic()
        if cmd == 'X':
            self.last_x_at = self.last_cmd_at

    def probe_wheel_limit(self) -> None:
        if self.wheel_limit_override is not None:
            return
        # 少一个速度参数，只返回 V D 用法，不会设置电机目标。
        self.send('V D ?')
        deadline = time.monotonic() + 0.30
        while time.monotonic() < deadline:
            self.poll_rx()
            if self.reported_wheel_limit is not None:
                self.wheel_limit = self.reported_wheel_limit
                return
            time.sleep(0.01)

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
            limit = WHEEL_LIMIT_REPLY.match(t)
            if limit and float(limit[1]) > 0.0:
                self.reported_wheel_limit = min(MAX_WHEEL_SPEED, float(limit[1]))
                if self.reported_wheel_limit < self.wheel_limit:
                    self.wheel_limit = self.reported_wheel_limit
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
            if '保护 锁=' in t or t.startswith('OK  V D') or t.startswith('ERR'):
                self.q_pending = False

    # ---- 驾驶 ----
    def run(self) -> int:
        print(f'✅ 已打开 {self.port} @{self.baud}。')
        print('   WiFi 在线时，车端回执走 TCP。')
        motion = NEUTRAL
        wheel_speeds = NEUTRAL
        last_sent = None
        last_hb = last_q = last_draw = float('-inf')
        armed = space_prev = zero_prev = False
        boost_prev = False
        previous_keys = ''
        throttle = steering = 0
        result = 0
        try:
            self.send('X')
            time.sleep(0.1)
            self.probe_wheel_limit()
            last_step = time.monotonic()
            while not self.stop.is_set():
                now = time.monotonic()
                self.poll_rx()
                if down('ESC') or down('Q'):
                    break
                keys = ''.join(key for key in DIRECTION_KEYS if down(key))
                boost = down('SHIFT')
                boost_changed = boost != boost_prev
                boost_prev = boost
                space = down('SPACE')
                zero = down('Z')
                if space or zero:
                    if space and not space_prev:
                        self.hard_stop('空格')
                    elif zero and not zero_prev and not space:
                        self.send('D 0.00 0.00')
                    motion = wheel_speeds = NEUTRAL
                    last_sent = None
                    armed = False
                elif not keys:
                    armed = True
                space_prev, zero_prev = space, zero

                next_throttle = drive_direction(keys, previous_keys, throttle) if armed else 0
                next_steering = int('A' in keys) - int('D' in keys) if armed else 0
                drive_changed = next_throttle != throttle or next_steering != steering
                throttle = next_throttle
                steering = next_steering
                previous_keys = keys
                driving = bool(throttle or steering)
                elapsed = now - last_step
                if drive_changed or (throttle and boost_changed) or elapsed >= CONTROL_PERIOD:
                    last_step = now
                    if driving and motion == NEUTRAL and last_sent is None:
                        if now - self.last_x_at > 5.0:
                            self.send('X')
                    base_speed = self.forward_speed if throttle > 0 and not steering else self.speed
                    wheel_limit = self.wheel_limit
                    if throttle < 0 or steering:
                        wheel_limit = min(wheel_limit, MANEUVER_WHEEL_SPEED)
                    speed = min(wheel_limit, base_speed * (BOOST if boost else 1.0))
                    motion = ramp_motion(
                        motion, throttle, steering, speed,
                        self.turn, self.steer, min(elapsed, 2 * CONTROL_PERIOD),
                    )
                    base, steer = motion
                    # 同比缩放两轮，避免外轮超出协议限值时改变内外轮比例。
                    scale = max(1.0, (abs(base) + abs(steer)) / wheel_limit)
                    wheel_speeds = (base - steer) / scale, (base + steer) / scale
                    rounded = tuple(round(value * 1000) for value in wheel_speeds)
                    if rounded == (0, 0) and not driving:
                        if last_sent is not None:
                            self.hard_stop('松手')
                            motion = wheel_speeds = NEUTRAL
                            last_sent = None
                    elif rounded != last_sent or (now - last_hb) * 1000 >= self.hb_ms:
                        self.send(f'V D {rounded[0] / 1000:+.3f} {rounded[1] / 1000:+.3f}')
                        last_sent = rounded
                        last_hb = self.last_cmd_at

                if self.q_s > 0 and now - last_q >= self.q_s:
                    self.send('Q')
                    last_q = self.last_cmd_at
                if now - last_draw >= 0.1:
                    self.draw(keys, boost, wheel_speeds, armed)
                    last_draw = now
                time.sleep(0.005)
        except KeyboardInterrupt:
            pass
        except serial.SerialException as e:
            print(f'\n串口遥控中断：{e}')
            result = 1
        finally:
            try:
                self.hard_stop('退出', resync=result != 0)
            except serial.SerialException as e:
                print(f'\n退出时未能写入停车命令：{e}')
                result = 1
        print()
        return result

    def hard_stop(self, why: str, *, resync: bool = False) -> None:
        """停车：发 X（默认 1 条，`--stop-n` 可调）。

        🔴 原来固定连发 3 条（怕串口丢帧）。2026-10-05 用户："太多急停了,目前很稳定,
           不需要 3 条" ⇒ 默认改成 1 条。链路开始丢命令时再加回 3 条。
        """
        for attempt in range(self.stop_n):
            if attempt:
                time.sleep(0.06)
            # 写串口失败后，先结束可能留在车端缓冲里的半帧。
            self.send('X', resync=resync and attempt == 0)
        w = f'{self.stop_n} 次' if self.stop_n > 1 else '1 次'
        self.rx_lines.append(f'>> 停车（{why}）：已发 {w} X')
        del self.rx_lines[:-6]

    # ---- 屏显 ----
    def draw(self, keys, boost, wheel_speeds, armed) -> None:
        age = (time.monotonic() - self.last_cmd_at) if self.last_cmd_at else 0.0
        if self.lock is None:
            lock_txt = '未知（等 Q）'
        elif self.lock:
            lock_txt = '🔒 已上锁 —— 只认中位（松开按键即自动解锁）'
        else:
            lock_txt = '🔓 未锁'
        lines = [
            f'串口遥控 {self.port} @{self.baud}   前进目标 {min(self.forward_speed, self.wheel_limit):.2f} m/s   '
            f'单轮上限 {self.wheel_limit:.2f} m/s   看门狗 {self.wd_ms if self.wd_ms else "?"} ms',
            f'按键 [{keys or "-":<4}]  Shift={"YES" if boost else " - "}   '
            f'轮速目标 [L {wheel_speeds[0]:+.2f} / R {wheel_speeds[1]:+.2f} m/s]',
            '驾驶就绪' if armed else '松开方向键和停车键后可继续驾驶',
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
    ap = argparse.ArgumentParser(description='DAP 串口键盘遥控（需要支持 V D 的双轮闭环固件）')
    ap.add_argument('--port', default=None, help='COM 口，例 COM5')
    ap.add_argument('--baud', type=int, default=115200,
                    help='波特率，默认 115200（2026-10-05 定：固件 board.h 的 BT_BAUD 已改成 115200，'
                         '与 硬件手册 5.7 的"模块 115200"一致；两边不一致时一个字节都过不去）')
    ap.add_argument('--turn', type=float, default=DEFAULT_TURN,
                    help='原地转（只按 A/D）的单轮目标速度 m/s，默认 %(default).2f')
    ap.add_argument('--steer', type=float, default=DEFAULT_STEER,
                    help='行进中转向的差速参数，默认 %(default).3f，值越大转向越急')
    ap.add_argument('--stop-n', type=int, default=1,
                    help='松开/退出时连发几条 X（默认 1）。链路丢帧时改 3')
    ap.add_argument('--q', type=float, default=0.0,
                    help='每隔几秒问一次车的保护状态（Q，一次回 8 行）。默认 0 = 不问 —— '
                         'WiFi 在线时回执走 TCP，工具这边看不到，只会刷爆网页命令台')
    ap.add_argument('--speed', type=float,
                    help=f'覆盖前进/后退的基础目标，范围 0.20–{MAX_BASE_SPEED:.2f} m/s；'
                         f'省略时直线前进 {DEFAULT_FORWARD_SPEED:.2f}，倒车和转弯基准 {DEFAULT_SPEED:.2f}')
    ap.add_argument('--wheel-limit', type=float,
                    choices=(LEGACY_WHEEL_SPEED, MANEUVER_WHEEL_SPEED, MAX_WHEEL_SPEED),
                    help='手动指定已确认的车端速度上限，默认查询，收不到回执则用 0.60')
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
    speed = DEFAULT_SPEED if a.speed is None else a.speed
    forward_speed = DEFAULT_FORWARD_SPEED if a.speed is None else None
    d = BtDrive(a.port, a.baud, speed, a.hb, a.turn, a.steer, a.q, a.stop_n,
                a.wheel_limit, forward_speed)
    if not d.open():
        return 1
    return d.run()


if __name__ == '__main__':
    sys.exit(main())
