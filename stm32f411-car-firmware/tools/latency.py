#!/usr/bin/env python3
"""
latency.py —— 量"网页发命令 → 车收到并回执"的真实往返延迟

为什么要这个工具：
    2026-10-04 驾驶手感发糊（WASD 有明显延迟），但**没有可信的测量**。
    我先用 PowerShell 从 web_debug.log 里算时间差，结果每次采样要重读
    7.7 MB 的日志文件 ⇒ 测出来的 600 ms 全是**文件 IO 时间**，不是链路延迟。
    错得离谱，所以单独写这个。

怎么测（不碰日志文件）：
    1. 订阅 /events（SSE 实时流）
    2. 发一条 L 0.5
    3. 在 SSE 里等车回执的 "OK  L=+0.50 ..."
    4. 记两个时刻之差

测的是**完整往返**：本脚本 → HTTP → pc_web.py → TCP → ESP8266 → 车
                              → 回执原路返回 → SSE → 本脚本
这正是人手感的延迟。

用法：
    python latency.py            # 各测 15 次（遥测 ON / OFF 各一组）
    python latency.py 25         # 各测 25 次

⚠️ 会让轮子每次转约 0.25 秒。**车要架空，或确认周围有净空。**
⚠️ 中途用 Ctrl+C 可以停；脚本结束前会发 X 停车。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import json
import statistics
import sys
import threading
import time
import urllib.request

BASE = 'http://127.0.0.1:8000'
N = int(sys.argv[1]) if len(sys.argv) > 1 else 15

_acks = []                 # 收到回执的时刻（perf_counter）
_lock = threading.Lock()


def post(cmd, timeout=5):
    req = urllib.request.Request(BASE + '/cmd', data=cmd.encode(),
                                 method='POST')
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode())


def sse_reader():
    """后台线程：订阅 /events，把所有含 OK  L=+0.50 的行记下时刻"""
    with urllib.request.urlopen(BASE + '/events', timeout=None) as r:
        for raw in r:
            line = raw.decode('utf-8', 'replace')
            if not line.startswith('data: '):
                continue
            try:
                m = json.loads(line[6:])
            except ValueError:
                continue
            if m.get('t') == 'line' and 'OK' in m.get('line', '') and 'L=+0.50' in m.get('line', ''):
                with _lock:
                    _acks.append(time.perf_counter())


def measure(label, n):
    """发 n 次，每次量 发送→回执"""
    with _lock:
        _acks.clear()
    lat = []
    for _ in range(n):
        post('X')
        time.sleep(0.2)
        with _lock:
            _acks.clear()
        t0 = time.perf_counter()
        post('L 0.5')
        deadline = t0 + 2.0
        got = None
        while time.perf_counter() < deadline:
            with _lock:
                if _acks:
                    got = _acks[0]
                    break
            time.sleep(0.002)
        if got:
            lat.append((got - t0) * 1000.0)
        time.sleep(0.15)
    if not lat:
        print(f'  {label}: 没量到')
        return
    lat_s = sorted(lat)
    print(f'  {label}: n={len(lat)}  '
          f'最小 {lat_s[0]:.0f}  '
          f'中位 {statistics.median(lat):.0f}  '
          f'P90 {lat_s[int(len(lat_s)*0.9)] if len(lat_s) > 2 else lat_s[-1]:.0f}  '
          f'最大 {lat_s[-1]:.0f}  ms')
    return lat_s


def main():
    print(f'往返延迟测量（各 {N} 次）—— 量的是 HTTP→车→回执 全链路')
    print()
    th = threading.Thread(target=sse_reader, daemon=True)
    th.start()
    time.sleep(1.0)                     # 等 SSE 连上

    post('F 0'); time.sleep(0.4)        # 关自动往返
    post('A C'); time.sleep(0.2)        # 解防撞锁
    post('X');   time.sleep(0.4)

    # 🔴 遥测一定要恢复！
    #    2026-10-04 踩过：脚本中途被打断 / 异常退出时，"关遥测"那一步生效了，
    #    但后面的"恢复"没跑到 ⇒ **网页上电压/测距/转速全空**，用户以为车坏了。
    #    所以整段测量套 try/finally，**无论怎么退出都恢复遥测 + 停车**。
    telemetry_off = False
    try:
        print('=== 遥测 ON（默认，1 Hz 在抢串口）===')
        measure('遥测 ON ', N)

        post('T'); time.sleep(0.6)      # 关 1 Hz 遥测
        telemetry_off = True
        print('=== 遥测 OFF ===')
        measure('遥测 OFF', N)
    finally:
        if telemetry_off:
            try:
                post('T')               # 恢复遥测
                time.sleep(0.3)
            except Exception as e:
                print(f'⚠️ 恢复遥测失败：{e} —— 请手动发一次 T')
        try:
            post('X')
        except Exception:
            pass
        print()
        print('已恢复遥测并停车。')


if __name__ == '__main__':
    main()
