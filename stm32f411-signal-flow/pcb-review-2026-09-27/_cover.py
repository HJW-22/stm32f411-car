# -*- coding: utf-8 -*-
"""逐位号核对：采购清单 是否覆盖 BOM 全部 71 个位号。

数据源：`data/bom.csv`（由 tools/build_netlist.py 从定稿工程重建）。
2026-09-26：旧的 看这里\\BOM_P2_PCB1_*.xlsx 已不再导出，改读 data/bom.csv。
"""
import io, sys, re, csv

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ROOT = r'C:\Users\16117\Desktop\stm32f411-signal-flow'
BOM = ROOT + r'\data\bom.csv'
DOC = ROOT + r'\采购清单.md'

bom = {}
with open(BOM, encoding='utf-8-sig', newline='') as f:
    for r in csv.DictReader(f):
        des = (r['位号'] or '').strip()
        if des:
            bom[des] = 1

txt = open(DOC, encoding='utf-8').read()
listed = set(re.findall(r'`([A-Z][A-Za-z_]*\d+)`', txt))
# 立创编号（1~3 个字母 + 5 位以上数字）不是位号，剔除
listed = {x for x in listed if not re.fullmatch(r'[A-Z]{1,3}\d{5,}', x)}
# 展开 A–B 范围
for pre in ('R', 'C', 'CN', 'SW', 'SCREW', 'U', 'H', 'D', 'Q'):
    for m in re.finditer(r'`(%s\d+)`\s*[–-]\s*`(%s\d+)`' % (pre, pre), txt):
        a = int(re.sub(r'\D', '', m.group(1)))
        b = int(re.sub(r'\D', '', m.group(2)))
        for i in range(min(a, b), max(a, b) + 1):
            listed.add('%s%d' % (pre, i))


def key(x):
    m = re.match(r'^([A-Za-z_]+)(\d*)', x)
    return (m.group(1), int(m.group(2)) if m.group(2) else 0)


print('BOM 位号 = %d 个' % len(bom))
print('清单点到 = %d 个（与 BOM 交集）' % len(listed & set(bom)))
missing = sorted(set(bom) - listed, key=key)
print('\n❌ 清单里没提到的 BOM 位号:', missing if missing else '无')
extra = sorted(listed - set(bom), key=key)
print('\n清单里多出来的（模块/引脚/文档名，正常）:', extra)
print('\n合计核对: %d + %d = %d  %s'
      % (len(listed & set(bom)), len(missing), len(bom), '✅' if not missing else '❌ 还差'))
