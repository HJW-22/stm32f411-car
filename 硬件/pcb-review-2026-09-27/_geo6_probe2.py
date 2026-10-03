# -*- coding: utf-8 -*-
"""_geo6_probe2.py —— 打印 .epru 中未匹配的 4 条 PCB 摆放记录原文 + 附近 PIN/ATTR，用于识别位号。"""
import zipfile, io, sys, os, re, json

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_probe2.txt')
EPRO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)

z = zipfile.ZipFile(EPRO)
name = [n for n in z.namelist() if n.endswith('.epru')][0]
lines = z.read(name).decode('utf-8', 'replace').split('\n')

TARGETS = [('9.652', '1.524'), ('26.162', '21.209'), ('20.955', '36.957'), ('65.151', '56.642')]
P('目标（mil）: x=380 y=60 / x=1030 y=835 / x=825 y=1455 / x=2565 y=2230')

idx = []
for i, l in enumerate(lines):
    if not l.startswith('{"type":"COMPONENT"'):
        continue
    m = re.search(r'"x":([-\d.]+),"y":([-\d.]+)', l)
    if not m:
        continue
    x, y = float(m.group(1)), float(m.group(2))
    if (x, y) in ((380.0, 60.0), (1030.0, 835.0), (825.0, 1455.0), (2565.0, 2230.0)):
        idx.append((i, x, y, l))

P('')
P('命中 %d 条' % len(idx))
for i, x, y, l in idx:
    P('')
    P('=' * 100)
    P('### COMPONENT line %d  (x=%s y=%s)' % (i, x, y))
    P('  %s' % l[:1400])
    # 打印该行前后 60 行里所有 ATTR / PIN / ELE_PLACEHOLDER 精简信息
    P('  --- 邻近记录（line %d ~ %d）---' % (max(0, i - 40), i + 60))
    for j in range(max(0, i - 40), min(len(lines), i + 61)):
        lj = lines[j]
        t = re.match(r'\{"type":"([A-Za-z0-9_]+)"', lj)
        if not t:
            continue
        typ = t.group(1)
        if typ in ('ATTR', 'PIN', 'ELE_PLACEHOLDER', 'COMPONENT', 'PART', 'META'):
            P('    %5d %-16s %s' % (j, typ, lj[:260]))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
