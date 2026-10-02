import json, zipfile, collections, io, sys, os, csv
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ZIP = r'C:\Users\16117\Documents\LCEDA-Pro\online-projects-backup\Altium_stm32f411校赛小车扩展板_2026-09-24\Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-24-21-15-39.zip'
OUT = r'C:\Users\16117\Desktop\stm32f411-signal-flow\data'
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

pcb = docmap[[u for u, dd in docmap.items() if dd['head'].get('docType') == 'PCB'][0]]
comps, curg = [], None
for t, d in pcb['recs']:
    if t == 'COMPONENT':
        curg = {'gap': [], 'attrs': {}}
        comps.append(curg)
    elif curg is not None:
        if t == 'PAD_NET':
            curg['gap'].append(d.get('padNet') if isinstance(d, dict) else None)
        elif t == 'ATTR' and isinstance(d, dict) and d.get('key'):
            curg['attrs'][d['key']] = d.get('value')

sch = collections.defaultdict(list)
for uuid, doc in docmap.items():
    if doc['head'].get('docType') not in ('SCH_PAGE',):
        continue
    g = collections.defaultdict(dict)
    for t, d in doc['recs']:
        if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            g[d['parentId']][d.get('key')] = d.get('value')
    for kv in g.values():
        if kv.get('Designator'):
            sch[kv['Designator']].append(kv)


def pick(des):
    best, score = {}, -1
    for kv in sch.get(des, []):
        s = sum(1 for k in ('Value', 'Footprint', 'Supplier Part', 'Manufacturer Part', 'Description') if kv.get(k))
        if s > score:
            best, score = kv, s
    return best


rows, netmap = [], collections.defaultdict(list)
for c in comps:
    a = c['attrs']
    des = a.get('Designator', '?')
    du = a.get('Device')
    dat = devmap.get(du, {}).get('attributes', {}) or {}
    kv = pick(des)
    f = fp.get(a.get('Footprint', ''), {})
    pads = f['pads']

    # 值回退链: 实例 Value -> 器件默认 Value -> 器件名 -> 厂商料号
    val = (kv.get('Value') or dat.get('Value')
           or devmap.get(du, {}).get('title') or kv.get('Manufacturer Part') or '')
    rows.append([des, val,
                 f.get('name') or kv.get('Supplier Footprint') or '',
                 kv.get('Manufacturer Part') or dat.get('Manufacturer Part') or '',
                 kv.get('Supplier Part') or dat.get('Supplier Part') or '',
                 kv.get('Manufacturer') or dat.get('Manufacturer') or '',
                 len(pads)])
    for i, net in enumerate(c['gap']):
        if net:
            netmap[net].append((des, pads[i] if i < len(pads) else '?', val))

with open(os.path.join(OUT, 'bom.csv'), 'w', encoding='utf-8-sig', newline='') as fh:
    w = csv.writer(fh)
    w.writerow(['位号', '值/器件名', '封装', '厂商料号', '立创编号', '厂商', '引脚数'])
    for r in sorted(rows, key=lambda x: (x[0][0], x[0])):
        w.writerow(r)

with open(os.path.join(OUT, 'netlist.csv'), 'w', encoding='utf-8-sig', newline='') as fh:
    w = csv.writer(fh)
    w.writerow(['网络', '位号', '引脚号', '元件值/器件名'])
    for net in sorted(netmap, key=lambda n: (-len(netmap[n]), n)):
        for des, pad, val in netmap[net]:
            w.writerow([net, des, pad, val])

print('bom.csv 与 netlist.csv 已重新生成')
print('元件数:', len(rows))
blank = [r[0] for r in rows if not r[1]]
print('值仍为空的:', blank or '【无】')
print()
print('%-9s %-28s %-12s %s' % ('位号', '值/器件名', '立创编号', '封装'))
for r in sorted(rows, key=lambda x: (x[0][0], x[0]))[:12]:
    print('%-9s %-28s %-12s %s' % (r[0], r[1][:28], r[4], r[2][:30]))
