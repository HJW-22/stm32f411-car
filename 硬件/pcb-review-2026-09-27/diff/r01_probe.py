# -*- coding: utf-8 -*-
"""r01_probe.py —— 侦察 PCB 区段的 COMPONENT / ATTR / PAD_NET / VIA 原始记录，
并读取 PickAndPlace xlsx 表头，确认坐标单位与列含义。"""
import zipfile, io, sys, os, json, re, collections
import openpyxl

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'
XLSX_OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'
XLSX_NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_27.xlsx'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def load_lines(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    return z.read(name).decode('utf-8', 'replace').split('\n')


for tag, path in (('OLD', OLD), ('NEW', NEW)):
    lines = load_lines(path)
    P('=' * 100)
    P('%s —— PCB 区段记录样例' % tag)
    P('=' * 100)
    n = 0
    for i, l in enumerate(lines):
        if not l.startswith('{"type":"COMPONENT"'):
            continue
        if '"layerId"' not in l:
            continue
        P('  [line %d] %s' % (i + 1, l[:520]))
        n += 1
        if n >= 4:
            break
    P('')
    n = 0
    for i, l in enumerate(lines):
        if not l.startswith('{"type":"PAD_NET"'):
            continue
        P('  [line %d] PAD_NET  %s' % (i + 1, l[:300]))
        n += 1
        if n >= 3:
            break
    P('')
    n = 0
    for i, l in enumerate(lines):
        if not l.startswith('{"type":"VIA"'):
            continue
        P('  [line %d] VIA      %s' % (i + 1, l[:400]))
        n += 1
        if n >= 4:
            break
    P('')
    n = 0
    for i, l in enumerate(lines):
        if not l.startswith('{"type":"POUR"') and not l.startswith('{"type":"POURED"'):
            continue
        P('  [line %d] %s %s' % (i + 1, l[9:l.find('"', 9)], l[:420]))
        n += 1
        if n >= 4:
            break
    P('')
    for i, l in enumerate(lines):
        if not l.startswith('{"type":"NET"'):
            continue
        P('  [line %d] NET      %s' % (i + 1, l[:260]))
        break
    P('')
    print('\n')

P('=' * 100)
P('PickAndPlace xlsx 表头与首行')
P('=' * 100)
for tag, x in (('OLD', XLSX_OLD), ('NEW', XLSX_NEW)):
    wb = openpyxl.load_workbook(x, data_only=True)
    ws = wb.worksheets[0]
    rows = list(ws.iter_rows(values_only=True))
    P('%s  sheet=%s rows=%d cols=%d' % (tag, ws.title, ws.max_row, ws.max_column))
    P('   表头: %s' % ' | '.join(str(c) for c in rows[0]))
    for r in rows[1:3]:
        P('   行: %s' % ' | '.join(str(c) for c in r))

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'r01_probe.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r01_probe.txt')
