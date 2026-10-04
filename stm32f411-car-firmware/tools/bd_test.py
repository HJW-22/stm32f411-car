#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""bd_test.py —— 针对"两个 JDY-31-SPP 配对口"逐个试：先连接、再发 K，最后数车的命令数。
判据：车的 web_debug 日志里出现 `OK  按键 raw=`（或命令计数 +N）⇒ 这条蓝牙路通了。
用法：python tools/bd_test.py COM10 COM12
"""
import sys
import time

import serial
import urllib.request
import json

CAR = 'http://127.0.0.1:8000'


def car_counts():
    """读车端 '收到命令=N 条'（走 WiFi 那条，与蓝牙无关）"""
    try:
        urllib.request.urlopen(urllib.request.Request(f'{CAR}/cmd', data=b'Q',
                                                      method='POST'), timeout=5).read()
    except Exception as e:
        return f'(Q 发不出去: {e})'
    time.sleep(0.9)
    try:
        st = json.loads(urllib.request.urlopen(f'{CAR}/state', timeout=5).read())
        line = st.get('last_line', '')
        return line
    except Exception as e:
        return f'(state 读不到: {e})'


def try_port(port, baud=9600):
    print(f'--- {port} @{baud} ---', flush=True)
    for attempt in range(1, 4):
        try:
            s = serial.Serial(port, baud, timeout=0.4, write_timeout=3.0)
        except Exception as e:
            print(f'  第 {attempt} 次打开失败：{type(e).__name__}: {e}', flush=True)
            time.sleep(1.2)
            continue
        print(f'  第 {attempt} 次打开成功', flush=True)
        try:
            time.sleep(0.3)
            s.reset_input_buffer()
            for i in range(3):
                s.write(b'K\r\n')
                s.flush()
                time.sleep(0.35)
            got = s.read(256)
            print(f'  写了 3 次 K；收到 {len(got)} 字节：{got[:80]!r}', flush=True)
        except Exception as e:
            print(f'  写失败：{type(e).__name__}: {e}', flush=True)
        finally:
            s.close()
        return True
    return False


def main():
    ports = sys.argv[1:] or ['COM10', 'COM12']
    print('先取一次车端基线 …', flush=True)
    print('  ', car_counts(), flush=True)
    for p in ports:
        try_port(p)
        print('  车端现在：', car_counts(), flush=True)
    print(flush=True)
    print('判断：车端出现 `按键 raw=` 或计数增长 ⇒ 那个口通了；否则这条蓝牙路还没建起来。')


if __name__ == '__main__':
    main()
