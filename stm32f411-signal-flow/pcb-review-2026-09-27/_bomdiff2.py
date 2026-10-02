# -*- coding: utf-8 -*-
"""权威(15:02快照) vs 新BOM 对账 —— 按表头映射列。"""
import json, io, sys, re, openpyxl
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

auth = json.load(open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\tools\_auth.json', encoding='utf-8'))
wb = openpyxl.load_workbook(r'C:\Users\16117\Desktop\BOM_P2_PCB1_2026-09-26.xlsx', data_only=True)
ws = wb.worksheets[0]
hdr = [str(c).strip() if c is not None else '' for c in next(ws.iter_rows(min_row=1, max_row=1, values_only=True))]
print('表头:', hdr)
col = {h: i for i, h in enumerate(hdr)}


def get(r, name, default=None):
    i = col.get(name)
    return r[i] if i is not None and i < len(r) else default


bom = {}
for r in ws.iter_rows(min_row=2, values_only=True):
    if not r or get(r, 'Designator') in (None, ''):
        continue
    for d in re.split(r'[,\s]+', str(get(r, 'Designator')).strip()):
        if d:
            bom[d] = {'qty': get(r, 'Quantity'), 'comment': get(r, 'Comment'),
                      'fp': get(r, 'Footprint'), 'value': get(r, 'Value'),
                      'mpn': get(r, 'Manufacturer Part'), 'mfr': get(r, 'Manufacturer'),
                      'lcsc': get(r, 'Supplier Part')}

print('BOM 位号 %d 个；权威表 %d 个' % (len(bom), len(auth)))
print('\n只在设计里（BOM 漏）:', sorted(set(auth) - set(bom)) or '无')
print('只在 BOM 里（多出）:', sorted(set(bom) - set(auth)) or '无')


def key(x):
    m = re.match(r'^([A-Za-z_]+)(\d*)', x)
    return (m.group(1), int(m.group(2)) if m.group(2) else 0)


print('\n' + '=' * 76)
print('一、值 / 立创编号 对账')
print('=' * 76)
bad = 0
for d in sorted(set(auth) & set(bom), key=key):
    a, b = auth[d], bom[d]
    av, bv = str(a.get('value') or '').strip(), str(b.get('value') or '').strip()
    alc, blc = str(a.get('lcsc') or '').strip(), str(b.get('lcsc') or '').strip()
    diffs = []
    if av and bv and av.lower() != bv.lower():
        diffs.append('值 设计=%s / BOM=%s' % (av, bv))
    if alc and blc and alc != blc:
        diffs.append('立创 设计=%s / BOM=%s' % (alc, blc))
    if diffs:
        bad += 1
        print('  %-9s %s' % (d, '  |  '.join(diffs)))
print('  ✅ 全部一致' if not bad else '  ⚠️ %d 项不一致' % bad)

print('\n' + '=' * 76)
print('二、不能直接下单的（缺立创编号）')
print('=' * 76)
for d in sorted(bom, key=key):
    b = bom[d]
    if not str(b.get('lcsc') or '').strip():
        print('  %-9s %-24s %-36s %s' % (d, str(b.get('comment') or '')[:24],
                                         str(b.get('fp') or '')[:36], str(b.get('mpn') or '')))

print('\n' + '=' * 76)
print('三、料号清单（可下单的 %d 项）' % sum(1 for d in bom if str(bom[d].get('lcsc') or '').strip()))
print('=' * 76)
for d in sorted(bom, key=key):
    b = bom[d]
    if str(b.get('lcsc') or '').strip():
        print('  %-9s %-26s %-12s %s' % (d, str(b.get('mpn') or '')[:26], b['lcsc'],
                                         str(b.get('mfr') or '')[:18]))

tot = sum(int(b['qty']) for b in bom.values() if str(b.get('qty') or '').isdigit())
print('\nBOM 数量合计 = %d   设计元件数 = %d   %s'
      % (tot, len(auth), '✅' if tot == len(auth) else '⚠️ 差 %d' % (tot - len(auth))))
