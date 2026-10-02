import json, zipfile, collections, io, sys
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ZIP = r'C:\Users\16117\Documents\LCEDA-Pro\online-projects-backup\Altium_stm32f411校赛小车扩展板_2026-09-24\Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-24-21-15-39.zip'
z = zipfile.ZipFile(ZIP)
epru = [n for n in z.namelist() if n.endswith('.epru')][0]
raw = z.read(epru).decode('utf-8', 'replace')

stream = []
for line in raw.split('\n'):
    line = line.strip()
    if not line:
        continue
    if line.endswith('|'):
        line = line[:-1]
    a, _, b = line.partition('||')
    try:
        to = json.loads(a); d = json.loads(b) if b else None
    except Exception:
        continue
    stream.append((to.get('type'), d))

docmap, cur = {}, None
for t, d in stream:
    if t == 'DOCHEAD':
        cur = {'head': d, 'recs': []}
        docmap[(d or {}).get('uuid')] = cur
        continue
    if cur is not None:
        cur['recs'].append((t, d))

MIL = 0.0254
print('%-42s %5s %10s %10s %10s' % ('封装（仅列有通孔焊盘的）', '焊盘', '孔径mil', '孔径mm', '焊盘mm'))
print('-' * 84)
rows = []
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'FOOTPRINT':
        continue
    name = None
    hw = set(); pw = set(); n = 0
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            name = d.get('title')
        if t == 'PAD' and isinstance(d, dict):
            n += 1
            h = d.get('hole') or {}
            if h.get('width'):
                hw.add(round(float(h['width']), 3))
                dp = d.get('defaultPad') or {}
                if dp.get('width'):
                    pw.add(round(float(dp['width']), 3))
    if not hw:
        continue
    rows.append((name or uuid, n, sorted(hw), sorted(pw)))

for name, n, hw, pw in sorted(rows, key=lambda r: r[2][0]):
    print('%-42s %5d %10s %10.4f %10s' % (
        str(name)[:42], n, ','.join(str(x) for x in hw),
        hw[0] * MIL, ','.join('%.2f' % (x * MIL) for x in pw)))

print()
print('参考：2.54mm 排针/排母 方针 0.64x0.64mm，对角线 0.905mm')
print('     常规推荐孔径 1.00mm（39.4 mil）')
