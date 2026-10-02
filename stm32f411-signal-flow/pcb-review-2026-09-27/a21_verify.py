# -*- coding: utf-8 -*-
"""Check 1: the M3 screw footprint definition (is the hole plated? is there a copper pad?)
   Check 2: is every VIN_12V node still reachable at width WITHOUT the 8-mil traces?"""
import json, io, os, re, sys, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

# ---------------------------------------------------------------- 1. footprint definition
EP = os.path.join(R, 'ep27', 'Altium_stm32f411校赛小车扩展板_2026-09-24.epru')
lines = [l.rstrip('|') for l in open(EP, encoding='utf-8', errors='replace').read().split('\n')]
docs = []; cur = None
for idx, ln in enumerate(lines):
    if '"type":"DOCHEAD"' in ln and '||' in ln:
        if cur: cur['end'] = idx; docs.append(cur)
        b = json.loads(ln.split('||', 1)[1])
        cur = dict(start=idx, end=len(lines), docType=b.get('docType'), uuid=b.get('uuid'), title='')
    elif cur is not None and '"type":"META"' in ln and '||' in ln:
        b = json.loads(ln.split('||', 1)[1])
        if not cur['title']: cur['title'] = b.get('title', '')
if cur: cur['end'] = len(lines); docs.append(cur)

P("=" * 96); P("CHECK 1 :  M3 螺丝 footprint definition"); P("=" * 96)
for d in docs:
    if d['docType'] != 'FOOTPRINT': continue
    if 'M3' not in (d['title'] or '') and '螺丝' not in (d['title'] or ''): continue
    P("\nfootprint %r  uuid=%s  lines %d-%d" % (d['title'], d['uuid'], d['start'], d['end']))
    for ln in lines[d['start']:d['end']]:
        if '||' not in ln: continue
        try:
            h = json.loads(ln.split('||', 1)[0]); b = json.loads(ln.split('||', 1)[1])
        except Exception: continue
        if h.get('type') == 'PAD':
            P("   PAD  " + json.dumps(b, ensure_ascii=False))
        elif h.get('type') in ('POLY', 'HOLE', 'FILL'):
            P("   %-5s %s" % (h.get('type'), json.dumps(b, ensure_ascii=False)[:220]))

# ---------------------------------------------------------------- 2. VIN_12V robustness
P("\n" + "=" * 96)
P("CHECK 2 :  VIN_12V reachability WITHOUT any 8-mil (0.2032) trace")
P("=" * 96)
G27 = os.path.join(R, 'g27'); RES = 0.02; MIL = 0.0254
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
padpos = {}
for p in pins: padpos.setdefault(p['PIN_NAME'], (p['PIN_X'] * MIL, p['PIN_Y'] * MIL))

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))

def rasterize_thin(G, tag, lab):
    """only the non-8-mil copper: draws with width != 0.2032, all flashes kept
       (pads/pour-hits stay), regions dropped so the pour is NOT counted."""
    m = np.zeros((NY, NX), dtype=bool)
    for (x1, y1, x2, y2, w) in G.draws:
        if abs(w - 0.2032) < 1e-6:      # <-- drop the 8-mil traces
            continue
        if w <= 0:                        # region outlines -> skip
            continue
        r = int(w / 2 / RES) + 2
        i0 = max(0, int((min(x1, x2) - XMIN) / RES) - r); i1 = min(NX - 1, int((max(x1, x2) - XMIN) / RES) + r)
        j0 = max(0, int((min(y1, y2) - YMIN) / RES) - r); j1 = min(NY - 1, int((max(y1, y2) - YMIN) / RES) + r)
        if i1 < i0 or j1 < j0: continue
        xs = XMIN + (np.arange(i0, i1 + 1) + .5) * RES; ys = YMIN + (np.arange(j0, j1 + 1) + .5) * RES
        dx = xs[None, :] - x1; dy = ys[:, None] - y1
        L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
        t = np.clip((dx * (x2 - x1) + dy * (y2 - y1)) / L2, 0, 1) if L2 > 1e-12 else np.zeros_like(dx)
        m[j0:j1 + 1, i0:i1 + 1] |= ((xs[None, :] - (x1 + t * (x2 - x1))) ** 2 +
                                    (ys[:, None] - (y1 + t * (y2 - y1))) ** 2) <= (w / 2 + .5 * RES) ** 2
    return m

# rebuild the WHOLE copper but with 8-mil draws removed, INCLUDING pours
def raster_full_no8mil(G):
    m = np.zeros((NY, NX), dtype=bool)
    for poly in G.regions:
        if len(poly) < 3: continue
        v = np.asarray(poly, float); x1, y1 = v[:, 0], v[:, 1]
        x2, y2 = np.roll(x1, -1), np.roll(y1, -1)
        r0 = max(0, int((min(y1.min(), y2.min()) - YMIN) / RES)); r1 = min(NY - 1, int((max(y1.max(), y2.max()) - YMIN) / RES) + 1)
        for r in range(r0, r1 + 1):
            yy = YMIN + (r + .5) * RES
            sel = ((y1 <= yy) & (y2 > yy)) | ((y2 <= yy) & (y1 > yy))
            if not sel.any(): continue
            xa, ya, xb, yb = x1[sel], y1[sel], x2[sel], y2[sel]
            t = (yy - ya) / (yb - ya); xs = xa + t * (xb - xa)
            dd = np.where(yb > ya, 1, -1); o = np.argsort(xs, kind='stable'); xs = xs[o]; dd = dd[o]
            w = np.cumsum(dd); ep = ((xs - XMIN) / RES).astype(int); s = None; pv = 0
            for i in range(len(xs)):
                if pv == 0 and w[i] != 0: s = ep[i]
                elif pv != 0 and w[i] == 0:
                    a = max(0, s); b = min(NX, ep[i])
                    if b > a: m[r, a:b] = True
                pv = w[i]
    for (x1, y1, x2, y2, w) in G.draws:
        if abs(w - 0.2032) < 1e-6 or w <= 0: continue
        r = int(w / 2 / RES) + 2
        i0 = max(0, int((min(x1, x2) - XMIN) / RES) - r); i1 = min(NX - 1, int((max(x1, x2) - XMIN) / RES) + r)
        j0 = max(0, int((min(y1, y2) - YMIN) / RES) - r); j1 = min(NY - 1, int((max(y1, y2) - YMIN) / RES) + r)
        if i1 < i0 or j1 < j0: continue
        xs = XMIN + (np.arange(i0, i1 + 1) + .5) * RES; ys = YMIN + (np.arange(j0, j1 + 1) + .5) * RES
        dx = xs[None, :] - x1; dy = ys[:, None] - y1
        L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
        t = np.clip((dx * (x2 - x1) + dy * (y2 - y1)) / L2, 0, 1) if L2 > 1e-12 else np.zeros_like(dx)
        m[j0:j1 + 1, i0:i1 + 1] |= ((xs[None, :] - (x1 + t * (x2 - x1))) ** 2 +
                                    (ys[:, None] - (y1 + t * (y2 - y1))) ** 2) <= (w / 2 + .5 * RES) ** 2
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if not ap: continue
        rr = max(ap.w, ap.h) / 2 + RES
        i0 = max(0, int((fx - rr - XMIN) / RES)); i1 = min(NX - 1, int((fx + rr - XMIN) / RES) + 1)
        j0 = max(0, int((fy - rr - YMIN) / RES)); j1 = min(NY - 1, int((fy + rr - YMIN) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        xs = XMIN + (np.arange(i0, i1 + 1) + .5) * RES; ys = YMIN + (np.arange(j0, j1 + 1) + .5) * RES
        m[j0:j1 + 1, i0:i1 + 1] |= (np.abs(xs[None, :] - fx) <= ap.w / 2 + .5 * RES) & (np.abs(ys[:, None] - fy) <= ap.h / 2 + .5 * RES)
    return m

P("rasterizing with 8-mil traces REMOVED ...")
T2 = raster_full_no8mil(gtl); B2 = raster_full_no8mil(gbl)
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
for (x, y, dia, t) in dpth.holes:
    q = pxi(x, y)
    if not q: continue
    i, j = q; rr = max(1, int((dia / 2) / RES) + 1)
    T2[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1] = True
    B2[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1] = True
labT2, _ = ndimage.label(T2, structure=st)
labB2, _ = ndimage.label(B2, structure=st)
par2 = {}
def f2(a):
    r = a
    while par2.get(r, r) != r: r = par2[r]
    while par2.get(a, a) != a: par2[a], a = r, par2[a]
    return r
def u2(a, b):
    ra, rb = f2(a), f2(b)
    if ra != rb: par2[rb] = ra
for i in range(1, int(labT2.max()) + 1): par2[('T', i)] = ('T', i)
for i in range(1, int(labB2.max()) + 1): par2[('B', i)] = ('B', i)
for (x, y, dia, t) in dpth.holes:
    q = pxi(x, y)
    if not q: continue
    i, j = q; a, b = int(labT2[j, i]), int(labB2[j, i])
    if a > 0 and b > 0: u2(('T', a), ('B', b))

def region(px_, py_, rad=1.1):
    i, j = pxi(px_, py_); r = int(rad / RES)
    z = np.zeros((NY, NX), dtype=bool); z[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1] = True; return z

M2 = T2 | B2
srcs = ['Q1_1', 'Q1_2', 'Q1_3']
S = np.zeros((NY, NX), dtype=bool)
for s in srcs:
    if s in padpos: S |= region(*padpos[s])
P("\n  Source = Q1 source pads (VIN_12V entry).  Now checking EVERY VIN_12V pad:")
P("  %-14s %-10s %-14s %s" % ("pad", "net", "min width", "verdict"))
q1lab = set()
for s in srcs:
    if s in padpos:
        i, j = pxi(*padpos[s])
        q1lab |= set(int(v) for v in np.unique(labT2[max(0, j - 55):j + 56, max(0, i - 55):i + 56]) if v > 0)
        q1lab |= set(int(v) for v in np.unique(labB2[max(0, j - 55):j + 56, max(0, i - 55):i + 56]) if v > 0)
q1roots = set(f2(('T', v)) for v in q1lab) | set(f2(('B', v)) for v in q1lab)

v12 = sorted(set(p['PIN_NAME'] for p in pins if p['NET_NAME'] == 'VIN_12V'))
bad = []
for name in v12:
    if name not in padpos: continue
    px_, py_ = padpos[name]
    i, j = pxi(px_, py_)
    r = int(1.1 / RES)
    wl = set(int(v) for v in np.unique(labT2[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1]) if v > 0)
    wl |= set(int(v) for v in np.unique(labB2[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1]) if v > 0)
    roots = set(f2(('T', v)) for v in wl) | set(f2(('B', v)) for v in wl)
    ok = bool(roots & q1roots)
    tag = "OK" if ok else "*** DISCONNECTED without 8-mil ***"
    if not ok: bad.append(name)
    if not ok or name in ('U6_5', 'U7_5', 'C14_1', 'C17_1', 'R7_2', 'U4_1', 'U2_3', 'D1_3', 'R2_1', 'R_JUMP1_2'):
        P("  %-14s %-10s %-14s %s" % (name, 'VIN_12V', '-', tag))
P("\n  pads otherwise fed ONLY by 8-mil traces: %s" % (bad if bad else "NONE"))

with open(os.path.join(R, 'a21_verify.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a21_verify.txt]")
