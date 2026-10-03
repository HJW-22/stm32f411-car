# -*- coding: utf-8 -*-
"""_geo6_probe.py —— 探查 .epru 里 DOCHEAD / COMPONENT / META / ATTR 的原始结构。"""
import zipfile, io, sys, os, re, json

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_probe.txt')
EPRO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)

z = zipfile.ZipFile(EPRO)
name = [n for n in z.namelist() if n.endswith('.epru')][0]
lines = z.read(name).decode('utf-8', 'replace').split('\n')

def show(pat, limit=6, tag=''):
    P('')
    P('--- %s  (pattern %s) ---' % (tag, pat))
    n = 0
    for i, l in enumerate(lines):
        if re.search(pat, l):
            P('  line %d len=%d' % (i, len(l)))
            P('    %s' % l[:900])
            n += 1
            if n >= limit:
                break
    if n == 0:
        P('  (无匹配)')

show(r'"type":"DOCHEAD"', 6, 'DOCHEAD')
show(r'"type":"META"', 4, 'META')
show(r'"type":"COMPONENT"', 4, 'COMPONENT')
show(r'"docType"', 6, 'docType 出现处')
show(r'"type":"PART"', 3, 'PART')
show(r'"type":"ACTIVE_LAYER"', 3, 'ACTIVE_LAYER')

P('')
P('--- 含 "PCB" 字样的前 20 行（截断 300 字）---')
n = 0
for i, l in enumerate(lines):
    if 'PCB' in l:
        P('  line %d: %s' % (i, l[:300]))
        n += 1
        if n >= 20:
            break

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
