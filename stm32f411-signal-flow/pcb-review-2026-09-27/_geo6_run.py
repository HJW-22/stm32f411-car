# -*- coding: utf-8 -*-
"""_geo6_run.py —— 统一重跑 Gerber 几何脚本，输出以 UTF-8 落盘（避免 PowerShell 重定向乱码）。

用法: python tools/_geo6_run.py
产出: tools/_geo6_run.txt（全部脚本 stdout+stderr 合并）
"""
import subprocess, sys, os, io

HERE = os.path.dirname(os.path.abspath(__file__))
LOG = os.path.join(HERE, '_geo6_run.txt')
SCRIPTS = ['_geo4.py', '_geo5.py', '_geo6_board.py', '_geo6_pnp.py']

out = []
for s in SCRIPTS:
    out.append('=' * 78)
    out.append('### RUN %s' % s)
    out.append('=' * 78)
    p = subprocess.run([sys.executable, s], cwd=HERE,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out.append(p.stdout.decode('utf-8', 'replace'))
    out.append('### exit code = %d\n' % p.returncode)

with open(LOG, 'w', encoding='utf-8') as f:
    f.write('\n'.join(out))

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
print('[写出] %s' % LOG)
for s in SCRIPTS:
    print('  ran %s' % s)
