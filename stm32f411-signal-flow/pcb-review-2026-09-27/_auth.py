# -*- coding: utf-8 -*-
"""权威值表：位号 -> Value/封装/立创编号（从工程快照的 DEVICE + SCH 属性合并）。"""
import json, zipfile, io, sys, collections, re
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ZIP = r'C:\Users\16117\Documents\LCEDA-Pro\online-projects-backup\Altium_stm32f411校赛小车扩展板_2026-09-24\Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26-15-02-29.zip'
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
docmap = {}; cur = None
for t, d in stream:
    if t == 'DOCHEAD':
        cur = {'head': d, 'recs': []}; docmap[(d or {}).get('uuid')] = cur; continue
    if cur is not None:
        cur['recs'].append((t, d))

# DEVICE：title / 属性（含 Value / Manufacturer Part / Supplier Part）
dev = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'DEVICE':
        continue
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            at = d.get('attributes', {})
            dev[uuid[:16]] = {'title': d.get('title'), 'attrs': at}

# SCH：位号 -> 属性
sch = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') not in ('SCH_PAGE', 'SCH'):
        continue
    g = collections.defaultdict(dict)
    for t, d in doc['recs']:
        if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            g[d['parentId']].update({d.get('key'): d.get('value')})
    for pid, kv in g.items():
        des = kv.get('Designator')
        if des and des not in sch:
            sch[des] = kv

# PCB：位号 -> Device
pcb = [d for u, d in docmap.items() if d['head'].get('docType') == 'PCB'][0]
abp = collections.defaultdict(dict)
for t, d in pcb['recs']:
    if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
        abp[d['parentId']].update({d.get('key'): d.get('value')})
des2dev = {}
curc = None
for t, d in pcb['recs']:
    if t == 'COMPONENT':
        curc = {'pid': None, 'attrs': {}}
        continue
    if curc is None:
        continue
    if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
        if curc['pid'] is None:
            curc['pid'] = d['parentId']
        if d['parentId'] == curc['pid'] and len(curc['attrs']) < 3:
            curc['attrs'][d.get('key')] = d.get('value')
            if d.get('key') == 'Designator':
                des2dev[d['value']] = curc

rows = []
for des, kv in sch.items():
    c = des2dev.get(des)
    devid = (c['attrs'].get('Device') or '')[:16] if c else ''
    dv = dev.get(devid, {})
    at = dv.get('attrs', {})
    val = kv.get('Value') or at.get('Value') or ''
    mfr = kv.get('Manufacturer Part') or at.get('Manufacturer Part') or ''
    sup = kv.get('Supplier Part') or at.get('Supplier Part') or ''
    rows.append((des, str(val), dv.get('title') or '', mfr, sup, at.get('Footprint') or ''))


def key(x):
    m = re.match(r'^([A-Za-z_]+)(\d*)', x[0])
    return (m.group(1), int(m.group(2)) if m.group(2) else 0)


print('%-9s %-10s %-26s %-10s %-11s' % ('位号', 'Value', 'Device', '立创编号', '厂商料号'))
for des, val, title, mfr, sup, fp in sorted(rows, key=key):
    print('%-9s %-10s %-26s %-10s %-11s' % (des, val[:10], str(title)[:26], sup, mfr[:11]))

json.dump({d: {'value': v, 'device': t, 'mfr': m, 'lcsc': s}
           for d, v, t, m, s, f in rows},
          open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\tools\_auth.json', 'w', encoding='utf-8'),
          ensure_ascii=False, indent=1)
print('\n-> tools/_auth.json  (%d 个位号)' % len(rows))
