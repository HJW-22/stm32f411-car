# -*- coding: utf-8 -*-
"""Rebuild data/ (netlist.csv / netlist.json / bom.csv) for the 2026-09-27 revision.

Sources (in priority order):
  * ELECTRICAL  : Gerber_PCB1_2026-09-27.zip -> FlyingProbeTesting.json  (has NET_NAME per pad)
  * PLACEMENT   : PickAndPlace_PCB1_2026_09_27.xlsx
  * BOM metadata: .epro2 (DEVICE docs -> LCSC / Manufacturer / Value / Footprint)
The Gerber flying-probe file is authoritative for pin->net because it is generated
from the same data that produced the copper layers.
"""
import json, os, io, csv, re, zipfile, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xlsx import read_xlsx

R = r"C:\Users\16117\Desktop\Harness\硬件"
REV = r"C:\Users\16117\Desktop\Harness\硬件\pcb-review-2026-09-27"
OUT = os.path.join(R, 'data')
EPRO2 = r"C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2"
GERBER = r"C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-27.zip"
PNP = r"C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_27.xlsx"
log = io.StringIO()
def P(*a):
    print(*a); print(*a, file=log)

# ---------------------------------------------------------------- 1. epro2 device metadata
z = zipfile.ZipFile(EPRO2)
epru = [n for n in z.namelist() if n.endswith('.epru')][0]
raw = z.read(epru).decode('utf-8', 'replace')
docs = []; cur = None
for line in raw.split('\n'):
    line = line.strip().rstrip('|')
    if '||' not in line: continue
    a, _, b = line.partition('||')
    try:
        h = json.loads(a); d = json.loads(b)
    except Exception:
        continue
    if h.get('type') == 'DOCHEAD':
        if cur: docs.append(cur)
        cur = dict(head=d, recs=[]); continue
    if cur is not None: cur['recs'].append((h.get('type'), d))
if cur: docs.append(cur)
P("epro2 documents:", len(docs))

# DEVICE docs: uuid -> attributes
dev_meta = {}
fp_name = {}
for doc in docs:
    t = doc['head'].get('docType')
    uid = doc['head'].get('uuid')
    title = ''
    attrs = {}
    for ty, d in doc['recs']:
        if ty == 'META' and isinstance(d, dict):
            title = d.get('title', '')
            attrs = d.get('attributes') or {}
    if t == 'DEVICE':
        dev_meta[uid] = dict(title=title,
                             lcsc=attrs.get('Supplier Part', '') or '',
                             mfr=attrs.get('Manufacturer', '') or '',
                             mfr_pn=attrs.get('Manufacturer Part', '') or '',
                             value=attrs.get('Value', '') or '')
    elif t == 'FOOTPRINT':
        fp_name[uid] = title
P("DEVICE docs:", len(dev_meta), " FOOTPRINT docs:", len(fp_name))

# ---------------------------------------------------------------- 2. PCB components
PCB = next((d for d in docs if d['head'].get('docType') == 'PCB'), None)
P("PCB doc found:", PCB is not None, " recs:", len(PCB['recs']) if PCB else 0)
P("  record types:", collections.Counter(t for t, d in PCB['recs']).most_common(12))
comps = {}
byid = {}
for ty, d in PCB['recs']:
    if ty == 'COMPONENT' and isinstance(d, dict):
        byid[d.get('id')] = dict(rec=d, attrs={})
for ty, d in PCB['recs']:
    if ty == 'ATTR' and isinstance(d, dict):
        pid = d.get('parentId')
        if pid in byid:
            byid[pid]['attrs'][d.get('key')] = d.get('value')
for cid, c in byid.items():
    des = c['attrs'].get('Designator')
    if des: comps[des] = c
P("PCB components:", len(comps))
if not comps:      # fallback: sequential grouping (COMPONENT then its ATTRs)
    cur = None
    for ty, d in PCB['recs']:
        if ty == 'COMPONENT' and isinstance(d, dict):
            cur = dict(rec=d, attrs={})
        elif ty == 'ATTR' and isinstance(d, dict) and cur is not None:
            cur['attrs'][d.get('key')] = d.get('value')
            if 'Designator' in cur['attrs'] and 'Device' in cur['attrs'] and 'Footprint' in cur['attrs']:
                comps[cur['attrs']['Designator']] = cur; cur = None
    P("PCB components (sequential fallback):", len(comps))

# ---------------------------------------------------------------- 3. Gerber flying probe (AUTHORITATIVE)
zf = zipfile.ZipFile(GERBER)
fpname = [n for n in zf.namelist() if n.endswith('FlyingProbeTesting.json')][0]
import tempfile
tmp = os.path.join(REV, '_fp0927.json')
open(tmp, 'wb').write(zf.read(fpname))
fp = json.load(open(tmp, encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
fcomps = [dict(zip(fp['components']['fields'], r)) for r in fp['components']['rows']]
MIL = 0.0254

# keep only real designators (drop the PAD### pseudo-components)
real = set(str(c['COMPONENT_NAME']) for c in fcomps
           if not re.fullmatch(r'PAD\d+', str(c['COMPONENT_NAME'])))
P("flying-probe pins=%d  components=%d  real designators=%d" % (len(pins), len(fcomps), len(real)))

comppins = collections.defaultdict(list)
for p in pins:
    m = re.match(r'^(.*)_(\d+)$', p['PIN_NAME'])
    if not m: continue
    des, num = m.group(1), m.group(2)
    if des not in real: continue
    comppins[des].append(dict(pin=num, net=p['NET_NAME'], x=p['PIN_X'] * MIL, y=p['PIN_Y'] * MIL,
                              layer=p['LAYER'], sx=p['PAD_SIZEX'] * MIL, sy=p['PAD_SIZEY'] * MIL,
                              hole=p['HOLE_SIZE'] * MIL, ptype=p['PIN_TYPE']))
for des in comppins:                       # de-duplicate (THT pads are listed twice)
    seen = set(); out = []
    for r in comppins[des]:
        k = (r['pin'], r['layer'], round(r['x'], 3), round(r['y'], 3))
        if k in seen: continue
        seen.add(k); out.append(r)
    comppins[des] = out
P("designators with pins:", len(comppins))

# ---------------------------------------------------------------- 4. PickAndPlace (device / value / footprint)
rows = read_xlsx(PNP)
hdr = rows[0]
pn = {}
for r in rows[1:]:
    if not r or not r[0] or r[0] == 'Designator': continue
    d = dict(zip(hdr, r))
    def num(k):
        v = d.get(k, '')
        try: return float(str(v).replace('mm', ''))
        except Exception: return None
    pn[d['Designator']] = dict(device=d.get('Device', ''), footprint=d.get('Footprint', ''),
                               value=(d.get('Comment') or d.get('Name') or ''),
                               x=num('Mid X'), y=num('Mid Y'), rot=d.get('Rotation'),
                               layer=d.get('Layer'), smd=d.get('SMD'), pins=d.get('Pins'))
P("PickAndPlace rows:", len(pn))

# old bom.csv -> keep procurement columns
old_bom = {}
pb = os.path.join(REV, 'backup_data_0926', 'bom.csv')
if os.path.exists(pb):
    for row in csv.DictReader(open(pb, encoding='utf-8-sig')):
        old_bom[row['位号']] = row

# ---------------------------------------------------------------- 5. build the merged model
designators = sorted(set(comppins) | set(pn) | set(comps))
nets = collections.defaultdict(list)
components = []
for des in designators:
    c = comps.get(des, {})
    a = c.get('attrs', {})
    fp_uuid = a.get('Footprint')
    dev_uuid = a.get('Device')
    dm = dev_meta.get(dev_uuid, {})
    pinfo = pn.get(des, {})
    value = pinfo.get('value') or dm.get('value') or old_bom.get(des, {}).get('值', '')
    footprint = pinfo.get('footprint') or fp_name.get(fp_uuid, '') or old_bom.get(des, {}).get('封装', '')
    device = pinfo.get('device') or dm.get('title') or old_bom.get(des, {}).get('器件', '')
    lcsc = dm.get('lcsc') or old_bom.get(des, {}).get('立创编号', '')
    mfr = dm.get('mfr_pn') or dm.get('mfr') or old_bom.get(des, {}).get('厂商料号', '')
    pl = comppins.get(des, [])
    fc = next((x for x in fcomps if str(x['COMPONENT_NAME']) == des), None)
    components.append(dict(
        designator=des, device_title=device, value=value, footprint=footprint,
        manufacturer=mfr, lcsc=lcsc, npads=len(pl),
        nnets=len(set(p['net'] for p in pl if p['net'])),
        x=(fc['X_COORDINATE'] if fc else None), y=(fc['Y_COORDINATE'] if fc else None),
        angle=(fc['ANGLE'] if fc else None), layer=(fc['LAYER'] if fc else None),
        pins=pl))
    for p in pl:
        if p['net']: nets[p['net']].append(dict(ref=des, pin=p['pin'], value=value, footprint=footprint))

P("\ncomponents=%d   nets=%d   pin-level connections=%d"
  % (len(components), len(nets), sum(len(v) for v in nets.values())))

# sanity checks against the Gerber-derived truth
assert len(components) == 73, len(components)
assert len(nets) == 76, len(nets)
for chk, want in (('VCC_+3.3V', 36), ('VCC_+5V', 28), ('VIN_12V', 36), ('GND', 114)):
    got = len(nets[chk])
    # the Gerber file lists every through-hole pad TWICE (top+bottom); we de-duplicate,
    # so the expected count here is exactly half.
    ok = (got * 2 == want)
    P("  %-12s %2d unique pins  (Gerber lists %d, i.e. %d de-duplicated)  %s"
      % (chk, got, want, want // 2, "OK" if ok else "<-- MISMATCH"))
    assert ok, chk
u5 = {p['pin']: p['net'] for p in comppins['U5']}
P("\n  U5 power pads: ", {k: u5.get(k) for k in ('18', '20', '21', '38', '40', '25')})

# ---------------------------------------------------------------- 6. write outputs
os.makedirs(OUT, exist_ok=True)
with open(os.path.join(OUT, 'netlist.csv'), 'w', newline='', encoding='utf-8') as f:
    w = csv.writer(f)
    w.writerow(['网络', '位号', '引脚号', '引脚名', '元件值', '封装'])
    for net in sorted(nets):
        for r in sorted(nets[net], key=lambda r: (r['ref'], int(r['pin']) if r['pin'].isdigit() else 0)):
            w.writerow([net, r['ref'], r['pin'], '', r['value'], r['footprint']])

with open(os.path.join(OUT, 'bom.csv'), 'w', newline='', encoding='utf-8') as f:
    w = csv.writer(f)
    w.writerow(['位号', '器件', '值', '封装', '厂商料号', '立创编号', '引脚数'])
    for c in sorted(components, key=lambda c: (re.sub(r'\d+$', '', c['designator']), c['designator'])):
        w.writerow([c['designator'], c['device_title'], c['value'], c['footprint'],
                    c['manufacturer'], c['lcsc'], c['npads']])

model = dict(
    meta=dict(project='Altium_stm32f411校赛小车扩展板_2026-09-24',
              revision='2026-09-27',
              sources=[os.path.basename(EPRO2), os.path.basename(GERBER), os.path.basename(PNP)],
              n_components=len(components), n_nets=len(nets),
              n_connections=sum(len(v) for v in nets.values()),
              note='pin->net taken from Gerber FlyingProbeTesting.json (authoritative); '
                   'through-hole pads de-duplicated (Gerber lists each twice)'),
    components=[{k: v for k, v in c.items() if k != 'pins'} for c in components],
    nets={k: [{'designator': r['ref'], 'pad': r['pin'], 'pin': ''} for r in
              sorted(v, key=lambda r: (r['ref'], int(r['pin']) if r['pin'].isdigit() else 0))]
          for k, v in sorted(nets.items())})
with open(os.path.join(OUT, 'netlist.json'), 'w', encoding='utf-8') as f:
    json.dump(model, f, ensure_ascii=False, indent=1)

open(os.path.join(REV, 'a20_rebuild.log'), 'w', encoding='utf-8').write(log.getvalue())
print("[saved]  netlist.csv / bom.csv / netlist.json  +  a20_rebuild.log")
