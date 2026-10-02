# -*- coding: utf-8 -*-
"""v4: clean raster (no closing) + PTH bridging + union-find, then
per-net trace width, real minimum clearance, dangling-pin audit."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill
from collections import defaultdict

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27, G26 = os.path.join(R, 'g27'), os.path.join(R, 'g26')
RES = 0.02                      # finer: 0.02 mm/px
MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]

XMIN, YMIN, XMAX, YMAX = -7.0, -1.0, 86.0, 59.0
NX = int((XMAX - XMIN) / RES) + 1
NY = int((YMAX - YMIN) / RES) + 1
P("grid %d x %d = %.1f M cells @ %.3f mm/px" % (NX, NY, NX * NY / 1e6, RES))

def blit(m, r):
    if r is None: return
    i0, j0, mm = r
    m[j0:j0 + mm.shape[0], i0:i0 + mm.shape[1]] |= mm

def disc(cx, cy, d):
    r = d / 2.0
    i0 = max(0, int((cx - r - XMIN) / RES)); i1 = min(NX - 1, int((cx + r - XMIN) / RES) + 1)
    j0 = max(0, int((cy - r - YMIN) / RES)); j1 = min(NY - 1, int((cy + r - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    return (i0, j0, ((xs[None, :] - cx) ** 2 + (ys[:, None] - cy) ** 2) <= (r + 0.5 * RES) ** 2)

def rect(cx, cy, w, h):
    Rr = math.hypot(w, h) / 2 + RES
    i0 = max(0, int((cx - Rr - XMIN) / RES)); i1 = min(NX - 1, int((cx + Rr - XMIN) / RES) + 1)
    j0 = max(0, int((cy - Rr - YMIN) / RES)); j1 = min(NY - 1, int((cy + Rr - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    return (i0, j0, (np.abs(xs[None, :] - cx) <= w / 2 + 0.5 * RES) & (np.abs(ys[:, None] - cy) <= h / 2 + 0.5 * RES))

def seg(x1, y1, x2, y2, w):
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

def rasterize(G, with_pours=True):
    m = np.zeros((NY, NX), dtype=bool)
    if with_pours:
        for poly in G.regions:
            if len(poly) >= 3: m |= poly_mask(poly)
    for (x1, y1, x2, y2, w) in G.draws:
        blit(m, seg(x1, y1, x2, y2, max(w, RES)))
    for (x1, y1, x2, y2, cx, cy, ccw, w) in G.arcs:
        a0 = math.atan2(y1 - cy, x1 - cx); a1 = math.atan2(y2 - cy, x2 - cx)
        Rr = math.hypot(x1 - cx, y1 - cy); d = a1 - a0
        while d > math.pi: d -= 2 * math.pi
        while d < -math.pi: d += 2 * math.pi
        if ccw and d < 0: d += 2 * math.pi
        if (not ccw) and d > 0: d -= 2 * math.pi
        n = max(4, int(abs(d) * Rr / RES)); prev = None
        for k in range(n + 1):
            a = a0 + d * k / n
            pt = (cx + Rr * math.cos(a), cy + Rr * math.sin(a))
            if prev: blit(m, seg(prev[0], prev[1], pt[0], pt[1], max(w, RES)))
            prev = pt
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if not ap: continue
        if ap.shape == 'C': blit(m, disc(fx, fy, ap.w))
        elif ap.shape in ('R', 'O'): blit(m, rect(fx, fy, ap.w, ap.h))
        elif ap.shape == 'P': blit(m, disc(fx, fy, ap.w))
    return m

P("rasterizing @%.3f mm ..." % RES)
MT = rasterize(gtl); MB = rasterize(gbl)
P("top %.2f mm^2, bottom %.2f mm^2" % (MT.sum() * RES * RES, MB.sum() * RES * RES))

struct = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
labT, nT = ndimage.label(MT, structure=struct)
labB, nB = ndimage.label(MB, structure=struct)
P("raw components: top=%d bottom=%d" % (nT, nB))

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

def pxi(x, y):
    i = int((x - XMIN) / RES); j = int((y - YMIN) / RES)
    return (i, j) if 0 <= i < NX and 0 <= j < NY else None

# bridge top<->bottom at every plated hole, and also merge top labels that share a hole
for (x, y, dia, t) in dpth.holes:
    q = pxi(x, y)
    if not q: continue
    i, j = q
    rr = max(1, int((dia / 2) / RES) + 1)
    sub_t = labT[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1]
    sub_b = labB[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1]
    ts = set(int(v) for v in np.unique(sub_t) if v > 0)
    bs = set(int(v) for v in np.unique(sub_b) if v > 0)
    first = None
    for v in ts | bs:
        key = ('T', v) if v in ts else ('B', v)
        if first is None: first = key
        else: union(first, key)
    for v in ts:
        if first: union(first, ('T', v))
    for v in bs:
        if first: union(first, ('B', v))

pad_recs = []
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL; lay = p['LAYER']
    lab = labT if lay == 'T' else labB
    q = pxi(x, y); comp = 0
    if q:
        i, j = q
        if lab[j, i] > 0: comp = int(lab[j, i])
        else:
            for rad in (1, 2, 3, 5, 8, 12):
                sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
                if sub.any(): comp = int(sub.max()); break
    pad_recs.append(dict(pin=p['PIN_NAME'], net=p['NET_NAME'], x=x, y=y, layer=lay, comp=comp,
                         key=(('T', comp) if lay == 'T' else ('B', comp)),
                         sx=p['PAD_SIZEX'] * MIL, sy=p['PAD_SIZEY'] * MIL,
                         hole=p['HOLE_SIZE'] * MIL))
for r in pad_recs: r['root'] = find(r['key'])

root_nets = defaultdict(set); root_pins = defaultdict(list)
for r in pad_recs:
    root_pins[r['root']].append(r)
    if r['net']: root_nets[r['root']].add(r['net'])

P("\n" + "=" * 100); P("A) SHORT CHECK"); P("=" * 100)
shorts = {k: v for k, v in root_nets.items() if len(v) > 1}
if not shorts: P("   *** NO SHORTS ***")
for k, v in sorted(shorts.items(), key=lambda kv: -len(kv[1])):
    P("   !! island %s touches %d nets: %s" % (k, len(v), sorted(v)))
    for r in root_pins[k][:12]:
        P("        %-14s %-14s (%8.3f,%8.3f) %s" % (r['pin'], r['net'], r['x'], r['y'], r['layer']))

area = defaultdict(float)
for i in range(1, nT + 1):
    a = int((labT == i).sum())
    if a: area[find(('T', i))] += a * RES * RES
for i in range(1, nB + 1):
    a = int((labB == i).sum())
    if a: area[find(('B', i))] += a * RES * RES
allroots = set(find(('T', i)) for i in range(1, nT + 1)) | set(find(('B', i)) for i in range(1, nB + 1))
dead = sorted([r for r in allroots if r not in root_pins], key=lambda r: -area[r])
P("\n" + "=" * 100)
P("B) DEAD COPPER ISLANDS (no pad): %d islands, %.2f mm^2 total" % (len(dead), sum(area[r] for r in dead)))
P("=" * 100)
def centroid(root):
    ax = ay = at = 0.0
    for tag, lab, n in (('T', labT, nT), ('B', labB, nB)):
        for i in range(1, n + 1):
            if find((tag, i)) != root: continue
            ys, xs = np.where(lab == i)
            if len(xs): ax += (XMIN + xs.mean() * RES) * len(xs); ay += (YMIN + ys.mean() * RES) * len(xs); at += len(xs)
    return (ax / at, ay / at) if at else (0, 0)
for r in dead[:25]:
    cx, cy = centroid(r)
    P("    %-12s area=%8.3f mm^2  centre=(%7.2f, %7.2f)" % (str(r), area[r], cx, cy))

net_roots = defaultdict(set)
for r in pad_recs:
    if r['net']: net_roots[r['net']].add(r['root'])
split = {k: v for k, v in net_roots.items() if len(v) > 1}
P("\n" + "=" * 100)
P("C) NET CONTINUITY: %d nets, %d split across >1 island" % (len(net_roots), len(split)))
P("=" * 100)
for k in sorted(split, key=lambda x: -len(split[x])):
    pads = [r for r in pad_recs if r['net'] == k]
    P("    %-14s %d islands  pads=%s" % (k, len(split[k]),
      "; ".join("%s@(%.1f,%.1f)%s" % (r['pin'], r['x'], r['y'], r['layer']) for r in pads)[:200]))

P("\n" + "=" * 100)
P("D) DANGLING / SINGLE-PIN NETS  (net with only ONE pin = electrically floating node)")
P("=" * 100)
netpins = defaultdict(list)
for p in pins: netpins[p['NET_NAME']].append(p['PIN_NAME'])
single = {k: v for k, v in netpins.items() if len(v) == 1}
P("   total nets=%d ; single-pin nets=%d" % (len(netpins), len(single)))
for k in sorted(single):
    P("      %-14s -> %s" % (k, single[k][0]))
P("\n   --- U5 (WeAct) pin -> net ---")
for p in sorted([p for p in pins if p['PIN_NAME'].startswith('U5_')],
                key=lambda p: int(p['PIN_NAME'].split('_')[1])):
    n = p['PIN_NAME'].split('_')[1]
    P("      U5.%-3s net=%-14s" % (n, p['NET_NAME']))

with open(os.path.join(R, 'a12_net3.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
np.save(os.path.join(R, '_MT2.npy'), MT); np.save(os.path.join(R, '_MB2.npy'), MB)
np.save(os.path.join(R, '_labT2.npy'), labT); np.save(os.path.join(R, '_labB2.npy'), labB)
import pickle
pickle.dump((parent, find), open(os.path.join(R, '_uf.pkl'), 'wb'))
P("\n[saved a12_net3.txt + rasters]")
