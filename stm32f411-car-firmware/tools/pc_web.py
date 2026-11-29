#!/usr/bin/env python3
"""
pc_web.py —— 小车网页控制台（电脑侧桥接服务）

  ┌ 浏览器 ──HTTP/SSE──┐
  │                    ├─ pc_web.py（本文件，纯标准库）──TCP──> 小车（ESP8266 透传）
  └────────────────────┘

  小车侧：上电后主动连到 本机IP:8080（见固件 src/wifi_config.h）
  浏览器：打开 http://127.0.0.1:8000

  端点：
    GET  /            → 网页（tools/web/index.html）
    GET  /events      → SSE 遥测/日志流
    GET  /state       → 当前状态快照（JSON）
    POST /cmd         → body 就是一行命令原文（如 "L 0.3"），转发给小车
    POST /raw         → 同 /cmd（别名）

  只用标准库，不需要 pip install 任何东西。
⚠️ 本服务只是"转发"——电机转不转完全取决于你发什么命令。
   网页默认是【锁定】状态，必须先点"解锁"才能驱动。
"""
import json
import os
import queue
import re
import socket
import sys
import threading
import time
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
WEB_DIR = os.path.join(HERE, 'web')
FIELD_RECORD_DIR = os.path.abspath(os.path.join(HERE, '..', '..', '记录'))
FIELD_RECORD_NAME = re.compile(r'\d{4}-\d{2}-\d{2}-赛道实测\.md')
LOG_FILE = os.path.join(HERE, 'web_debug.log')

CAR_PORT = 8080          # 小车连过来的端口（与 pc_tcp.py 一致，两者不能同时开）
WEB_PORT = 8000          # 浏览器访问端口

TELEM_RE = re.compile(
    # ================================================================
    # 🔴 字段顺序必须**与固件 printf 的顺序完全一致**（main.c 的 task_telem）。
    #
    #    2026-10-02 修：原来把 TOF 写在 YAW 前面，而固件实际是**先打 YAW 再打 TOF**，
    #    导致 `TOF` **永远匹配不上**（一直是 None）——
    #    网页上的测距扇形从来没画出来过，而且 YAW 后面的
    #    "° | TOF=472mm" 被整段当垃圾丢掉。
    #
    #    ⇒ 改固件或改这段时，**两边顺序要一起改**。
    #      固件顺序：... W=? [SPD ...] [堵转!] [IMU=ERR(n) | YAW=?]
    #                [AUTO=?] [TRK=?/0x??(丢线)] [TOF=??mm]
    # ================================================================
    r'\[\s*(?P<ms>\d+)\s*ms\]\s+VBAT=(?P<vbat>[\d.]+)\s*V\s+'
    r'L=(?P<l>[+-][\d.]+)\s+R=(?P<r>[+-][\d.]+)\s*\|\s*'
    r'encL=\s*(?P<encl>[+-]?\d+)\s+encR=\s*(?P<encr>[+-]?\d+)\s*\|\s*'
    r'KEY=(?P<key>\d+)\s*\|\s*W=(?P<wifi>\w+)'
    # 速度环开启时才有：SPD tgt=L/R act=L/R d=L/R
    r'(?:\s*\|\s*SPD tgt=(?P<stl>[+-][\d.]+)/(?P<str>[+-][\d.]+)'
    r'\s+act=(?P<sal>[+-][\d.]+)/(?P<sar>[+-][\d.]+)'
    r'\s+d=(?P<sdl>[+-][\d.]+)/(?P<sdr>[+-][\d.]+))?'
    # 堵转标志（固件打的是" | 堵转!"）
    r'(?:\s*\|\s*堵转!)?'
    # IMU 掉线时固件打 IMU=ERR(n)（⚠️ 是 IMU=ERR(-1)，有等号！），正常时打 YAW=+87°
    # 🔴 那个 **度符号 ° 必须吃掉**：不吃的话正则停在 "YAW=+87"，
    #    后面的 "° | TOF=..." 就永远匹配不上 —— TOF 一直是 None 的根因。
    r'(?:\s*\|\s*(?:IMU=ERR\((?P<imerr>-?\d+)\)|YAW=(?P<yaw>[+-][\d.]+)°?))?'
    # 避障状态机（开着才有）
    r'(?:\s*\|\s*AUTO=(?P<auto>\S+))?'
    # 巡线（开着才有）：TRK=偏差/位图(丢线)
    r'(?:\s*\|\s*TRK=(?P<trk>[+-][\d.]+)(?:/0x(?P<bm>[0-9A-Fa-f]{2}))?(?P<lost>\(丢线\))?)?'
    # 测距：TOF=123mm 或 TOF=--   ← 固件最后才打这个
    r'(?:\s*\|\s*TOF=(?P<tof>\d+|--)(?:mm)?)?'   # ⚠️ 必须连单位 mm 一起吃掉：DIST 紧跟在 "TOF=248mm" 后面，不吃 mm 正则就停在 248，DIST 组永远失配（"里程"空格子的真根因）
    # 🔴 2026-10-04 P1 里程：DIST=左mm/右mm   ← **固件里加在 TOF 之后**（末尾）
    #    为什么放末尾：这个正则是顺序敏感的，插在中间会让后面所有字段失配
    #    （TOF 就这么丢过一整轮）。加末尾 + 这里是可选组 ⇒ 老固件也照样匹配。
    r'(?:\s*\|\s*DIST=(?P<distl>-?\d+)/(?P<distr>-?\d+)mm)?'
)
KEY_RE = re.compile(r'\[KEY\]\s*(?P<from>\d+)\s*->\s*(?P<to>\d+)\s*\(raw=(?P<raw>\d+),\s*(?P<v>[\d.]+)\s*V\)')

_lock = threading.Lock()
_subs = []                # SSE 订阅者队列
_state = {
    'car_connected': False,
    'car_addr': None,
    'last_telem': None,       # 最近一条解析好的遥测
    'last_line': '',
    'last_rx': 0.0,
    'pending': 0,             # 🔴 已发出、还没收到回执的命令数（链路判死选阈值用）
    'car_stale': False,       # 🔴 2026-10-04：TCP 还在、但车已经不吭声了（见 link_liveness）
    'telem_off': False,       # 🔴 2026-10-05：遥测被 `T` 关掉了（车不再打周期行，≠ 链路死）
}
_car_sock = None

# ================================================================ 🔴 链路活性（2026-10-04 第五轮）
#  为什么必须有它 —— 一次实测事故（用户："刚连上就又执行了上一次的命令，转了一会"）：
#
#    WiFi 信号时有时无时，**TCP 连接在桥接这边看起来还是活的**（socket 没报错），
#    而命令写进去也不会立刻失败 ⇒ 全被 ESP 模块**积压在 TCP 缓冲里**，
#    等链路恢复后**一次性灌进 MCU 执行**。实测日志：
#      23:20:02 / 23:20:11  用户按键发 D ±0.60 · X（桥接 log 里 `TX` 有、`RX` 没有）
#      23:20:32             *** 小车断开 ***（TCP 自己超时，WinError 10060）
#      23:23:00             *** 小车已连接 ***
#      23:23:00.968         OK 急停                ← 2 分 49 秒前的命令，现在才执行
#      23:23:00.973         OK D L=+0.60 R=-0.60  ← 于是车原地转了一下
#
#  ⇒ 关键点：**命令和遥测走的是同一条链路** —— 车不吭声了，就说明命令也到不了。
#    所以判据很简单：**连续一段时间没收到车的任何一行 ⇒ 判链路不可用**。
#    ⚠️ 2026-10-06 用户改口径：判死**只用来提示 + 刷新页面状态**（打一行日志、
#       推 `{t:'car',stale:…}`），`send_to_car()` **不再拦任何命令** —— 理由见那里。
#       ⇒ 本节这套判死逻辑只负责"敲链路 + 广播"，不再决定哪条命令能不能发。
#
#  ⚠️⚠️ 阈值不能拍一个 500 ms 就完事 —— **这个坑我第一次就踩了**：
#     车**空闲**时遥测是 **1 Hz**，也就是每 1000 ms 才有一行 ⇒
#     500 ms 的阈值会**周期性地在两次遥测正中间误判**，实测刷成：
#         23:30:42.021 *** 链路哑了 ***
#         23:30:42.103 RX 遥测          ← 77 ms 后就来了
#         23:30:42.222 *** 链路恢复 ***
#         23:30:42.625 *** 链路哑了 ***   ← 又一轮
#     而真实链路故障的形状是"**连续好几秒一行都没有**"。
#  ⇒ 两个阈值（判据按 1 Hz 遥测的节拍来定，留足余量）：
#     · 空闲（没有未回执的命令）：**5 s** 一行都没有才算哑 —— 容纳四次遥测全丢
#     · 刚发过命令（有命令还没回执）：**0.8 s** —— 那段时间应该马上有回执，可以更严
#     ⚠️ 2026-10-06 起，这两个阈值**只决定"多久打那行提示 / 推 stale 事件"**（不拦命令），
#        所以宁可宽松；以前它决定"什么时候开始拒发"，才需要把窗口压到 0.8~2.5 s。
STALE_IDLE_MS = 5000     # 空闲判死阈值（🔴 2026-10-05 用户定：2500 → 5000）
STALE_BUSY_MS = 800      # 刚发过命令时的判死阈值
# ⚠️ 判据是"**有没有命令还没被回执**"（_state['pending']），不是"最近发过命令"：
#    发一条 Q 它 5 ms 就答完了，答完之后车是空闲的（遥测 1 Hz），
#    那时再用严阈值就会误报（我第二版就是这么错的）。
_last_stale_probe = 0.0

# 🔴 2026-10-05 实测事故（用户原话："怎么连不上了，在我点了遥测开关后？冷重启也不行"）：
#    `T` 把遥测关掉后，车**不再打 1 Hz 周期行** ⇒ 上一版的规则（"2.5 s 没收到行 = 死"）
#    立刻把链路判死；而当时的 send_to_car 又**把那条能把遥测开回来的 T 一起拦掉** ⇒ 自锁死，
#    页面只能显示"链路哑了"，重启桥接也没用（车那边遥测标志还是关的）。
#    当时的修正 ① 保留了下来：判死之前先**敲一下链路**（探针，无副作用、一行回执）——
#    车答了 ⇒ 链路活着（它只是"没主动说话"）⇒ 永远不判死；连敲几次都不响才算死。
#    ⚠️ 修正 ②（判死期间只放行 `B` 的名单 `STALE_ALLOW`）已在 2026-10-06 **删除**：
#       用户明确要求"网页命令畅通无阻" ⇒ 判死不拦任何命令，名单没有任何代码引用了。
#       ⚠️ 于是"命令被积压、重连后被回放"这层保护**不再由桥接承担**（用户说不要）；
#          收尾靠车端 1000 ms 看门狗（见 src/task.c）。
#    探针为什么仍选 `B`：无参形式是纯查询 ⇒ 任何状态都能用，**不会像 `T` 那样自己把链路弄哑**
#    （所以那个自锁死场景从根上消失了：遥测关着也能靠 `B` 把链路"叫醒"）。
PROBE_CMD = 'B'                # 读电池电压：无参纯查询、一行回执、任何状态都可用（判死时用来敲链路）
PROBE_EVERY_S = 2.0            # 判死窗口内每隔多久敲一次
PROBE_GIVEUP = 3               # 连敲不响几次才真判死
_probe_misses = 0


def _raw_send(text):
    """直接写车的 socket —— 只给"敲链路"这种无副作用探针用（不经过 send_to_car 的
    日志/事件/回执计数那一套；⚠️ 现在 send_to_car 已经**不拦任何命令**了，
    所以这里早就不是"绕开拦截"）。
    故意**不计入 pending**：探针的回执不是哪条命令的回执。"""
    with _lock:
        s = _car_sock
    if s is None:
        return False
    try:
        s.sendall((text.strip() + '\r\n').encode('utf-8', 'replace'))
        return True
    except OSError:
        return False


def link_liveness():
    """链路活性巡检：车不吭声超时 ⇒ 判死 + 广播给网页。
    ⚠️ 只在"TCP 还连着"时判（真断开有 car_thread 的 finally 处理）。"""
    global _last_stale_probe, _probe_misses
    now = time.time()
    with _lock:
        conn = _state['car_connected']
        last_rx = _state['last_rx']
        stale = _state['car_stale']
        pending = _state.get('pending', 0)
    if not conn or not last_rx:
        return
    threshold = STALE_BUSY_MS if pending > 0 else STALE_IDLE_MS
    silence_ms = (now - last_rx) * 1000.0
    dead = silence_ms > threshold

    if not dead:
        _probe_misses = 0
        if stale:
            with _lock:
                _state['car_stale'] = False
            log('*** 链路恢复：车又开始说话了 ***')
            broadcast({'t': 'car', 'connected': True, 'stale': False})
        return

    # 静默超时：**先敲一下再判死**（遥测关掉时车本来就不主动说话，但它是活的）
    if now - _last_stale_probe >= PROBE_EVERY_S:
        _last_stale_probe = now
        if _raw_send(PROBE_CMD):
            _probe_misses = min(_probe_misses + 1, PROBE_GIVEUP)   # 封顶：日志别出现"第 7/3 次"
            log(f'?? 静默 {silence_ms:.0f} ms ⇒ 敲链路 "{PROBE_CMD}"'
                f'（第 {_probe_misses}/{PROBE_GIVEUP} 次'
                f'{"，已判死，仍在敲" if _probe_misses >= PROBE_GIVEUP else ""}）')
    if _probe_misses < PROBE_GIVEUP:
        return
    if not stale:
        with _lock:
            _state['car_stale'] = True
        log(f'*** 链路哑了：{silence_ms:.0f} ms 没收到任何一行，敲了 {_probe_misses} 次也不回'
            f'（阈值 {threshold} ms，未回执命令 {pending} 条）'
            f'⇒ 只提示 + 刷新页面状态：**命令照发、一条都不拦**'
            f'（2026-10-06 用户口径："网页命令畅通无阻"）***')
        broadcast({'t': 'car', 'connected': True, 'stale': True})


def now_str():
    return datetime.now().strftime('%H:%M:%S.%f')[:-3]


def log(msg):
    line = f'[{now_str()}] {msg}'
    # 🔴 控制台编码：Windows 默认 GBK，遇到 'm/s²' 这类字符会抛 UnicodeEncodeError。
    #    这个异常如果发生在 car_thread 里会**整条监听线程死掉**（踩过一次：
    #    现象是"小车回完一条含 ² 的日志就再也连不上"，排查了很久）。
    try:
        print(line, flush=True)
    except UnicodeEncodeError:
        try:
            print(line.encode('gbk', 'replace').decode('gbk'), flush=True)
        except Exception:
            pass
    except Exception:
        pass
    try:
        with open(LOG_FILE, 'a', encoding='utf-8') as f:
            f.write(line + '\n')
    except OSError:
        pass


def broadcast(obj):
    """把一条 JSON 事件推给所有 SSE 订阅者。
    🔴 2026-10-02 加固：整个函数包一层 try。
       桥接是网页的唯一命脉 —— 它一死，网页就打不开（踩过一次）。
       宁可丢一条事件，也绝不让一个异常把服务带下去。"""
    try:
        dead = []
        for q in list(_subs):
            try:
                q.put_nowait(obj)
            except queue.Full:
                dead.append(q)
            except Exception:
                dead.append(q)
        for q in dead:
            try:
                _subs.remove(q)
            except ValueError:
                pass
    except Exception:
        pass


def send_to_car(text):
    """把一行命令发给小车；返回 (ok, 说明)

    🔴 2026-10-06（用户要求）：**网页的命令畅通无阻** —— 桥接**不因为"链路判死"拒发任何命令**。
       判死（空闲 5 s 没遥测 / 有命令未回执时 0.8 s）现在只做两件事：
         ① 打一行 `⚠️ 链路判死中，仍照发` 的日志；
         ② 由 link_liveness() 推事件，让网页刷新自己的状态（网页那侧还有它自己的闸门）。
       ⚠️ 历史背景（2026-10-04 曾经"判死就一条都不发，连停车命令也拒"）：链路不可用时 TCP 写
          **不会立刻报错**，命令会被 ESP 模块**积压**、等重连后回放 —— 那次实测里回放的第一条
          恰好是 X（它把保护锁解开了），紧接着的 D 就让车转了起来。这层保护用户明确说不要了。
       ⇒ 收尾由**车端 1000 ms 看门狗**负责（只认**串口**来的命令；车若在动，它早已触发并上锁）。
       ⚠️ 所以 `car_stale` / `last_rx` 在发送路径上**只用来打那行日志**，不再参与放行判断。"""
    global _car_sock
    with _lock:
        s = _car_sock
        stale = _state['car_stale']
        last_rx = _state['last_rx']
    if s is None:
        return False, '小车未连接'
    # 🔴 2026-10-06（用户要求）：**网页的命令畅通无阻** —— 桥接不再因为"判死"而拒发任何命令。
    #    判死（5 秒没遥测）只用来**提示**和刷新页面状态，不再拦命令。
    #    ⚠️ 所以"命令积压后被回放"这一层保护没有了（用户明确说不需要）。
    if stale:
        log(f'⚠️ 链路判死中，仍照发: {text.strip()}')
    try:
        s.sendall((text.strip() + '\r\n').encode('utf-8', 'replace'))
    except OSError as e:
        return False, f'发送失败: {e}'
    with _lock:
        _state['pending'] = _state.get('pending', 0) + 1   # 等它的回执
    log(f'TX  {text.strip()}')
    broadcast({'t': 'tx', 'line': text.strip(), 'ts': now_str()})
    return True, 'ok'


def car_thread():
    """监听 8080，等小车连进来；读到的每一行都解析+广播"""
    global _car_sock
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('0.0.0.0', CAR_PORT))
    srv.listen(2)
    log(f'等小车连进来：0.0.0.0:{CAR_PORT}')

    while True:
        try:
            conn, addr = srv.accept()
        except OSError:
            time.sleep(1)
            continue

        with _lock:
            old = _car_sock
            _car_sock = conn
            _state['car_connected'] = True
            _state['car_addr'] = f'{addr[0]}:{addr[1]}'

        # 🔴 2026-10-04 加：关掉 Nagle 算法。
        #    为什么：驾驶命令是**很小**的报文（"L 0.60" 只有 6 字节），
        #    Nagle 会把它们攒起来等前一个的 ACK；而车那边（ESP8266 透传）也会延迟 ACK，
        #    两者凑一起就是典型的 **40~200 ms 白等**，驾驶手感直接变"糊"。
        #    TCP_NODELAY = 有数据立刻发，不等。这条对流式遥测无影响，只帮小命令。
        try:
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except OSError:
            pass
        try:
            conn.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
        except OSError:
            pass

        if old is not None:
            try:
                old.close()
            except OSError:
                pass
        log(f'*** 小车已连接 {addr[0]}:{addr[1]} ***')
        broadcast({'t': 'car', 'connected': True, 'addr': _state['car_addr']})

        buf = b''
        try:
            while True:
                data = conn.recv(4096)
                if not data:
                    break
                buf += data
                while b'\n' in buf:
                    raw, buf = buf.split(b'\n', 1)
                    line = raw.decode('utf-8', 'replace').rstrip('\r')
                    # 🔴 一行解析出错绝不能弄死监听线程
                    try:
                        handle_car_line(line)
                    except Exception as e:
                        try:
                            log(f'!! 解析这行出错（已忽略）: {e}')
                        except Exception:
                            pass
        except OSError as e:
            log(f'*** 接收异常: {e}')
        finally:
            # 🔴 2026-10-02 修：**必须判断"这还是当前那条连接吗"**。
            #    原来只给 _car_sock 加了 `is conn` 判断，但
            #    `_state['car_connected'] = False` 是**无条件**执行的 ——
            #    于是"旧线程退出"会把**刚接上的新连接**也标成已断开，
            #    表现就是：小车明明连着、网页却显示未连接，而且旧 socket 泄漏
            #    （netstat 里能看到两条 ESTABLISHED）。
            with _lock:
                if _car_sock is conn:
                    _car_sock = None
                    _state['car_connected'] = False
            try:
                conn.close()
            except OSError:
                pass
            log('*** 小车断开 ***')
            broadcast({'t': 'car', 'connected': False})
            continue                                # 回到 accept，等下一辆车


def handle_car_line(line):
    if not line.strip():
        return
    _state['last_line'] = line
    _state['last_rx'] = time.time()
    # `T` 的回执（"OK  遥测 关/开"）：记住遥测是否被关掉 —— 关掉之后车不再打周期行，
    # 判死逻辑与提示都要靠这个标志（见 link_liveness / send_to_car）。
    if '遥测 关' in line:
        _state['telem_off'] = True
    elif '遥测 开' in line:
        _state['telem_off'] = False
    # 🔴 收到车的任何一行 ⇒ 之前发的命令就算有了回话（回到宽松阈值）。
    #    不精确匹配"哪条命令对哪行" —— 这里只要判"车还在不在"。
    if _state.get('pending', 0) > 0:
        _state['pending'] -= 1

    m = TELEM_RE.search(line)
    if m:
        d = m.groupdict()
        telem = {
            'ms': int(d['ms']), 'vbat': float(d['vbat']),
            'l': float(d['l']), 'r': float(d['r']),
            'encl': int(d['encl']), 'encr': int(d['encr']),
            'key': int(d['key']), 'wifi': d['wifi'],
        }
        if d.get('stl') is not None:          # 速度环开着才有这一段
            telem['spd'] = {
                'tgt':  [float(d['stl']), float(d['str'])],
                'act':  [float(d['sal']), float(d['sar'])],
                'duty': [float(d['sdl']), float(d['sdr'])],
            }
        if d.get('trk') is not None:           # 巡线开着才有
            telem['trk'] = float(d['trk'])
            telem['bm']  = int(d['bm'], 16) if d.get('bm') else 0
            telem['lost'] = bool(d.get('lost'))
        if d.get('tof') is not None:           # 测距
            telem['tof'] = None if d['tof'] == '--' else int(d['tof'])
        # 🔴 2026-10-04 修：DIST 一直在正则里（77 行），但**从来没进过 telem 字典** ——
        #    网页拿不到里程。P1 的 DIST= 白加了。顺序敏感的正则 + 漏赋值 = 静默丢字段。
        if d.get('distl') is not None:         # P1 里程：DIST=左/右mm
            telem['distl'] = int(d['distl'])
            telem['distr'] = int(d['distr'])
        if d.get('yaw') is not None:           # 航向角（度）
            telem['yaw'] = float(d['yaw'])
        if d.get('imerr') is not None:         # IMU 掉线（网页据此提示）
            telem['imerr'] = int(d['imerr'])
        if d.get('auto') is not None:          # 避障状态机状态名
            telem['auto'] = d['auto']
        _state['last_telem'] = telem
        broadcast({'t': 'telem', **telem})
        log('RX  ' + line)
        return

    m = KEY_RE.search(line)
    if m:
        broadcast({'t': 'key', **m.groupdict()})
        log('RX  ' + line)
        return

    broadcast({'t': 'line', 'line': line})
    log('RX  ' + line)


class Handler(BaseHTTPRequestHandler):
    server_version = 'CarWeb/1.0'

    def log_message(self, fmt, *args):
        pass                                  # 静音，避免刷屏（我们自己 log）

    # ---------------------------------------------------------------- 工具
    def _send(self, code, ctype, body: bytes):
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    # ---------------------------------------------------------------- GET
    def do_GET(self):
        path, _, query = self.path.partition('?')

        if path == '/field-profile':
            try:
                with os.scandir(FIELD_RECORD_DIR) as entries:
                    name = max((entry.name for entry in entries
                                if FIELD_RECORD_NAME.fullmatch(entry.name)
                                and entry.is_file(follow_symlinks=False)), default=None)
                if not name:
                    raise FileNotFoundError
                with open(os.path.join(FIELD_RECORD_DIR, name), encoding='utf-8-sig') as record:
                    profile = {'name': name, 'markdown': record.read()}
                self._send(200, 'application/json; charset=utf-8',
                           json.dumps(profile, ensure_ascii=False).encode('utf-8'))
            except FileNotFoundError:
                self._send(404, 'text/plain; charset=utf-8', '仓库没有赛道实测记录'.encode())
            except (OSError, UnicodeError):
                self._send(500, 'text/plain; charset=utf-8', '赛道实测记录无法读取'.encode())
            return

        # 🔴 2026-10-04：页面拆成两个文件（仪表盘 index.html / 调参台 tune.html）。
        #    ⚠️ 白名单：只服务 WEB_DIR 下的这几个名字，别让它变成任意文件读取。
        PAGES = ('/', '/index.html', '/tune.html', '/audit.html')
        if path in PAGES:
            name = path.lstrip('/') if path != '/' else 'index.html'
            fp = os.path.join(WEB_DIR, name)
            try:
                with open(fp, 'rb') as f:
                    self._send(200, 'text/html; charset=utf-8', f.read())
            except OSError:
                self._send(500, 'text/plain; charset=utf-8',
                           ('找不到 web/' + name).encode())
            return

        if path == '/ver':
            # 🔴 页面版本：把该页 <script data-ver="..."> 的值抽出来。
            #    网页每 5 秒问一次，不一致就提示刷新 —— 治"改了网页但浏览器跑旧脚本"。
            #    `?p=tune.html` 指定问哪一页（不传就是仪表盘）。
            name = 'index.html'
            for kv in query.split('&'):
                if kv.startswith('p='):
                    cand = kv[2:]
                    if cand in ('index.html', 'tune.html', 'audit.html'):
                        name = cand
            ver = '?'
            try:
                with open(os.path.join(WEB_DIR, name), encoding='utf-8') as f:
                    m = re.search(r'data-ver="([^"]+)"', f.read())
                    if m:
                        ver = m.group(1)
            except OSError:
                pass
            self._send(200, 'text/plain; charset=utf-8', ver.encode())
            return

        if path == '/state':
            self._send(200, 'application/json; charset=utf-8',
                       json.dumps(_state, ensure_ascii=False).encode())
            return

        if path == '/events':
            self.send_response(200)
            self.send_header('Content-Type', 'text/event-stream; charset=utf-8')
            self.send_header('Cache-Control', 'no-cache')
            self.send_header('Connection', 'keep-alive')
            self.end_headers()

            q = queue.Queue(maxsize=500)
            _subs.append(q)
            try:
                # 先发一个状态快照
                snap = {'t': 'state', **_state}
                self.wfile.write(f'data: {json.dumps(snap, ensure_ascii=False)}\n\n'.encode())
                self.wfile.flush()
                while True:
                    try:
                        obj = q.get(timeout=15)
                        # 🔴 json.dumps 与 write 都要单独保护：
                        #    编码异常（比如字符串里带奇怪的代理字符）如果逃出去，
                        #    会把整个连接线程带走；而线程一死，网页就一直转圈。
                        try:
                            payload = f'data: {json.dumps(obj, ensure_ascii=False)}\n\n'.encode()
                        except (TypeError, ValueError, UnicodeEncodeError):
                            continue
                        self.wfile.write(payload)
                        self.wfile.flush()
                    except queue.Empty:
                        self.wfile.write(b': ping\n\n')     # 心跳，防代理超时
                        self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            except Exception:
                # 兜底：任何意外都不许把连接线程带走（否则网页一直转圈）
                pass
            finally:
                try:
                    _subs.remove(q)
                except ValueError:
                    pass
            return

        self._send(404, 'text/plain; charset=utf-8', b'not found')

    # ---------------------------------------------------------------- POST
    def do_POST(self):
        path = self.path.split('?', 1)[0]
        n = int(self.headers.get('Content-Length') or 0)
        body = self.rfile.read(n).decode('utf-8', 'replace').strip() if n else ''

        if path in ('/cmd', '/raw'):
            if not body:
                self._send(400, 'application/json', b'{"ok":false,"msg":"empty"}')
                return
            # 一次可以发多行（用 \n 分隔）
            results = []
            for one in [x for x in body.splitlines() if x.strip()]:
                ok, msg = send_to_car(one)
                results.append({'cmd': one, 'ok': ok, 'msg': msg})
            self._send(200, 'application/json; charset=utf-8',
                       json.dumps({'ok': all(r['ok'] for r in results), 'results': results},
                                  ensure_ascii=False).encode())
            return

        self._send(404, 'text/plain; charset=utf-8', b'not found')


def probe_car(ip=None, port=None, cmd='AT'):
    """🔴 直连体检（2026-10-04 加）。

    为什么需要它：车连不上时**分不清是"车没来连"还是"我这边收不到"**。
    这个函数**反过来**：由 PC 主动去连车的 ESP 并问一条 AT，能区分三种情况：
      · TCP 连不上    ⇒ 车的 ESP 没在这个端口监听（卡在旧连接 / 没进透传）
      · 连上但不回执  ⇒ ESP 在，串口那头（MCU）没在收
      · 连上且回 OK   ⇒ 链路是好的，问题在 8080 那一侧

    ⚠️ 车同一时刻只认一条 TCP 连接，所以**要先停桥接**再用它，否则会抢。
       用法：python pc_web.py --probe [车的IP]
    """
    ip = ip or '192.168.6.50'
    port = port or CAR_PORT
    log(f'体检：尝试直连车 {ip}:{port} …')
    try:
        s = socket.create_connection((ip, port), timeout=4)
    except OSError as e:
        log(f'  ❌ TCP 连不上：{e}')
        log('  ⇒ 车的 ESP 没在这个端口监听（可能卡在旧连接，或没进透传）')
        return 1
    log('  ✅ TCP 连上了')
    try:
        s.settimeout(3)
        got = b''
        try:
            got = s.recv(4096)
        except socket.timeout:
            pass
        if got:
            log(f'  ✅ 收到车主动推的数据 {len(got)} 字节（遥测在流）：')
            log('     ' + got.decode('utf-8', 'replace').strip()[:200])
        else:
            log('  ⚠️ 3 秒内没收到车主动推的数据（遥测没在流）')
        s.sendall((cmd + '\r\n').encode())
        log(f'  已发 {cmd!r}，等回执 2 秒 …')
        try:
            r = s.recv(4096)
            if r:
                log('  ✅ 回执：' + r.decode('utf-8', 'replace').strip()[:200])
            else:
                log('  ⚠️ 连上了但没回执（ESP 在，串口那头可能没在收）')
        except socket.timeout:
            log('  ⚠️ 2 秒没回执')
    finally:
        try:
            s.close()
        except OSError:
            pass
    return 0


def liveness_thread():
    """每 200 ms 巡检一次链路活性（见 link_liveness 的说明）。
    ⚠️ 包一层 try：巡检绝不能把桥接带下去（桥接是网页的唯一命脉）。"""
    while True:
        try:
            link_liveness()
        except Exception:
            pass
        time.sleep(0.2)


def main():
    # 控制台强制 UTF-8，避免 GBK 编不出 '²' 之类的字符
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
        sys.stderr.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass
    if '--probe' in sys.argv:
        i = sys.argv.index('--probe')
        tip = sys.argv[i + 1] if len(sys.argv) > i + 1 else None
        sys.exit(probe_car(ip=tip))
    log('=' * 52)
    log(f'网页控制台启动：http://127.0.0.1:{WEB_PORT}')
    log(f'（小车请连到本机 {CAR_PORT} 端口；日志写到 {os.path.basename(LOG_FILE)}）')
    log('=' * 52)
    threading.Thread(target=car_thread, daemon=True).start()
    threading.Thread(target=liveness_thread, daemon=True).start()
    httpd = ThreadingHTTPServer(('0.0.0.0', WEB_PORT), Handler)
    httpd.daemon_threads = True
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        log('退出')


if __name__ == '__main__':
    main()
