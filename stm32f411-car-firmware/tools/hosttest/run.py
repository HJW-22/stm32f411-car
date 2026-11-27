#!/usr/bin/env python3
"""run.py —— 编译并运行"命令层"主机测试（host_cmd_test.c + **原封不动**的 src/cmd.c）

为什么要有它：
    固件没法在 PC 上跑，但 **cmd.c 那一层是纯逻辑**（解析 / 上锁 / 喂狗 / 斜坡状态机）。
    把 src/cmd.c 原样编进来跑，就能在烧录上车之前把分支钉死 ——
    这次改动的风险全在逻辑（漏一条"给动力"的旁路、解锁条件写松了），不在硬件。

为什么要"镜像一份 src/"：
    C 的 `#include "board.h"` 会**先找包含者自己所在的目录** ⇒ 只要 cmd.c / track.h 在
    src/ 里，`-I` 给再多桩也盖不住 src/board.h。
    所以这里把 src/ 拷一份到临时目录，再用桩覆盖 board.h / wifi_config.h，在**镜像**上编译。
    ⚠️ 镜像里的 .c/.h 一字未改（只换了那两个桩）。

用法：
    python tools/hosttest/run.py
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import filecmp
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.abspath(os.path.join(HERE, '..', '..'))       # stm32f411-car-firmware/
SRC = os.path.join(FW, 'src')
MIRROR = os.path.join(HERE, '_mirror')
OUT = os.path.join(HERE, '_hosttest.exe')

CC = os.environ.get('HOST_CC', 'gcc')
STUBS = ('board.h', 'wifi_config.h')      # ← 这两个用 tools/hosttest/include 里的桩


def build_mirror():
    if os.path.isdir(MIRROR):
        shutil.rmtree(MIRROR)
    os.makedirs(MIRROR)
    n = 0
    for name in sorted(os.listdir(SRC)):
        if not name.endswith(('.c', '.h')):
            continue
        shutil.copy2(os.path.join(SRC, name), os.path.join(MIRROR, name))
        n += 1
    for name in STUBS:                     # 桩覆盖（必须在拷贝之后）
        shutil.copy2(os.path.join(HERE, 'include', name), os.path.join(MIRROR, name))
    print(f'镜像 {n} 个文件 → {os.path.relpath(MIRROR, FW)}（其中 {", ".join(STUBS)} 是桩）')


def main() -> int:
    build_mirror()
    cmdline = [
        CC, '-std=gnu11', '-Wall', '-Wextra', '-Wno-unused-parameter',
        '-I' + MIRROR,
        os.path.join(HERE, 'host_cmd_test.c'),
        os.path.join(MIRROR, 'cmd.c'),
        '-o', OUT,
    ]
    print(' '.join(cmdline))
    r = subprocess.run(cmdline, capture_output=True, text=True)
    if r.stdout:
        print(r.stdout)
    if r.stderr:
        print(r.stderr)
    if r.returncode != 0:
        print('❌ 编译失败')
        return 1

    print('--- 运行 ---')
    run = subprocess.run([OUT], capture_output=True, text=True)
    sys.stdout.write(run.stdout)
    if run.stderr:
        sys.stderr.write(run.stderr)

    m = re.search(r'结果：(\d+) 通过 / (\d+) 失败', run.stdout)
    if not m:
        print('❌ 没找到结果行')
        return 1
    ok, bad = int(m.group(1)), int(m.group(2))
    print(f'（{ok} 通过 / {bad} 失败）')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
