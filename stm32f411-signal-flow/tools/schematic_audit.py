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

# ============ A. PCB 是否有布线 ============
print('=' * 74)
print('A. PCB 布线状态')
print('=' * 74)
pcb = docmap[[u for u, dd in docmap.items() if dd['head'].get('docType') == 'PCB'][0]]
tc = collections.Counter(t for t, _ in pcb['recs'])
print('PCB 记录类型:', dict(tc))
COPPER = {'POLY', 'LINE', 'ARC', 'FILL', 'VIA', 'PAD', 'TRACK', 'STRING', 'REGION', 'CIRCLE', 'RECT'}
found = [k for k in tc if k in COPPER]
print('与铜箔/走线相关的记录类型:', found if found else '【无】')
print('=> 判定: %s' % ('【空板，未布线】' if not found else '【有铜箔对象】'))
print('   COMPONENT 数 = %d（封装已摆放）' % tc.get('COMPONENT', 0))
print('   PAD_NET 数 = %d（网表已导入）' % tc.get('PAD_NET', 0))

# ============ B. 封装/焊盘 ============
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

# ============ C. 重建网表 ============
comps, curg = [], None
for t, d in pcb['recs']:
    if t == 'COMPONENT':
        curg = {'padnets': [], 'attrs': {}}
        comps.append(curg)
    elif curg is not None:
        if t == 'PAD_NET':
            curg['padnets'].append(d.get('padNet') if isinstance(d, dict) else None)
        elif t == 'ATTR' and isinstance(d, dict) and d.get('key'):
            curg['attrs'][d['key']] = d.get('value')

dev = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'DEVICE':
        continue
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            dev[uuid] = d.get('title')

# 原理图里的 Value
sch_attrs = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') not in ('SCH_PAGE', 'SCH'):
        continue
    g = collections.defaultdict(dict)
    for t, d in doc['recs']:
        if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            g[d['parentId']][d.get('key')] = d.get('value')
    for pid, kv in g.items():
        des = kv.get('Designator')
        if des and des not in sch_attrs:
            sch_attrs[des] = kv

netmap = collections.defaultdict(list)
compinfo = {}
emptypads = []
for c in comps:
    a = c['attrs']
    des = a.get('Designator', '?')
    f = fp.get(a.get('Footprint', ''), {})
    pads = f['pads']
    compinfo[des] = {'device': dev.get(a.get('Device'), ''), 'fp': f.get('name', ''),
                     'value': sch_attrs.get(des, {}).get('Value', ''), 'npads': len(pads)}
    for i, net in enumerate(c['padnets']):
        pad = pads[i] if i < len(pads) else '?'
        if net:
            netmap[net].append((des, pad))
        elif i < len(pads):
            emptypads.append((des, pad))

# ============ D. 去耦审计 ============
print()
print('=' * 74)
print('D. 电源去耦审计')
print('=' * 74)
PWR = ['VIN_12V', 'VCC_+5V', 'VCC_+3.3V']
for p in PWR:
    caps = [d for d, _ in netmap.get(p, []) if d.startswith('C')]
    print('\n%s 上的电容: %s' % (p, ', '.join(sorted(set(caps))) or '【无】'))
    for c in sorted(set(caps)):
        info = compinfo.get(c, {})
        print('     %-6s %-12s %s' % (c, info.get('value') or '(无值)', info.get('fp', '')))

print('\n--- 各电源域的有源器件 ---')
for p in PWR:
    ics = [d for d, _ in netmap.get(p, [])
           if d.startswith(('U', 'Q', 'D', 'L', 'LCD', 'LED', 'BUZ', 'CN', 'H', 'SW', 'R_'))]
    print('  %-12s %s' % (p, ', '.join(sorted(set(ics)))))

# ============ E. 悬空/单点网络 ============
print()
print('=' * 74)
print('E. 悬空与单点网络')
print('=' * 74)
single = {n: v for n, v in netmap.items() if len(v) == 1}
print('只有 1 个连接的网络:')
for n, v in sorted(single.items()):
    print('   %-14s -> %s' % (n, v))
if not single:
    print('   【无】')

print('\n有 2 个连接但两个都在同一元件上的（自环）:')
for n, v in sorted(netmap.items()):
    if len(v) == 2 and v[0][0] == v[1][0]:
        print('   %-14s -> %s' % (n, v))

# ============ F. 未连接焊盘 ============
print()
print('=' * 74)
print('F. 未连接的焊盘')
print('=' * 74)
bydev = collections.defaultdict(list)
for des, pad in emptypads:
    bydev[des].append(pad)
for des in sorted(bydev, key=lambda x: (x[0], x)):
    info = compinfo.get(des, {})
    print('   %-9s %-26s 未接脚: %s' % (des, info.get('device', '')[:26], ','.join(bydev[des])))

# ============ G. 无值元件 ============
print()
print('=' * 74)
print('G. 没有填 Value 的元件（出 BOM / 算参数会缺）')
print('=' * 74)
noval = []
for des, info in compinfo.items():
    if des and des[0] in 'RC' and not info.get('value'):
        noval.append((des, info.get('fp', ''), info.get('npads', 0)))
for des, fpn, n in sorted(noval, key=lambda r: (r[0][0], r[0])):
    print('   %-9s %-28s %d 脚' % (des, fpn, n))
print('   共 %d 个' % len(noval))
