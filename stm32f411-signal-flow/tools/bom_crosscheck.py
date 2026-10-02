import io, sys, csv, os, collections
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

XLSX = r'C:\Users\16117\.dsh\attachments\v1\files\68\680d7a25669784406b80f2ec15e545c65de80989fcfca0ce9afd09571d31d9f2\BOM_P2_Schematic1_2026-09-24.xlsx'
CSV = r'C:\Users\16117\Desktop\stm32f411-signal-flow\data\bom.csv'

import openpyxl
wb = openpyxl.load_workbook(XLSX, data_only=True)
ws = wb.worksheets[0]
rows = list(ws.iter_rows(values_only=True))
hdr = [str(c) for c in rows[0]]
ix = {h: i for i, h in enumerate(hdr)}

user = {}
for r in rows[1:]:
    if not r or not r[ix['Designator']]:
        continue
    des_field = str(r[ix['Designator']])
    val = r[ix['Value']] or r[ix['Comment']] or ''
    qty = str(r[ix['Quantity']])
    # 展开逗号分隔的位号
    for d in [x.strip() for x in des_field.split(',')]:
        # 处理 "R9,R10,R12" 与带范围的形式
        if '-' in d and not d.startswith(('R_', 'CN', 'SW')):
            pass
        user[d] = {'value': str(val), 'qty': qty}

mine = {}
with open(CSV, encoding='utf-8-sig') as fh:
    for row in csv.DictReader(fh):
        mine[row['位号']] = row

print('用户 BOM 展开后位号数:', len(user))
print('我的 bom.csv 位号数:', len(mine))

allkeys = sorted(set(user) | set(mine), key=lambda x: (x[0], x))
diff = []
for d in allkeys:
    u = (user.get(d, {}).get('value') or '').strip()
    m = (mine.get(d, {}).get('值/器件名') or mine.get(d, {}).get('值(含器件默认)') or '').strip()
    if d.startswith(('CN',)) and not u:
        continue
    # 归一化比较
    def norm(s):
        return s.replace('uF', 'uf').replace('UF', 'uf').replace('K', 'k').replace('R', 'R').strip()
    if norm(u) != norm(m):
        diff.append((d, u, m))

print('\n=== 值不一致的位号 (%d 个) ===' % len(diff))
print('%-9s %-14s %-14s' % ('位号', '你的BOM', '我提取的'))
for d, u, m in diff:
    print('%-9s %-14s %-14s' % (d, u or '(空)', m or '(空)'))
if not diff:
    print('  【完全一致】')

print('\n=== 只在用户 BOM 里的位号 ===')
print(sorted(set(user) - set(mine)) or '无')
print('=== 只在我的 csv 里的位号 ===')
print(sorted(set(mine) - set(user)) or '无')
