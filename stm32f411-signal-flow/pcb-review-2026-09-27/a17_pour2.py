# -*- coding: utf-8 -*-
"""v9: rasterize POURS ONLY and test whether the 8-mil VIN_12V runs sit inside a VIN_12V pour."""
import sys, os, io, json, math
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill
R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27'); RES = 0.02; MIL = 0.0254
XMIN, YMIN, XMAX, YMAX = -7.0, -1.0, 86.0, 59.0
NX = int((XMAX - XMIN) / RES) + 1; NY = int((YMAX - YMIN) / RES) + 1
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)
def poly_mask(verts):
    m = np.zeros((NY, NX), dtype=bool)
    v = np.asarray(verts, dtype=float)
    x1, y1 = v[:, 0], v[:, 1]; x2, y2 = np.roll(x1, -1), np.roll(y1, -1)
    r0 = max(0, int((min(y1.min(), y2.min()) - YMIN) / RES)); r1 = min(NY - 1, int((max(y1.max(), y2.max()) - YMIN) / RES) + 1)
    for r in range(r0, r1 + 1):
        yy = YMIN + (r + 0.5) * RES
        sel = ((y1 <= yy) & (y2 > yy)) | ((y2 <= yy) & (y1 > yy))
        if not sel.any(): continue
        xa, ya, xb, yb = x1[sel], y1[sel], x2[sel], y2[sel]
        t = (yy - ya) / (yb - ya); xs = xa + t * (xb - xa)
        dd = np.where(yb > ya, 1, -1)
        o = np.argsort(xs, kind='stable'); xs = xs[o]; dd = dd[o]
        w = np.cumsum(dd); ep = ((xs - XMIN) / RES).astype(int)
        s = None; pv = 0
        for i in range(len(xs)):
            if pv == 0 and w[i] != 0: s = ep[i]
            elif pv != 0 and w[i] == 0:
                a = max(0, s); b = min(NX, ep[i])
                if b > a: m[r, a:b] = True
            pv = w[i]
    return m

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
fpj = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fpj['pins']['fields'], r)) for r in fpj['pins']['rows']]
labT = np.load(os.path.join(R, '_labT2.npy')); labB = np.load(os.path.join(R, '_labB2.npy'))
MT = np.load(os.path.join(R, '_MT2.npy')); MB = np.load(os.path.join(R, '_MB2.npy'))

def pxi(x, y):
    i = int((x - XMIN) / RES); j = int((y - YMIN) / RES)
    return (i, j) if 0 <= i < NX and 0 <= j < NY else None
parent = {}
def find(a):
    r = a
    while parent.get(r, r) != r: r = parent[r]
    while parent.get(a, a) != a: parent[a], a = r, parent[a]
    return r
def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb: parent[rb] = ra
for i in range(1, int(labT.max()) + 1): parent[('T', i)] = ('T', i)
for i in range(1, int(labB.max()) + 1): parent[('B', i)] = ('B', i)
for (x, y, dia, t) in dpth.holes:
    q = pxi(x, y)
    if not q: continue
    i, j = q; a, b = int(labT[j, i]), int(labB[j, i])
    if a > 0 and b > 0: union(('T', a), ('B', b))
lab2net = {}
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL
    lab = labT if p['LAYER'] == 'T' else labB
    q = pxi(x, y)
    if not q: continue
    i, j = q; c = int(lab[j, i])
    if c > 0 and p['NET_NAME']: lab2net.setdefault(find((p['LAYER'], c)), p['NET_NAME'])

P("rasterizing POURS ONLY ...")
PT = np.zeros((NY, NX), dtype=bool); PB = np.zeros((NY, NX), dtype=bool)
for poly in gtl.regions:
    if len(poly) >= 3: PT |= poly_mask(poly)
for poly in gbl.regions:
    if len(poly) >= 3: PB |= poly_mask(poly)
P("  top pour %.1f mm^2 ; bottom pour %.1f mm^2" % (PT.sum() * RES * RES, PB.sum() * RES * RES))

# pour net per pixel via the full-copper label
pour_net_map = {'T': {}, 'B': {}}
for tag, PP, lab in (('T', PT, labT), ('B', PB, labB)):
    ys, xs = np.where(PP)
    for t in range(0, len(ys), max(1, len(ys) // 20000)):
        y, x = int(ys[t]), int(xs[t])
        c = int(lab[y, x])
        if c > 0:
            nm = lab2net.get(find((tag, c)))
            if nm: pour_net_map[tag][nm] = pour_net_map[tag].get(nm, 0) + 1

P("\n  POUR AREA BY NET (sampled):")
for tag in ('T', 'B'):
    tot = sum(pour_net_map[tag].values()) or 1
    for nm, c in sorted(pour_net_map[tag].items(), key=lambda kv: -kv[1]):
        P("     %s  %-12s  %5.1f%% of that layer's pour" % (tag, nm, 100 * c / tot))

P("\n" + "=" * 100)
P("8-mil VIN_12V RUNS vs VIN_12V POUR COVERAGE")
P("=" * 100)
segs = []
for tag, G, lab, PP in (('T', gtl, labT, PT), ('B', gbl, labB, PB)):
    for (x1, y1, x2, y2, w) in G.draws:
        if abs(w - 0.2032) > 1e-6: continue
        mx, my = (x1 + x2) / 2, (y1 + y2) / 2
        q = pxi(mx, my)
        if not q: continue
        c = int(lab[q[1], q[0]])
        if c <= 0: continue
        if lab2net.get(find((tag, c))) != 'VIN_12V': continue
        L = math.hypot(x2 - x1, y2 - y1)
        # sample 9 points along the segment
        cnt = 0
        for f in np.linspace(0.1, 0.9, 9):
            xx, yy = x1 + (x2 - x1) * f, y1 + (y2 - y1) * f
            qq = pxi(xx, yy)
            if qq and PP[qq[1], qq[0]]: cnt += 1
        segs.append((L, x1, y1, x2, y2, tag, cnt / 9.0))
segs.sort(reverse=True)
tot = sum(s[0] for s in segs)
cov = sum(s[0] * s[6] for s in segs)
P("  segments=%d total=%.1f mm ; pour-covered-equivalent = %.1f mm (%.0f%%)" % (len(segs), tot, cov, 100 * cov / tot))
P("\n  --- runs with the LEAST pour coverage (>=1.5 mm long) ---")
bad = [s for s in segs if s[0] >= 1.5]
bad.sort(key=lambda s: (s[6], -s[0]))
for s in bad[:25]:
    P("     len=%6.2f mm  cov=%3.0f%%  (%7.2f,%7.2f)->(%7.2f,%7.2f) %s" % (s[0], 100 * s[6], s[1], s[2], s[3], s[4], s[5]))
bare = [s for s in segs if s[6] < 0.5]
P("\n  segments with <50%% pour coverage: %d, total %.1f mm" % (len(bare), sum(s[0] for s in bare)))

# VBB pad neighbourhood analysis
P("\n" + "=" * 100); P("A4950 VBB PAD FEED (U6.5 / U7.5)"); P("=" * 100)
padpos = {}
for p in pins: padpos.setdefault(p['PIN_NAME'], (p['PIN_X'] * MIL, p['PIN_Y'] * MIL))
for nm in ('U6_5', 'U7_5', 'U6_6', 'U6_8', 'U7_6', 'U7_8'):
    if nm not in padpos: continue
    x, y = padpos[nm]
    q = pxi(x, y)
    if not q: continue
    i, j = q
    r = int(1.5 / RES)
    win_T = MT[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1]
    winP_T = PT[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1]
    P("  %-6s at (%.3f, %.3f): copper in +-1.5mm = %.2f mm^2, of which POUR = %.2f mm^2 (%.0f%%)"
      % (nm, x, y, win_T.sum() * RES * RES, winP_T.sum() * RES * RES,
         100 * winP_T.sum() / max(1, win_T.sum())))
with open(os.path.join(R, 'a17_pour2.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a17_pour2.txt]")
