# -*- coding: utf-8 -*-
import sys, os, math, json, io
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

BASE = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\g27"
out = io.StringIO()
def P(*a):
    print(*a)
    print(*a, file=out)

P("=" * 78)
P("GERBER 09-27 LAYER FINGERPRINTS")
P("=" * 78)
files = sorted(os.listdir(BASE))
g = {}
for fn in files:
    if fn.endswith('.DRL'):
        d = Drill(os.path.join(BASE, fn))
        P("\n[Drill] %s  ts=%s" % (fn, d.timestamp))
        bt = d.by_tool()
        tot = 0
        for t in sorted(bt, key=lambda k: d.tools[k]):
            n = len(bt[t]); tot += n
            P("   %-4s dia=%.5f mm (%6.2f mil)  count=%d" % (t, d.tools[t], d.tools[t]/0.0254, n))
        P("   TOTAL holes = %d" % tot)
        d.tools_all = d.tools
        g[fn] = d
    elif fn.endswith(('.GTL', '.GBL', '.GTS', '.GBS', '.GTO', '.GBO', '.GKO', '.GDD', '.GTP', '.GDL')):
        try:
            G = Gerber(os.path.join(BASE, fn))
        except Exception as e:
            P("\n[Gerber] %s  PARSE FAIL %s" % (fn, e)); continue
        P("\n[Gerber] %-34s layer=%-22s ts=%s" % (fn, G.layer, G.timestamp))
        P("   apertures=%d  flashes=%d  draws=%d  arcs=%d  regions=%d  copperAreas=%s"
          % (len(G.apertures), len(G.flashes), len(G.draws), len(G.arcs), len(G.regions), G.copper_areas))
        if G.bbox:
            P("   bbox = (%.4f, %.4f) -> (%.4f, %.4f)   [%.4f x %.4f]"
              % (G.bbox[0], G.bbox[1], G.bbox[2], G.bbox[3], G.bbox[2]-G.bbox[0], G.bbox[3]-G.bbox[1]))
        g[fn] = G

P("\n" + "=" * 78)
P("APERTURE LISTS (copper layers)")
P("=" * 78)
for fn in ('Gerber_TopLayer.GTL', 'Gerber_BottomLayer.GBL'):
    G = g.get(fn)
    if not G: continue
    P("\n%s" % fn)
    for code in sorted(G.apertures, key=lambda c: int(c[1:])):
        ap = G.apertures[code]
        n = sum(1 for f in G.flashes if f[2] == code)
        used = sum(1 for d in G.draws if abs(d[4]-ap.w) < 1e-6) if ap.shape == 'C' else 0
        P("   %-6s %-3s %-22s flash=%-5d drawwidth_use=%d" % (code, ap.shape, ap.params, n, used))

P("\n" + "=" * 78)
P("TRACE WIDTH HISTOGRAM")
P("=" * 78)
for fn in ('Gerber_TopLayer.GTL', 'Gerber_BottomLayer.GBL'):
    G = g.get(fn)
    if not G: continue
    P("\n%s" % fn)
    st = G.trace_stats()
    tt = 0
    for w in sorted(st):
        c, L = st[w]; tt += L
        P("   %8.4f mm (%6.2f mil)  segs=%-5d len=%9.2f mm" % (w, w/0.0254, c, L))
    P("   TOTAL len = %.2f mm" % tt)

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'a1_header.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("\n[saved a1_header.txt]")
