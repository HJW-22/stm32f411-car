# -*- coding: utf-8 -*-
"""Find the U9 COMPONENT record in the PCB document (placement + transform)."""
import json, io, re

P = r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\ep27\Altium_stm32f411校赛小车扩展板_2026-09-24.epru'
lines = [l.rstrip('|') for l in open(P, encoding='utf-8', errors='replace').read().split('\n')]
PCB_START = 11655
print("PCB doc starts at line", PCB_START, "of", len(lines))

out = io.StringIO()
def W(*a):
    print(*a); print(*a, file=out)

# collect ATTR designator records and COMPONENT records in the PCB doc
comp = []
cur = None
for idx in range(PCB_START, len(lines)):
    ln = lines[idx]
    if '||' not in ln: continue
    try:
        h = json.loads(ln.split('||', 1)[0]); b = json.loads(ln.split('||', 1)[1])
    except Exception:
        continue
    ty = h.get('type')
    if ty == 'COMPONENT':
        if cur: comp.append(cur)
        cur = dict(line=idx, rec=b, attrs={})
    elif ty == 'ATTR' and cur is not None:
        k = b.get('key')
        if k in ('Designator', 'Device', 'Footprint', 'Name', 'Value', 'Unique ID'):
            cur['attrs'][k] = b.get('value')
if cur: comp.append(cur)

W("COMPONENT records in PCB doc: %d" % len(comp))
u9 = [c for c in comp if c['attrs'].get('Designator') == 'U9']
W("\nU9 candidates: %d" % len(u9))
for c in u9:
    W("  line=%d" % c['line'])
    W("  attrs=%s" % json.dumps(c['attrs'], ensure_ascii=False))
    W("  rec=%s" % json.dumps(c['rec'], ensure_ascii=False))

# also dump the raw neighbourhood of the U9 component
if u9:
    i = u9[0]['line']
    W("\n--- raw lines around U9 ---")
    for j in range(max(PCB_START, i - 6), min(len(lines), i + 6)):
        W("  L%-6d %s" % (j, lines[j][:300]))

# compare: dump all components with their x/y/angle/layer
W("\n===== ALL COMPONENTS (PCB doc) =====")
for c in comp:
    r = c['rec']
    W("  %-6s x=%-12s y=%-12s angle=%-8s layer=%-6s mirror=%-6s fp=%s" %
      (c['attrs'].get('Designator'), r.get('x'), r.get('y'), r.get('angle'),
       r.get('layerId'), r.get('mirror'), str(c['attrs'].get('Footprint'))[:30]))

with open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\a10_comp.txt', 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("[saved a10_comp.txt]")
