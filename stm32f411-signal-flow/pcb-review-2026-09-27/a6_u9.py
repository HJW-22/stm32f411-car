# -*- coding: utf-8 -*-
"""Module outline extraction from silkscreen + RF keep-out inspection around U9."""
import sys, os, io, math, json
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

G27 = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\g27"
MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

gto = Gerber(os.path.join(G27, 'Gerber_TopSilkscreenLayer.GTO'))
gbo = Gerber(os.path.join(G27, 'Gerber_BottomSilkscreenLayer.GBO'))
gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
gts = Gerber(os.path.join(G27, 'Gerber_TopSolderMaskLayer.GTS'))
dnp = Drill(os.path.join(G27, 'Drill_NPTH_Through.DRL'))
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))

P("=" * 96)
P("A) LONG SILKSCREEN SEGMENTS  (>=8 mm) -- module / part outlines, top layer")
P("=" * 96)
segs = []
for (x1, y1, x2, y2, w) in gto.draws:
    L = math.hypot(x2 - x1, y2 - y1)
    if L >= 8.0:
        segs.append((L, x1, y1, x2, y2, w))
segs.sort(reverse=True)
for s in segs:
    P("    len=%7.2f  (%8.3f,%8.3f) -> (%8.3f,%8.3f)  w=%.3f" % s)

P("\n" + "=" * 96)
P("B) SILKSCREEN RECTANGLES >= 10 x 8 mm  (candidate module outlines)")
P("=" * 96)
H = {}
for (x1, y1, x2, y2, w) in gto.draws:
    if abs(y1 - y2) < 0.01:
        H.setdefault(round(y1, 2), []).append((min(x1, x2), max(x1, x2), w))
V = {}
for (x1, y1, x2, y2, w) in gto.draws:
    if abs(x1 - x2) < 0.01:
        V.setdefault(round(x1, 2), []).append((min(y1, y2), max(y1, y2), w))
found = []
for hy, hs in H.items():
    for (hx1, hx2, hw) in hs:
        if hx2 - hx1 < 10: continue
        for hy2, hs2 in H.items():
            if abs(hy2 - hy) < 8 or abs(hy2 - hy) > 22: continue
            for (gx1, gx2, gw) in hs2:
                if abs(gx1 - hx1) < 0.6 and abs(gx2 - hx2) < 0.6:
                    ok = 0
                    for vx, vs in V.items():
                        if abs(vx - hx1) < 0.6 or abs(vx - hx2) < 0.6:
                            for (vy1, vy2, vw) in vs:
                                if abs(vy1 - min(hy, hy2)) < 0.6 and abs(vy2 - max(hy, hy2)) < 0.6:
                                    ok += 1
                    found.append((hx1, min(hy, hy2), hx2, max(hy, hy2), ok, hw))
seen = set()
for (a, b, c, d, ok, hw) in sorted(found, key=lambda t: -(t[2] - t[0]) * (t[3] - t[1])):
    key = (round(a), round(b), round(c), round(d))
    if key in seen: continue
    seen.add(key)
    P("    rect x[%8.3f .. %8.3f]  y[%8.3f .. %8.3f]   %6.2f x %6.2f mm   sides_matched=%d  linewidth=%.3f"
      % (a, c, b, d, c - a, d - b, ok, hw))

P("\n" + "=" * 96)
P("C) U9 (ESP8266) SURROUNDINGS -- silkscreen segments >=2 mm within +-22 mm of (8.89, 12.57)")
P("=" * 96)
cx, cy = 8.890, 12.573
rows = []
for (x1, y1, x2, y2, w) in gto.draws:
    L = math.hypot(x2 - x1, y2 - y1)
    if L >= 2.0 and abs((x1 + x2) / 2 - cx) < 22 and abs((y1 + y2) / 2 - cy) < 22:
        rows.append((L, x1, y1, x2, y2, w))
rows.sort(reverse=True)
for s in rows[:40]:
    P("    len=%7.2f  (%8.3f,%8.3f) -> (%8.3f,%8.3f)  w=%.3f" % s)

P("\n" + "=" * 96)
P("D) COPPER vs SILK AROUND U9 -- occupancy map, 2 mm cells, 24 x 20 mm window")
P("=" * 96)
def occ(G, x0, y0, x1, y1, cell=2.0):
    n = int((x1 - x0) / cell); m = int((y1 - y0) / cell)
    grid = [[0.0] * n for _ in range(m)]
    for (a, b, c, d, w) in G.draws:
        L = math.hypot(c - a, d - b)
        mx, my = (a + c) / 2, (b + d) / 2
        if x0 <= mx < x1 and y0 <= my < y1:
            grid[int((my - y0) / cell)][int((mx - x0) / cell)] += L * w
    return grid
x0, y0, x1, y1 = cx - 12, cy - 10, cx + 12, cy + 10
gt = occ(gtl, x0, y0, x1, y1); gb = occ(gbl, x0, y0, x1, y1)
P("    window x[%.1f..%.1f] y[%.1f..%.1f]  (copper AREA mm^2 per 2x2mm cell)" % (x0, x1, y0, y1))
P("    rows top->bottom (y descending).  format TOP|BOTTOM")
for j in range(len(gt) - 1, -1, -1):
    yy = y0 + (j + 0.5) * 2.0
    P("    y=%6.1f  " % yy + " ".join("%5.2f|%5.2f" % (gt[j][i], gb[j][i]) for i in range(len(gt[j]))))
P("             " + " ".join("%11.1f" % (x0 + (i + 0.5) * 2.0) for i in range(len(gt[0]))))

P("\n" + "=" * 96)
P("E) COPPER PRESENCE IN U9 ANTENNA CANDIDATE ZONES")
P("=" * 96)
def copper_bbox_area(G, x0, y0, x1, y1):
    """crude area: sum of draw length*width + flash areas whose centre is inside"""
    a = 0.0
    for (p, q, r, s, w) in G.draws:
        if x0 <= (p + r) / 2 <= x1 and y0 <= (q + s) / 2 <= y1:
            a += math.hypot(r - p, s - q) * w
    n = 0
    for (fx, fy, ac) in G.flashes:
        if x0 <= fx <= x1 and y0 <= fy <= y1: n += 1
    return a, n
zones = {
    'module body (pins y=12.57)': (2.0, 8.0, 16.0, 17.0),
    'BELOW header  y -8..-2 mm': (0.0, 4.0, 18.0, 10.5),
    'ABOVE header  y +2..+8 mm': (0.0, 14.5, 18.0, 21.0),
    'RIGHT of pin1 x +14..+22': (15.5, 4.0, 24.0, 21.0),
    'LEFT  of pin6 x -8..-2': (-5.0, 4.0, 2.3, 21.0),
}
for k, (a, b, c, d) in zones.items():
    at, nt = copper_bbox_area(gtl, a, b, c, d)
    ab, nb = copper_bbox_area(gbl, a, b, c, d)
    P("    %-30s  TOP area=%8.2f mm^2 flash=%-4d | BOTTOM area=%8.2f mm^2 flash=%-4d"
      % (k, at, nt, ab, nb))

P("\n" + "=" * 96)
P("F) NPTH + BIG HOLES vs U9 / SCREW5 / SCREW6")
P("=" * 96)
for (x, y, dia, t) in dnp.holes:
    P("    NPTH dia=%.3f at (%.3f, %.3f)" % (dia, x, y))
for (x, y, dia, t) in dpth.holes:
    if dia >= 3.0:
        P("    PTH  dia=%.4f at (%.3f, %.3f)" % (dia, x, y))

with open('a6_u9.txt', 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a6_u9.txt]")
