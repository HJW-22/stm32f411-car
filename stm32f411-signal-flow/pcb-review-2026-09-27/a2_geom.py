# -*- coding: utf-8 -*-
import sys, os, math, io, zipfile, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

D27 = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\g27"
D26 = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\g26"
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

def load(d, fn):
    p = os.path.join(d, fn)
    return Drill(p) if fn.endswith('.DRL') else Gerber(p)

P("=" * 90); P("A. DRILL TABLE  09-26  vs  09-27"); P("=" * 90)
for fn in ('Drill_NPTH_Through.DRL', 'Drill_PTH_Through.DRL', 'Drill_PTH_Through_Via.DRL'):
    a = load(D26, fn); b = load(D27, fn)
    P("\n%-32s   OLD=%d holes   NEW=%d holes   delta=%+d" % (fn, len(a.holes), len(b.holes), len(b.holes)-len(a.holes)))
    tools = sorted(set(list(a.tools.values()) + list(b.tools.values())))
    ca = {}
    for (x, y, dia, t) in a.holes: ca[round(dia, 4)] = ca.get(round(dia, 4), 0) + 1
    cb = {}
    for (x, y, dia, t) in b.holes: cb[round(dia, 4)] = cb.get(round(dia, 4), 0) + 1
    for d in sorted(set(list(ca.keys()) + list(cb.keys()))):
        o = ca.get(d, 0); n = cb.get(d, 0)
        flag = "" if o == n else "   <<< CHANGED"
        P("    dia %8.5f mm (%6.2f mil)   old=%-5d new=%-5d  %+d%s" % (d, d/0.0254, o, n, n-o, flag))

P("\n" + "=" * 90); P("B. ALL >=1.4mm PLATED HOLES (mounting / connectors) in 09-27"); P("=" * 90)
b = load(D27, 'Drill_PTH_Through.DRL')
for (x, y, dia, t) in sorted(b.holes, key=lambda h: (-h[2], h[0], h[1])):
    if dia >= 1.39:
        P("    %-4s dia=%.4f  at ( %8.4f , %8.4f )" % (t, dia, x, y))

P("\n" + "=" * 90); P("C. BOARD OUTLINE ENDPOINT BBOX"); P("=" * 90)
for tag, d in (('OLD 09-26', D26), ('NEW 09-27', D27)):
    G = Gerber(os.path.join(d, 'Gerber_BoardOutlineLayer.GKO'))
    xs = []; ys = []
    for (x1, y1, x2, y2, w) in G.draws:
        xs += [x1, x2]; ys += [y1, y2]
    for (x1, y1, x2, y2, cx, cy, ccw, w) in G.arcs:
        xs += [x1, x2]; ys += [y1, y2]
    P("    %s  endpoints x[%.4f .. %.4f]  y[%.4f .. %.4f]  =>  %.4f x %.4f mm"
      % (tag, min(xs), max(xs), min(ys), max(ys), max(xs)-min(xs), max(ys)-min(ys)))
    P("           outline aperture(s): %s" % {k: v.params for k, v in G.apertures.items()})

P("\n" + "=" * 90); P("D. ANNULAR RING  (drill dia vs copper pad dia at same coord, both layers)"); P("=" * 90)
gtl = Gerber(os.path.join(D27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(D27, 'Gerber_BottomLayer.GBL'))
via = load(D27, 'Drill_PTH_Through_Via.DRL')
pth = load(D27, 'Drill_PTH_Through.DRL')

def pad_dias(G, x, y, tol=0.02):
    r = []
    for (fx, fy, ac) in G.flashes:
        if abs(fx-x) <= tol and abs(fy-y) <= tol:
            ap = G.apertures.get(ac)
            if ap: r.append((ap.shape, ap.w, ap.h))
    return r

rows = []
for (x, y, dia, t) in via.holes:
    tp = pad_dias(gtl, x, y); bp = pad_dias(gbl, x, y)
    allp = tp + bp
    if not allp:
        rows.append((dia, x, y, None, None, "NO PAD FLASH FOUND"))
        continue
    w = min(p[1] for p in allp)
    ring = (w - dia) / 2.0
    rows.append((dia, x, y, w, ring, ""))

from collections import defaultdict
agg = defaultdict(lambda: [999, 0, None])
for (dia, x, y, w, ring, err) in rows:
    if err:
        P("    !! %s at (%.4f, %.4f) dia=%.4f" % (err, x, y, dia)); continue
    k = (round(dia, 4), round(w, 4))
    agg[k][0] = min(agg[k][0], ring)
    agg[k][1] += 1
P("    %-10s %-10s %-6s %-10s %s" % ("drill", "pad", "count", "min_ring", "JLC 2L min ring 0.13mm"))
for (dia, w) in sorted(agg):
    mn, c, _ = agg[(dia, w)]
    P("    %-10.4f %-10.4f %-6d %-10.4f %s" % (dia, w, c, mn, "OK" if mn >= 0.13 else "*** BELOW ***"))

P("\n" + "=" * 90); P("E. COMPONENT (>=0.9mm) HOLE ANNULAR RING"); P("=" * 90)
agg2 = defaultdict(lambda: [999, 0])
bad = []
for (x, y, dia, t) in pth.holes:
    if dia < 0.85: continue
    allp = pad_dias(gtl, x, y, 0.03) + pad_dias(gbl, x, y, 0.03)
    if not allp:
        bad.append((dia, x, y, 'no pad at hole coord (NPTH-like or pad centre mismatch)')); continue
    w = min(p[1] for p in allp)
    ring = (w - dia) / 2.0
    agg2[(round(dia, 3), round(w, 3))][0] = min(agg2[(round(dia, 3), round(w, 3))][0], ring)
    agg2[(round(dia, 3), round(w, 3))][1] += 1
for k in sorted(agg2):
    mn, c = agg2[k]
    P("    drill %-8.3f pad %-8.3f count=%-4d min_ring=%.4f  %s" % (k[0], k[1], c, mn, "OK" if mn >= 0.13 else ("*** BELOW 0.13 ***" if mn>0 else "NEGATIVE")))
for r in bad[:20]:
    P("    !! %s" % (r,))
P("    (%d holes with no copper flash at the drill coordinate)" % len(bad))

P("\n" + "=" * 90); P("F. COPPER POUR (G36 regions) + FLASH PAD COUNTS"); P("=" * 90)
for tag, d in (('OLD 09-26', D26), ('NEW 09-27', D27)):
    for fn in ('Gerber_TopLayer.GTL', 'Gerber_BottomLayer.GBL'):
        G = Gerber(os.path.join(d, fn))
        P("    %s %-24s  regions(polygons)=%-4d  regionVertices=%-6d  flashes=%-5d  headerCopperAreas=%s"
          % (tag, fn, len(G.regions), sum(len(r) for r in G.regions), len(G.flashes), G.copper_areas))

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'a2_geom.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("\n[saved a2_geom.txt]")
