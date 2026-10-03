# -*- coding: utf-8 -*-
"""r09_mknetlist.py —— 复用 tools/build_netlist.py（只改 ZIP / OUT 两个常量），
生成 pcb-review-2026-09-27/diff/build_netlist_OLD.py 与 build_netlist_NEW.py，
分别输出到 netlist_old/ 与 netlist_new/。
"""
import io, os, sys, shutil

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = r'C:\Users\16117\Desktop\Harness\硬件\tools\build_netlist.py'

src = open(SRC, encoding='utf-8').read()
assert 'ZIP = r' in src and 'OUT = r' in src

for tag, zipf in (('OLD', r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'),
                  ('NEW', r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2')):
    out = os.path.join(HERE, 'netlist_%s' % tag.lower())
    os.makedirs(out, exist_ok=True)
    t = src
    i = t.index('ZIP = r')
    j = t.index('\n', i)
    t = t[:i] + 'ZIP = r\'%s\'' % zipf + t[j:]
    i = t.index('OUT = r')
    j = t.index('\n', i)
    t = t[:i] + 'OUT = r\'%s\'' % out + t[j:]
    dst = os.path.join(HERE, 'build_netlist_%s.py' % tag)
    open(dst, 'w', encoding='utf-8').write(t)
    print('[写出] %s  ->  OUT=%s' % (dst, out))
