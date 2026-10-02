# -*- coding: utf-8 -*-
"""Net-aware copper connectivity / short / island / clearance solver."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

G27 = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\g27"
RES = 0.04          # mm per pixel
MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

# ---------------------------------------------------------------- data
fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
PF = fp['pins']['fields']
pins = [dict(zip(PF, r)) for r in fp['pins']['rows']]
CF = fp['components']['fields']
comps = [dict(zip(CF, r)) for r in fp['components']['rows']]
P("pins=%d comps=%d" % (len(pins), len(comps)))
nets = {}
for p in pins:
    nets.setdefault(p['NET_NAME'], []).append(p)
P("distinct nets = %d" % len(nets))

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
dvia = Drill(os.path.join(G27, 'Drill_PTH_Through_Via.DRL'))
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
dnp = Drill(os.path.join(G27, 'Drill_NPTH_Through.DRL'))

# ---------------------------------------------------------------- grid
XMIN, YMIN = -7.0, -1.0
XMAX, YMAX = 86.0, 59.0
NX = int((XMAX - XMIN) / RES) + 1
NY = int((YMAX - YMIN) / RES) + 1
P("grid %d x %d = %.2f M cells @ %.3f mm/px" % (NX, NY, NX * NY / 1e6, RES))

def to_px(x, y):
    return (x - XMIN) / RES, (y - YMIN) / RES

def poly_mask(verts):
    """nonzero winding fill of a polygon (keyhole contours supported)."""
    m = np.zeros((NY, NX), dtype=bool)
    v = np.asarray(verts, dtype=float)
    x1, y1 = v[:, 0], v[:, 1]
    x2, y2 = np.roll(x1, -1), np.roll(y1, -1)
    ymin = min(y1.min(), y2.min()); ymax = max(y1.max(), y2.max())
    r0 = max(0, int((ymin - YMIN) / RES)); r1 = min(NY - 1, int((ymax - YMIN) / RES) + 1)
    for r in range(r0, r1 + 1):
        yy = YMIN + (r + 0.5) * RES
        sel = ((y1 <= yy) & (y2 > yy)) | ((y2 <= yy) & (y1 > yy))
        if not sel.any():
            continue
        xa, ya, xb, yb = x1[sel], y1[sel], x2[sel], y2[sel]
        t = (yy - ya) / (yb - ya)
        xs = xa + t * (xb - xa)
        dirs = np.where(yb > ya, 1, -1)
        order = np.argsort(xs, kind='stable')
        xs = xs[order]; dirs = dirs[order]
        w = np.cumsum(dirs)
        # spans where winding != 0
        edges_px = ((xs - XMIN) / RES).astype(int)
        start = None
        prev_w = 0
        for i in range(len(xs)):
            if prev_w == 0 and w[i] != 0:
                start = edges_px[i]
            elif prev_w != 0 and w[i] == 0:
                a = max(0, start); b = min(NX, edges_px[i])
                if b > a:
                    m[r, a:b] = True
            prev_w = w[i]
    return m

def disc_mask(cx, cy, d):
    r = d / 2.0
    i0 = max(0, int((cx - r - XMIN) / RES)); i1 = min(NX - 1, int((cx + r - XMIN) / RES) + 1)
    j0 = max(0, int((cy - r - YMIN) / RES)); j1 = min(NY - 1, int((cy + r - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    dx = xs[None, :] - cx; dy = ys[:, None] - cy
    return (i0, j0, (dx * dx + dy * dy) <= (r + 0.5 * RES) ** 2)

def rect_mask(cx, cy, w, h, ang=0.0):
    a = math.radians(ang)
    ca, sa = math.cos(a), math.sin(a)
    R = math.hypot(w, h) / 2 + RES
    i0 = max(0, int((cx - R - XMIN) / RES)); i1 = min(NX - 1, int((cx + R - XMIN) / RES) + 1)
    j0 = max(0, int((cy - R - YMIN) / RES)); j1 = min(NY - 1, int((cy + R - YMIN) / RES) + 1)
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    dx = xs[None, :] - cx; dy = ys[:, None] - cy
    u = dx * ca + dy * sa; v = -dx * sa + dy * ca
    return (i0, j0, (np.abs(u) <= w / 2 + 0.5 * RES) & (np.abs(v) <= h / 2 + 0.5 * RES))

def seg_mask(x1, y1, x2, y2, w):
    r = w / 2.0
    i0 = max(0, int((min(x1, x2) - r - XMIN) / RES)); i1 = min(NX - 1, int((max(x1, x2) + r - XMIN) / RES) + 1)
    j0 = max(0, int((min(y1, y2) - r - YMIN) / RES)); j1 = min(NY - 1, int((max(y1, y2) + r - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return None
    xs = XMIN + (np.arange(i0, i1 + 1) + 0.5) * RES
    ys = YMIN + (np.arange(j0, j1 + 1) + 0.5) * RES
    dx = xs[None, :] - x1; dy = ys[:, None] - y1
    L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
    if L2 < 1e-12:
        t = np.zeros_like(dx)
    else:
        t = np.clip((dx * (x2 - x1) + dy * (y2 - y1)) / L2, 0, 1)
    px = x1 + t * (x2 - x1); py = y1 + t * (y2 - y1)
    dd = (xs[None, :] - px) ** 2 + (ys[:, None] - py) ** 2
    return (i0, j0, dd <= (r + 0.5 * RES) ** 2)

def rasterize(G):
    m = np.zeros((NY, NX), dtype=bool)
    for poly in G.regions:
        if len(poly) >= 3:
            m |= poly_mask(poly)
    for (x1, y1, x2, y2, w) in G.draws:
        r = seg_mask(x1, y1, x2, y2, max(w, RES))
        if r: m[r[1]:r[1] + r[2].shape[0], r[0]:r[0] + r[2].shape[1]] |= r[2]
    for (x1, y1, x2, y2, cx, cy, ccw, w) in G.arcs:
        n = max(4, int(abs(math.atan2(y1 - cy, x1 - cx) - math.atan2(y2 - cy, x2 - cx)) * 20))
        pts = []
        a0 = math.atan2(y1 - cy, x1 - cx); a1 = math.atan2(y2 - cy, x2 - cx)
        R = math.hypot(x1 - cx, y1 - cy)
        d = a1 - a0
        while d > math.pi: d -= 2 * math.pi
        while d < -math.pi: d += 2 * math.pi
        if ccw and d < 0: d += 2 * math.pi
        if (not ccw) and d > 0: d -= 2 * math.pi
        for k in range(n + 1):
            a = a0 + d * k / n
            pts.append((cx + R * math.cos(a), cy + R * math.sin(a)))
        for k in range(len(pts) - 1):
            r = seg_mask(pts[k][0], pts[k][1], pts[k + 1][0], pts[k + 1][1], max(w, RES))
            if r: m[r[1]:r[1] + r[2].shape[0], r[0]:r[0] + r[2].shape[1]] |= r[2]
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if not ap: continue
        r = None
        if ap.shape == 'C':
            r = disc_mask(fx, fy, ap.w)
        elif ap.shape in ('R', 'O'):
            r = rect_mask(fx, fy, ap.w, ap.h, 0)
        elif ap.shape == 'P':
            r = disc_mask(fx, fy, ap.w)
        if r:
            mm = r[2]
            m[r[1]:r[1] + mm.shape[0], r[0]:r[0] + mm.shape[1]] |= mm
    return m

P("\nrasterizing copper ...")
MT = rasterize(gtl)
MB = rasterize(gbl)
P("top copper px=%d (%.1f mm^2)   bottom px=%d (%.1f mm^2)"
  % (MT.sum(), MT.sum() * RES * RES, MB.sum(), MB.sum() * RES * RES))

# ---------------------------------------------------------------- holes connect layers
P("\nadding through-hole vias / PTH pads as vertical connections ...")
VT = MT.copy()
VB = MB.copy()
for (x, y, dia, t) in dvia.holes:
    for (M,) in ((VT,), (VB,)):
        r = disc_mask(x, y, max(dia, 0.30))
        if r: M[r[1]:r[1] + r[2].shape[0], r[0]:r[0] + r[2].shape[1]] |= r[2]

# ---------------------------------------------------------------- connectivity
P("labelling ...")
struct = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
labT, nT = ndimage.label(VT, structure=struct)
labB, nB = ndimage.label(VB, structure=struct)
P("top copper components = %d   bottom = %d" % (nT, nB))

# map each via to (compTop, compBott) -> merge
parent = {}
def find(a):
    while parent.get(a, a) != a:
        parent[a] = parent.get(parent[a], parent[a]); a = parent[a]
    return a
def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb: parent[rb] = ra

for i in range(1, nT + 1): parent[('T', i)] = ('T', i)
for i in range(1, nB + 1): parent[('B', i)] = ('B', i)

def px_of(x, y):
    i = int((x - XMIN) / RES); j = int((y - YMIN) / RES)
    if 0 <= i < NX and 0 <= j < NY: return i, j
    return None

for (x, y, dia, t) in dvia.holes:
    q = px_of(x, y)
    if not q: continue
    i, j = q
    a = labT[j, i]; b = labB[j, i]
    if a > 0 and b > 0: union(('T', a), ('B', b))

# pads -> nets
net_of_pin = {}
pad_recs = []
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL
    lay = p['LAYER']
    lab = labT if lay == 'T' else labB
    q = px_of(x, y)
    comp = 0
    if q:
        i, j = q
        comp = lab[j, i]
        if comp == 0:
            # pad centre may be a drill hole; search a small ring
            for rad in (1, 2, 3, 4):
                found = 0
                for dj in range(-rad, rad + 1):
                    for di in range(-rad, rad + 1):
                        jj, ii = j + dj, i + di
                        if 0 <= ii < NX and 0 <= jj < NY and lab[jj, ii] > 0:
                            found = lab[jj, ii]; break
                    if found: break
                if found:
                    comp = found; break
    key = ('T', comp) if lay == 'T' else ('B', comp)
    pad_recs.append(dict(pin=p['PIN_NAME'], net=p['NET_NAME'], x=x, y=y, layer=lay,
                         comp=comp, key=key, shape=p['PAD_SHAPE'],
                         sx=p['PAD_SIZEX'] * MIL, sy=p['PAD_SIZEY'] * MIL,
                         hole=p['HOLE_SIZE'] * MIL, ptype=p['PIN_TYPE']))

# component root -> set of nets
from collections import defaultdict
root_nets = defaultdict(set)
root_pins = defaultdict(list)
for r in pad_recs:
    rt = find(r['key'])
    r['root'] = rt
    if r['net'] and r['net'] != 'GND_NET_UNUSED':
        root_nets[rt].add(r['net'])
    root_pins[rt].append(r)

P("\n" + "=" * 96)
P("1)  SHORT CHECK  -- one copper island touching >=2 different nets")
P("=" * 96)
shorts = {k: v for k, v in root_nets.items() if len(v) > 1}
if not shorts:
    P("   *** NO SHORTS FOUND ***")
for k, v in sorted(shorts.items(), key=lambda kv: -len(kv[1])):
    P("   !! island %s carries %d nets: %s" % (k, len(v), sorted(v)))
    for r in root_pins[k][:14]:
        P("        %-16s net=%-14s (%.3f, %.3f) %s" % (r['pin'], r['net'], r['x'], r['y'], r['layer']))

P("\n" + "=" * 96)
P("2)  DEAD COPPER / ISLANDS  -- copper islands with NO pad at all")
P("=" * 96)
allroots = set()
for i in range(1, nT + 1): allroots.add(find(('T', i)))
for i in range(1, nB + 1): allroots.add(find(('B', i)))
dead = [r for r in allroots if r not in root_nets and r not in root_pins]
def comp_area(root):
    tot = 0
    for tag, lab, n in (('T', labT, nT), ('B', labB, nB)):
        pass
    return tot
# area per root
area = defaultdict(float)
for i in range(1, nT + 1):
    a = int((labT == i).sum())
    if a: area[find(('T', i))] += a * RES * RES
for i in range(1, nB + 1):
    a = int((labB == i).sum())
    if a: area[find(('B', i))] += a * RES * RES
P("   total copper islands = %d ; islands with a pad = %d ; islands with NO pad = %d"
  % (len(allroots), len(root_pins), len(dead)))
tot_dead = 0.0
for r in sorted(dead, key=lambda r: -area[r])[:40]:
    tot_dead += area[r]
    # centroid
    for tag, lab in (('T', labT), ('B', labB)):
        pass
    P("      island %-12s area=%9.3f mm^2" % (str(r), area[r]))
P("   total dead-copper area (all such islands) = %.3f mm^2" % sum(area[r] for r in dead))

P("\n" + "=" * 96)
P("3)  NET CONTINUITY  -- every net should be ONE island")
P("=" * 96)
net_roots = defaultdict(set)
for r in pad_recs:
    if r['net']:
        net_roots[r['net']].add(find(r['key']))
split = {k: v for k, v in net_roots.items() if len(v) > 1}
P("   nets with pads = %d ; nets split across >1 island = %d" % (len(net_roots), len(split)))
for k in sorted(split, key=lambda k: -len(split[k])):
    P("      %-16s %d islands  (pads: %s)" % (k, len(split[k]),
      ", ".join("%s@(%.1f,%.1f)%s" % (r['pin'], r['x'], r['y'], r['layer']) for r in pad_recs if r['net'] == k)[:200]))

P("\n" + "=" * 96)
P("4)  PAD -> NET MAP for the checked connectors")
P("=" * 96)
for pref in ('CN1_', 'CN2_', 'CN3_', 'CN4_', 'U6_', 'U7_', 'U5_'):
    P("\n   --- %s" % pref)
    for r in sorted([r for r in pad_recs if r['pin'].startswith(pref)],
                    key=lambda r: int(r['pin'].split('_')[1]) if r['pin'].split('_')[1].isdigit() else 0):
        P("      %-10s net=%-16s ( %7.3f , %7.3f ) %s  pad=%.3fx%.3f hole=%.2f %s"
          % (r['pin'], r['net'], r['x'], r['y'], r['layer'], r['sx'], r['sy'], r['hole'], r['ptype']))

np.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), '_labT.npy'), labT)
np.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), '_labB.npy'), labB)
np.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), '_MT.npy'), MT)
np.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), '_MB.npy'), MB)
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'a4_net.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a4_net.txt + npy caches]")
