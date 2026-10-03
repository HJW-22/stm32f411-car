# -*- coding: utf-8 -*-
import sys, os, io
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xlsx import read_xlsx

OLD = r"C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx"
NEW = r"C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_27.xlsx"
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

def load(p):
    rows = read_xlsx(p)
    hdr = rows[0]
    d = {}
    for r in rows[1:]:
        if not r or not r[0] or r[0] == 'Designator':
            continue
        rec = dict(zip(hdr, r))
        def num(k):
            v = rec.get(k, '')
            return float(v.replace('mm', '')) if v not in ('', None) else None
        d[rec['Designator']] = dict(dev=rec.get('Device'), fp=rec.get('Footprint'),
                                    x=num('Mid X'), y=num('Mid Y'),
                                    px=num('Pad X'), py=num('Pad Y'),
                                    pins=rec.get('Pins'), layer=rec.get('Layer'),
                                    rot=rec.get('Rotation'), smd=rec.get('SMD'),
                                    val=rec.get('Comment'))
    return d

o = load(OLD); n = load(NEW)
P("=" * 92)
P("PICK & PLACE  09-26 (%d parts)  vs  09-27 (%d parts)" % (len(o), len(n)))
P("=" * 92)
P("\n-- designators only in OLD: %s" % sorted(set(o) - set(n)))
P("-- designators only in NEW: %s" % sorted(set(n) - set(o)))

P("\n-- MOVED / CHANGED parts --")
P("%-8s %-28s %-22s %-22s %-9s %s" % ("REF", "DEVICE", "OLD (x,y,rot,layer)", "NEW (x,y,rot,layer)", "DELTA", "FLAG"))
for k in sorted(set(o) & set(n)):
    a, b = o[k], n[k]
    dx = (b['x'] - a['x']) if (a['x'] is not None and b['x'] is not None) else 0
    dy = (b['y'] - a['y']) if (a['y'] is not None and b['y'] is not None) else 0
    dist = (dx * dx + dy * dy) ** 0.5
    fl = []
    if dist > 0.005: fl.append("MOVED %.3fmm" % dist)
    if a['rot'] != b['rot']: fl.append("ROT %s->%s" % (a['rot'], b['rot']))
    if a['layer'] != b['layer']: fl.append("LAYER %s->%s" % (a['layer'], b['layer']))
    if a['fp'] != b['fp']: fl.append("FOOTPRINT %s -> %s" % (a['fp'], b['fp']))
    if a['dev'] != b['dev']: fl.append("DEVICE %s -> %s" % (a['dev'], b['dev']))
    if a['val'] != b['val']: fl.append("VALUE %s -> %s" % (a['val'], b['val']))
    if a['pins'] != b['pins']: fl.append("PINS %s -> %s" % (a['pins'], b['pins']))
    if fl:
        P("%-8s %-28s %-22s %-22s %+7.3f,%+7.3f  %s" % (k, str(b['dev'])[:28],
          "%.3f,%.3f,%s,%s" % (a['x'], a['y'], a['rot'], a['layer']),
          "%.3f,%.3f,%s,%s" % (b['x'], b['y'], b['rot'], b['layer']), dx, dy, "; ".join(fl)))

P("\n" + "=" * 92)
P("KEY PARTS in 09-27  (Mid X/Y = component centre, mm, origin = board bbox lower-left)")
P("=" * 92)
P("%-8s %-34s %-30s %-10s %-10s %-6s %-5s %-6s" % ("REF", "DEVICE", "FOOTPRINT", "X", "Y", "ROT", "LAYER", "PINS"))
for k in ('U5', 'U9', 'U8', 'U6', 'U7', 'LCD1', 'U10', 'CN1', 'CN2', 'CN3', 'CN4', 'U1', 'U11', 'U12'):
    if k in n:
        b = n[k]
        P("%-8s %-34s %-30s %-10.3f %-10.3f %-6s %-5s %-6s" % (k, str(b['dev'])[:34], str(b['fp'])[:30], b['x'], b['y'], b['rot'], b['layer'], b['pins']))

P("\n-- ALL parts sorted by X (to see what sits near the 2 new 3.2mm holes at (58.42,45.16) & (71.92,45.16)) --")
P("%-8s %-30s %-9s %-9s %-5s %-4s" % ("REF", "DEVICE", "X", "Y", "ROT", "LYR"))
for k in sorted(n, key=lambda k: n[k]['x']):
    b = n[k]
    if 50 <= b['x'] <= 80 and 38 <= b['y'] <= 54:
        P("%-8s %-30s %-9.3f %-9.3f %-5s %-4s   <== NEAR NEW HOLES" % (k, str(b['dev'])[:30], b['x'], b['y'], b['rot'], b['layer']))

P("\n-- Bottom-layer parts --")
for k in sorted(n):
    if n[k]['layer'] == 'B':
        b = n[k]
        P("   %-8s %-34s %-30s (%.3f, %.3f) rot=%s pins=%s" % (k, str(b['dev'])[:34], str(b['fp'])[:30], b['x'], b['y'], b['rot'], b['pins']))

P("\n-- Large/thru-hole parts with Y > 40 (top edge zone) --")
for k in sorted(n, key=lambda k: -n[k]['y']):
    b = n[k]
    if b['y'] > 40:
        P("   %-8s %-34s (%.3f, %.3f) rot=%s lyr=%s" % (k, str(b['dev'])[:34], b['x'], b['y'], b['rot'], b['layer']))

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'a3_pnp.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("\n[saved a3_pnp.txt]")
