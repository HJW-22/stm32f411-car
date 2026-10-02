# -*- coding: utf-8 -*-
"""v8: 12V/5V path width with correct seeds + are the 8mil VIN_12V runs inside a pour?"""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Drill, Gerber
from collections import defaultdict
R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27'); RES = 0.02; MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)
MT = np.load(os.path.join(R, '_MT2.npy')); MB = np.load(os.path.join(R, '_MB2.npy'))
labT = np.load(os.path.join(R, '_labT2.npy')); labB = np.load(os.path.join(R, '_labB2.npy'))
NY, NX = MT.shape; XMIN, YMIN = -7.0, -1.0
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
fpj = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fpj['pins']['fields'], r)) for r in fpj['pins']['rows']]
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
def netmask(net):
    m = np.zeros_like(MT)
    for tagx, lab, M, n in (('T', labT, MT, int(labT.max())), ('B', labB, MB, int(labB.max()))):
        sel = np.zeros(n + 1, dtype=bool)
        for i in range(1, n + 1):
            if lab2net.get(find((tagx, i))) == net: sel[i] = True
        if sel.any(): m |= sel[lab]
    return m
padpos = {}
for p in pins: padpos.setdefault(p['PIN_NAME'], (p['PIN_X'] * MIL, p['PIN_Y'] * MIL))
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
def region(px, py, rad=1.1):
    i, j = pxi(px, py); r = int(rad / RES)
    z = np.zeros_like(MT); z[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1] = True; return z

P("=" * 100); P("MIN CONTINUOUS CONDUCTOR WIDTH  (corrected seeds)"); P("=" * 100)
test = {
 'VIN_12V':   (['Q1_1', 'Q1_2', 'Q1_3', 'C14_1', 'U4_1'], ['U6_5', 'U7_5']),
 'VCC_+5V':   (['CN1_6', 'U3_1', 'U9_6', 'U8_1'], ['U2_5', 'L1_2', 'U3_1']),
}
# show the net of Q1 pins first
for p in pins:
    if p['PIN_NAME'].startswith('Q1_') or p['PIN_NAME'].startswith('U2_') or p['PIN_NAME'].startswith('U1_'):
        P("   %-10s -> %s" % (p['PIN_NAME'], p['NET_NAME']))
for net, (srcs, dsts) in test.items():
    m = netmask(net)
    S = np.zeros_like(m); T = np.zeros_like(m)
    for s in srcs:
        if s in padpos: S |= region(*padpos[s])
    for d in dsts:
        if d in padpos: T |= region(*padpos[d])
    S &= m; T &= m
    P("\n  %-12s copper=%.2f mm^2  seedpx=%d targetpx=%d" % (net, m.sum() * RES * RES, S.sum(), T.sum()))
    if not S.any() or not T.any():
        P("      seed or target not on net - skipped"); continue
    best = 0
    for k in range(0, 120):
        er = ndimage.binary_erosion(m, structure=st, iterations=k) if k else m
        if not er.any(): break
        l2, _ = ndimage.label(er, structure=st)
        ss = set(np.unique(l2[S])) - {0}; tt = set(np.unique(l2[T])) - {0}
        if ss & tt: best = k
        elif k > best + 3: break
    P("      >>> min width = %.3f mm (%.1f mil)" % (2 * best * RES, 2 * best * RES / MIL))

# ---- are the 8-mil VIN_12V runs inside a pour?
P("\n" + "=" * 100); P("ARE THE 8 mil VIN_12V RUNS COVERED BY A VIN_12V POUR ?"); P("=" * 100)
gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
# point-in-pour test using even-odd on region contours (fine for a coarse membership test)
def in_pour(polys, x, y):
    c = 0
    for poly in polys:
        n = len(poly)
        for i in range(n):
            x1, y1 = poly[i]; x2, y2 = poly[(i + 1) % n]
            if ((y1 > y) != (y2 > y)):
                xin = x1 + (y - y1) * (x2 - x1) / (y2 - y1)
                if x < xin: c += 1
    return c % 2 == 1
# precompute per-pour area and net via raster label at an interior point
pour_net = {}
for tag, G, lab in (('T', gtl, labT), ('B', gbl, labB)):
    for k, poly in enumerate(G.regions):
        if len(poly) < 3: continue
        xs = [p[0] for p in poly]; ys = [p[1] for p in poly]
        cx, cy = sum(xs) / len(xs), sum(ys) / len(ys)
        q = pxi(cx, cy)
        nm = '?'
        if q:
            c = int(lab[q[1], q[0]])
            if c > 0: nm = lab2net.get(find((tag, c)), '?')
        pour_net[(tag, k)] = (nm, min(xs), min(ys), max(xs), max(ys))
P("  pours on TOP (GTL): %d ; BOTTOM (GBL): %d" % (len(gtl.regions), len(gbl.regions)))
cnt = defaultdict(int)
for (tag, k), (nm, a, b, c, d) in pour_net.items(): cnt[(tag, nm)] += 1
for k in sorted(cnt): P("     %s  net=%-12s  blocks=%d" % (k[0], k[1], cnt[k]))

segs = []
for tag, G, lab in (('T', gtl, labT), ('B', gbl, labB)):
    for (x1, y1, x2, y2, w) in G.draws:
        if abs(w - 0.2032) > 1e-6: continue
        mx, my = (x1 + x2) / 2, (y1 + y2) / 2
        q = pxi(mx, my)
        if not q: continue
        c = int(lab[q[1], q[0]])
        if c <= 0: continue
        if lab2net.get(find((tag, c))) != 'VIN_12V': continue
        L = math.hypot(x2 - x1, y2 - y1)
        # is the midpoint inside any pour of the same layer?
        polys = gtl.regions if tag == 'T' else gbl.regions
        inside = in_pour(polys, mx, my)
        segs.append((L, x1, y1, x2, y2, tag, inside))
segs.sort(reverse=True)
tot = sum(s[0] for s in segs); ins = sum(s[0] for s in segs if s[6])
P("\n  8mil VIN_12V segments: %d, total %.1f mm ; inside a pour: %.1f mm (%.0f%%) ; NOT inside a pour: %.1f mm"
  % (len(segs), tot, ins, 100 * ins / tot, tot - ins))
P("  --- the segments NOT covered by a pour (longest first) ---")
bare = [s for s in segs if not s[6]]
bare.sort(reverse=True)
for s in bare[:20]:
    P("     %6.2f mm  (%7.2f,%7.2f)->(%7.2f,%7.2f)  %s" % (s[0], s[1], s[2], s[3], s[4], s[5]))
P("  total bare 8-mil VIN_12V copper = %.1f mm over %d segments" % (sum(s[0] for s in bare), len(bare)))

with open(os.path.join(R, 'a16_pour.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a16_pour.txt]")
