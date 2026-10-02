import json, zipfile, collections, io, sys, os, csv, math
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ZIP = r'C:\Users\16117\Documents\LCEDA-Pro\online-projects-backup\Altium_stm32f411校赛小车扩展板_2026-09-24\Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-24-21-15-39.zip'
OUT = r'C:\Users\16117\Desktop\stm32f411-signal-flow\data'
MIL = 0.0254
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

# 器件默认值
devmap = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'DEVICE':
        continue
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            devmap[uuid] = d

fp = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'FOOTPRINT':
        continue
    name, pads = None, []
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            name = d.get('title')
        if t == 'PAD' and isinstance(d, dict):
            pads.append(str(d.get('num')))
    fp[uuid] = {'name': name, 'pads': pads}

# 原理图实例属性（优先取有 Footprint/Value 的那组）
def sch_attr(des_want):
    best = None
    for uuid, doc in docmap.items():
        if doc['head'].get('docType') not in ('SCH_PAGE',):
            continue
        g = collections.defaultdict(dict)
        for t, d in doc['recs']:
            if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
                g[d['parentId']][d.get('key')] = d.get('value')
        for pid, kv in g.items():
            if kv.get('Designator') == des_want:
                score = sum(1 for k in ('Value', 'Footprint', 'Supplier Part', 'Manufacturer Part') if kv.get(k))
                if best is None or score > best[0]:
                    best = (score, kv)
    return best[1] if best else {}

pcb = docmap[[u for u, dd in docmap.items() if dd['head'].get('docType') == 'PCB'][0]]
comps, curg = [], None
for t, d in pcb['recs']:
    if t == 'COMPONENT':
        curg = {'x': d.get('x'), 'y': d.get('y'), 'gap': [], 'attrs': {}}
        comps.append(curg)
    elif curg is not None:
        if t == 'PAD_NET':
            curg['gap'].append(d.get('padNet') if isinstance(d, dict) else None)
        elif t == 'ATTR' and isinstance(d, dict) and d.get('key'):
            curg['attrs'][d['key']] = d.get('value')

pos, netmap = {}, collections.defaultdict(list)
for c in comps:
    a = c['attrs']
    des = a.get('Designator', '?')
    f = fp.get(a.get('Footprint', ''), {})
    pads = f['pads']
    kv = sch_attr(des)
    val = kv.get('Value') or (devmap.get(a.get('Device'), {}).get('attributes', {}) or {}).get('Value') or ''
    pos[des] = (c['x'], c['y'])
    for i, net in enumerate(c['gap']):
        if net:
            netmap[net].append((des, pads[i] if i < len(pads) else '?', val))

# ============ 重新生成 bom.csv（带器件默认值回退）============
rows = []
for des in sorted(pos, key=lambda x: (x[0], x)):
    kv = sch_attr(des)
    du = None
    for c in comps:
        if c['attrs'].get('Designator') == des:
            du = c['attrs'].get('Device')
            break
    dat = (devmap.get(du, {}).get('attributes') or {})
    rows.append({
        'designator': des,
        'value': kv.get('Value') or dat.get('Value') or '',
        'footprint': fp.get([c['attrs'].get('Footprint') for c in comps if c['attrs'].get('Designator') == des][0] if True else '', {}).get('name') or kv.get('Supplier Footprint') or '',
        'manufacturer': kv.get('Manufacturer Part') or dat.get('Manufacturer Part') or '',
        'lcsc': kv.get('Supplier Part') or dat.get('Supplier Part') or '',
    })
with open(os.path.join(OUT, 'bom.csv'), 'w', encoding='utf-8-sig', newline='') as fh:
    w = csv.writer(fh)
    w.writerow(['位号', '值(含器件默认)', '封装', '厂商料号', '立创编号'])
    for r in rows:
        w.writerow([r['designator'], r['value'], r['footprint'], r['manufacturer'], r['lcsc']])
print('bom.csv 已重新生成（%d 行，已做器件默认值回退）' % len(rows))
miss = [r['designator'] for r in rows if not r['value'] and r['designator'][0] in 'RC']
print('仍无值的 R/C:', miss or '【无】')

# ============ 电容到目标芯片的距离 ============
print()
print('=' * 74)
print('已摆放电容 / 关键器件 的坐标距离（mil / mm，中心距）')
print('=' * 74)


def dist(a, b):
    if a not in pos or b not in pos:
        return None
    xa, ya = pos[a]; xb, yb = pos[b]
    d = math.hypot(xa - xb, ya - yb)
    return d, d * MIL


PAIRS = [
    ('U6', ['C1', 'C14', 'C16', 'C5', 'C6', 'C2']),
    ('U7', ['C1', 'C14', 'C16', 'C5', 'C6', 'C2']),
    ('U3', ['C5', 'C6', 'C2', 'C4', 'C3', 'C1']),
    ('U4', ['C10', 'C11', 'C7', 'C8', 'C15']),
    ('U9', ['C7', 'C8', 'C10', 'C15']),
    ('U5', ['C11', 'C12', 'C13']),
    ('U10', ['C11']),
    ('LCD1', ['C11', 'C15']),
    ('LED1', ['C15', 'C7', 'C8']),
    ('CN1', ['C11']),
    ('CN2', ['C11']),
    ('CN3', ['C15', 'C7']),
    ('U8', ['C15', 'C7']),
]
for target, caps in PAIRS:
    if target not in pos:
        continue
    print('\n%s  @ (%s, %s)' % (target, pos[target][0], pos[target][1]))
    got = []
    for c in caps:
        r = dist(c, target)
        if r:
            got.append((r[1], c))
    for mm, c in sorted(got):
        tag = '近 ' if mm < 15 else ('中 ' if mm < 30 else '远 ')
        print('    %s %-6s  %.1f mm' % (tag, c, mm))

print('\n== 所有元件坐标一览（供你核对摆放）==')
for des in sorted(pos, key=lambda x: (x[0], x)):
    print('   %-9s (%9s, %9s)' % (des, pos[des][0], pos[des][1]))
