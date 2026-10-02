# -*- coding: utf-8 -*-
"""v2: correct vertical bridging for ALL plated holes + slit healing + clearance."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

G27 = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\g27"
RES = 0.04
MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
PF = fp['pins']['fields']
pins = [dict(zip(PF, r)) for r in fp['pins']['rows']]

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
dvia = Drill(os.path.join(G27, 'Drill_PTH_Through_Via.DRL'))
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
dnp = Drill(os.path.join(G27, 'Drill_NPTH_Through.DRL'))

XMIN, YMIN, XMAX, YMAX = -7.0, -1.0, 86.0, 59.0
NX = int((XMAX - XMIN) / RES) + 1
NY = int((YMAX - YMIN) / RES) + 1

def poly_mask(verts):
    m = np.zeros((NY, NX), dtype=bool)
    v = np.asarray(verts, dtype=float)
    x1, y1 = v[:, 0], v[:, 1]
    x2, y2 = np.roll(x1, -1), np.roll(y1, -1)
    r0 = max(0, int((min(y1.min(), y2.min()) - YMIN) / RES))
    r1 = min(NY - 1, int((max(y1.max(), y2.max()) - YMIN) / RES) + 1)
    for r in range(r0, r1 + 1):
        yy = YMIN + (r + 0.5) * RES
        sel = ((y1 <= yy) & (y2 > yy)) | ((y2 <= yy) & (y1 > yy))
        if not sel.any(): continue
        xa, ya, xb, yb = x1[sel], y1[sel], x2[sel], y2[sel]
        t = (yy - ya) / (yb - ya)
        xs = xa + t * (xb - xa)
        dirs = np.where(yb > ya, 1, -1)
        o = np.argsort(xs, kind='stable'); xs = xs[o]; dirs = dirs[o]
        w = np.cumsum(dirs)
        ep = ((xs - XMIN) / RES).astype(int)
        start = None; prev = 0
        for i in range(len(xs)):
            if prev == 0 and w[i] != 0: start = ep[i]
            elif prev != 0 and w[i] == 0:
                a = max(0, start); b = min(NX, ep[i])
                if b > a: m[r, a:b] = True
            prev = w[i]
    return m

def blit(m, r):
    if r is None: return
    i0, j0, mm = r
    m[j0:j0 + mm.shape[0], i0:i0 + mm.shape[1]] |= mm

def disc_mask(cx, cy, d):
    r = d / 2.0
    i0 = max(0, int((cx - r - XMIN) / RES)); i1 = min(NX - 1, int((cx + r - XMIN) / RES) + 1)
    j0 = max(0, int((cy - r - YMIN) / RES)); j1 = min(NY - 1, int((cy + r - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    return (i0, j0, ((xs[None, :] - cx) ** 2 + (ys[:, None] - cy) ** 2) <= (r + 0.5 * RES) ** 2)

def rect_mask(cx, cy, w, h):
    R = math.hypot(w, h) / 2 + RES
    i0 = max(0, int((cx - R - XMIN) / RES)); i1 = min(NX - 1, int((cx + R - XMIN) / RES) + 1)
    j0 = max(0, int((cy - R - YMIN) / RES)); j1 = min(NY - 1, int((cy + R - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    return (i0, j0, (np.abs(xs[None, :] - cx) <= w / 2 + 0.5 * RES) & (np.abs(ys[:, None] - cy) <= h / 2 + 0.5 * RES))

def seg_mask(x1, y1, x2, y2, w):
    r = w / 2.0
    i0 = max(0, int((min(x1, x2) - r - XMIN) / RES)); i1 = min(NX - 1, int((max(x1, x2) + r - XMIN) / RES) + 1)
    j0 = max(0, int((min(y1, y2) - r - YMIN) / RES)); j1 = min(NY - 1, int((max(y1, y2) + r - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    dx = xs[None, :] - x1; dy = ys[:, None] - y1
    L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
    t = np.clip((dx * (x2 - x1) + dy * (y2 - y1)) / L2, 0, 1) if L2 > 1e-12 else np.zeros_like(dx)
    return (i0, j0, (xs[None, :] - (x1 + t * (x2 - x1))) ** 2 + (ys[:, None] - (y1 + t * (y2 - y1))) ** 2 <= (r + 0.5 * RES) ** 2)

def rasterize(G):
    m = np.zeros((NY, NX), dtype=bool)
    for poly in G.regions:
        if len(poly) >= 3: m |= poly_mask(poly)
    for (x1, y1, x2, y2, w) in G.draws:
        blit(m, seg_mask(x1, y1, x2, y2, max(w, RES)))
    for (x1, y1, x2, y2, cx, cy, ccw, w) in G.arcs:
        a0 = math.atan2(y1 - cy, x1 - cx); a1 = math.atan2(y2 - cy, x2 - cx)
        R = math.hypot(x1 - cx, y1 - cy); d = a1 - a0
        while d > math.pi: d -= 2 * math.pi
        while d < -math.pi: d += 2 * math.pi
        if ccw and d < 0: d += 2 * math.pi
        if (not ccw) and d > 0: d -= 2 * math.pi
        n = max(4, int(abs(d) * R / (RES)))
        prev = None
        for k in range(n + 1):
            a = a0 + d * k / n
            pt = (cx + R * math.cos(a), cy + R * math.sin(a))
            if prev: blit(m, seg_mask(prev[0], prev[1], pt[0], pt[1], max(w, RES)))
            prev = pt
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if not ap: continue
        if ap.shape == 'C': blit(m, disc_mask(fx, fy, ap.w))
        elif ap.shape in ('R', 'O'): blit(m, rect_mask(fx, fy, ap.w, ap.h))
        elif ap.shape == 'P': blit(m, disc_mask(fx, fy, ap.w))
    return m

P("rasterizing ...")
MT0 = rasterize(gtl); MB0 = rasterize(gbl)

# heal 1-2 px keyhole-slit artefacts (min real clearance is >=0.2mm = 5px)
st = np.ones((5, 5), dtype=bool)
MT = ndimage.binary_closing(MT0, structure=st, iterations=1)
MB = ndimage.binary_closing(MB0, structure=st, iterations=1)
P("closing healed top: %d -> %d px ; bottom: %d -> %d px"
  % (MT0.sum(), MT.sum(), MB0.sum(), MB.sum()))

# board mask: kill everything outside the outline (bounding box is enough for copper)
# vertical bridges = every plated hole
P("bridging plated holes ...")
for (x, y, dia, t) in dpth.holes:
    r = disc_mask(x, y, max(dia, 0.30))
    blit(MT, r); blit(MB, r)

struct = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
labT, nT = ndimage.label(MT, structure=struct)
labB, nB = ndimage.label(MB, structure=struct)
P("components: top=%d bottom=%d" % (nT, nB))

parent = {}
def find(a):
    r = a
    while parent.get(r, r) != r: r = parent[r]
    while parent.get(a, a) != a: parent[a], a = r, parent[a]
    return r
def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb: parent[rb] = ra
for i in range(1, nT + 1): parent[('T', i)] = ('T', i)
for i in range(1, nB + 1): parent[('B', i)] = ('B', i)

def px_of(x, y):
    i = int((x - XMIN) / RES); j = int((y - YMIN) / RES)
    return (i, j) if 0 <= i < NX and 0 <= j < NY else None

for (x, y, dia, t) in dpth.holes:
    q = px_of(x, y)
    if not q: continue
    i, j = q
    a, b = labT[j, i], labB[j, i]
    if a > 0 and b > 0: union(('T', a), ('B', b))

pad_recs = []
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL; lay = p['LAYER']
    lab = labT if lay == 'T' else labB
    q = px_of(x, y); comp = 0
    if q:
        i, j = q
        if lab[j, i] > 0: comp = lab[j, i]
        else:
            for rad in (1, 2, 3, 5, 8):
                sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
                if sub.any(): comp = int(sub.max()); break
    pad_recs.append(dict(pin=p['PIN_NAME'], net=p['NET_NAME'], x=x, y=y, layer=lay, comp=comp,
                         key=('T', comp) if lay == 'T' else ('B', comp),
                         sx=p['PAD_SIZEX'] * MIL, sy=p['PAD_SIZEY'] * MIL,
                         hole=p['HOLE_SIZE'] * MIL, ptype=p['PIN_TYPE'],
                         shape=p['PAD_SHAPE']))
for r in pad_recs: r['root'] = find(r['key'])

from collections import defaultdict
root_nets = defaultdict(set); root_pins = defaultdict(list)
for r in pad_recs:
    root_pins[r['root']].append(r)
    if r['net']: root_nets[r['root']].add(r['net'])

P("\n" + "=" * 96)
P("1) SHORT CHECK")
P("=" * 96)
shorts = {k: v for k, v in root_nets.items() if len(v) > 1}
if not shorts: P("   *** NO SHORTS ***")
for k, v in sorted(shorts.items(), key=lambda kv: -len(kv[1])):
    P("   !! island %s touches %d nets: %s" % (k, len(v), sorted(v)))
    for r in root_pins[k][:16]:
        P("        %-14s net=%-14s (%8.3f,%8.3f) %s" % (r['pin'], r['net'], r['x'], r['y'], r['layer']))

area = defaultdict(float)
for i in range(1, nT + 1):
    a = int((labT == i).sum())
    if a: area[find(('T', i))] += a * RES * RES
for i in range(1, nB + 1):
    a = int((labB == i).sum())
    if a: area[find(('B', i))] += a * RES * RES

allroots = set(find(('T', i)) for i in range(1, nT + 1)) | set(find(('B', i)) for i in range(1, nB + 1))
dead = sorted([r for r in allroots if r not in root_pins], key=lambda r: -area[r])
P("\n" + "=" * 96)
P("2) DEAD COPPER ISLANDS (no pad attached) -- %d islands, %.2f mm^2" % (len(dead), sum(area[r] for r in dead)))
P("=" * 96)
def centroid(root):
    for tag, lab in (('T', labT), ('B', labB)):
        idx = [i for i in range(1, (nT if tag == 'T' else nB) + 1) if find((tag, i)) == root]
        pts = []
        for i in idx:
            ys, xs = np.where(lab == i)
            if len(xs): pts.append((xs.mean(), ys.mean(), len(xs)))
        if pts:
            tot = sum(p[2] for p in pts)
            cx = sum(p[0] * p[2] for p in pts) / tot; cy = sum(p[1] * p[2] for p in pts) / tot
            return tag, XMIN + cx * RES, YMIN + cy * RES
    return '?', 0, 0
for r in dead[:45]:
    tag, cx, cy = centroid(r)
    P("    %-10s area=%8.3f mm^2   centre=(%7.2f, %7.2f)" % (str(r), area[r], cx, cy))

net_roots = defaultdict(set)
for r in pad_recs:
    if r['net']: net_roots[r['net']].add(r['root'])
split = {k: v for k, v in net_roots.items() if len(v) > 1}
P("\n" + "=" * 96)
P("3) NET CONTINUITY: %d nets, %d split across >1 island" % (len(net_roots), len(split)))
P("=" * 96)
for k in sorted(split, key=lambda k: -len(split[k])):
    pads = [r for r in pad_recs if r['net'] == k]
    P("    %-14s %d islands   pads=%s" % (k, len(split[k]),
      "; ".join("%s@(%.1f,%.1f)%s" % (r['pin'], r['x'], r['y'], r['layer']) for r in pads)[:220]))

P("\n" + "=" * 96)
P("4) NET -> PAD TABLE (key parts)")
P("=" * 96)
seen = set()
for pref in ('CN1_', 'CN2_', 'CN3_', 'CN4_', 'U6_', 'U7_', 'U5_', 'U8_', 'U9_', 'U10_', 'LCD1_', 'U1_', 'U2_', 'U3_', 'U4_', 'Q1_', 'Q2_', 'D1_', 'D2_', 'SW1_', 'H1_', 'H2_', 'H3_'):
    P("\n  --- %s" % pref)
    for r in sorted([r for r in pad_recs if r['pin'].startswith(pref)],
                    key=lambda r: (len(r['pin']), r['pin'])):
        P("     %-12s %-14s ( %8.3f , %8.3f ) %s pad=%.3fx%.3f hole=%.2f %s"
          % (r['pin'], r['net'], r['x'], r['y'], r['layer'], r['sx'], r['sy'], r['hole'], r['ptype']))

np.save('_labT.npy', labT); np.save('_labB.npy', labB)
np.save('_MT.npy', MT); np.save('_MB.npy', MB)
with open('a5_net2.txt', 'w', encoding='utf-8') as f: f.write(out.getvalue())
P("\n[saved a5_net2.txt]")
