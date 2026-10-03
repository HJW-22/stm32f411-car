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


def min_pitch(coords):
    c = sorted(set(round(v, 4) for v in coords))
    d = [round(c[i + 1] - c[i], 4) for i in range(len(c) - 1)]
    d = [x for x in d if x > 1]
    return min(d) if d else None


print('%-40s %5s %10s %10s' % ('封装名', '焊盘', '最小间距', '= mm'))
print('-' * 72)
rows = []
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'FOOTPRINT':
        continue
    name = None
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            name = d.get('title')
    xs, ys = [], []
    for t, d in doc['recs']:
        if t == 'PAD' and isinstance(d, dict):
            xs.append(float(d.get('centerX'))); ys.append(float(d.get('centerY')))
    if len(xs) < 2:
        continue
    px, py = min_pitch(xs), min_pitch(ys)
    cands = [p for p in (px, py) if p]
    if not cands:
        continue
    p = min(cands)
    rows.append((name or uuid, len(xs), p, p * MIL))

for name, n, p, mm in sorted(rows, key=lambda r: r[3]):
    flag = ''
    if abs(mm - 2.54) < 0.005:
        flag = '  <= 标准 2.54mm'
    elif abs(mm - 2.52) < 0.005:
        flag = '  <= 2.52mm !!'
    print('%-40s %5d %10.4f %10.4f%s' % (str(name)[:40], n, p, mm, flag))

print()
print('=== stm32f411 (U5) 逐脚间距明细 ===')
fp = docmap['aa24fef79e35c557']
pads = []
for t, d in fp['recs']:
    if t == 'PAD' and isinstance(d, dict):
        pads.append((str(d.get('num')), float(d.get('centerX')), float(d.get('centerY'))))
colx = sorted(set(round(p[1], 4) for p in pads))
print('两列 X: %s   -> 列间距 %.4f mil = %.4f mm' % (colx, colx[1] - colx[0], (colx[1] - colx[0]) * MIL))
c0 = sorted([p for p in pads if round(p[1], 4) == colx[0]], key=lambda p: -p[2])
steps = [round(c0[i][2] - c0[i + 1][2], 4) for i in range(len(c0) - 1)]
print('列内相邻间距: %s' % sorted(set(steps)))
print('单步 %.4f mil = %.5f mm   （标准应为 100 mil = 2.54000 mm）' % (steps[0], steps[0] * MIL))
print('19 步累计 %.4f mil = %.4f mm   （标准应为 1900 mil = 48.260 mm）' % (sum(steps), sum(steps) * MIL))
print('累计偏差 = %.4f mm' % (sum(steps) * MIL - 48.26))
