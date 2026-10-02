# -*- coding: utf-8 -*-
"""Emit the authoritative 09-27 net register (net -> pins) used for the doc rewrite."""
import json, io, os
R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
fp = json.load(open(os.path.join(R, 'g27', 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
comps = [dict(zip(fp['components']['fields'], r)) for r in fp['components']['rows']]
nets = {}
for p in pins:
    nets.setdefault(p['NET_NAME'], [])
    key = p['PIN_NAME']
    if key not in nets[p['NET_NAME']]:
        nets[p['NET_NAME']].append(key)
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)
P("### 09-27 net register : %d nets, %d distinct pins" % (len(nets), len(set(p['PIN_NAME'] for p in pins))))
P("")
for n in sorted(nets, key=lambda k: (len(nets[k]) == 1, k)):
    v = sorted(nets[n], key=lambda s: (s.rsplit('_', 1)[0], int(s.rsplit('_', 1)[1]) if s.rsplit('_', 1)[1].isdigit() else 0))
    P("%-14s (%2d)  %s" % (n, len(v), "  ".join(v)))
P("")
P("### component placement (mm)  73 items")
P("%-8s %-34s %-30s %9s %9s %5s %s" % ("REF", "DEVICE", "FOOTPRINT", "X", "Y", "ROT", "LYR"))
for c in sorted(comps, key=lambda c: c['COMPONENT_NO']):
    P("%-8s %-34s %-30s %9.3f %9.3f %5s %s" % (c['COMPONENT_NO'], str(c['COMPONENT_NAME'])[:34],
      '', c['X_COORDINATE'] * 0.0254, c['Y_COORDINATE'] * 0.0254, c['ANGLE'], c['LAYER']))
open(os.path.join(R, 'netregister.txt'), 'w', encoding='utf-8').write(out.getvalue())
print(out.getvalue()[:3000])
