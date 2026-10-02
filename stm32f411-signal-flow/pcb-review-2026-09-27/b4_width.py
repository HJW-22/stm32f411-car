# -*- coding: utf-8 -*-
"""只测顶层、底层各自的最小铜宽，定位那条细线在哪一层。"""
import sys, os, json, io
import numpy as np
from scipy import ndimage
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b4_width.txt'), 'w', encoding='utf-8')
class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()
sys.stdout = _T()
def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n")
    sys.stdout.flush()
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
RES = 0.01
X0, Y0, X1, Y1 = 63.0, 22.5, 72.0, 31.5
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
PAD = {}
for p in pins:
    PAD.setdefault(p['PIN_NAME'], (p['PIN_X'] * MIL, p['PIN_Y'] * MIL, p['NET_NAME']))
def pxi(x, y): return int(round((x - X0) / RES)), int(round((y - Y0) / RES))

def build(G):
    m = np.zeros((NY, NX), dtype=bool)
    for poly in G.regions:
        if len(poly) < 3: continue
        v = np.asarray(poly, float); xa, ya = v[:, 0], v[:, 1]
        xb, yb = np.roll(xa, -1), np.roll(ya, -1)
        r0 = max(0, int((min(ya.min(), yb.min()) - Y0) / RES)); r1 = min(NY - 1, int((max(ya.max(), yb.max()) - Y0) / RES) + 1)
        for r in range(r0, r1 + 1):
            yy = Y0 + (r + .5) * RES
            sel = ((ya <= yy) & (yb > yy)) | ((yb <= yy) & (ya > yy))
            if not sel.any(): continue
            p1, q1, p2, q2 = xa[sel], ya[sel], xb[sel], yb[sel]
            t = (yy - q1) / (q2 - q1); xs = p1 + t * (p2 - p1)
            dd = np.where(q2 > q1, 1, -1); o = np.argsort(xs, kind='stable'); xs = xs[o]; dd = dd[o]
            w = np.cumsum(dd); ep = ((xs - X0) / RES).astype(int); s = None; pv = 0
            for i in range(len(xs)):
                if pv == 0 and w[i] != 0: s = ep[i]
                elif pv != 0 and w[i] == 0:
                    a = max(0, s); b = min(NX, ep[i])
                    if b > a: m[r, a:b] = True
                pv = w[i]
    for (a, b, c, d, w) in G.draws:
        if w <= 0: continue
        rr = w / 2 + RES
        if max(a, c) < X0 - rr or min(a, c) > X1 + rr or max(b, d) < Y0 - rr or min(b, d) > Y1 + rr: continue
        i0 = max(0, int((min(a, c) - rr - X0) / RES)); i1 = min(NX - 1, int((max(a, c) + rr - X0) / RES) + 1)
        j0 = max(0, int((min(b, d) - rr - Y0) / RES)); j1 = min(NY - 1, int((max(b, d) + rr - Y0) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        xs = X0 + (np.arange(i0, i1 + 1) + .5) * RES; ys = Y0 + (np.arange(j0, j1 + 1) + .5) * RES
        dx = xs[None, :] - a; dy = ys[:, None] - b
        L2 = (c - a) ** 2 + (d - b) ** 2
        t = np.clip((dx * (c - a) + dy * (d - b)) / L2, 0, 1) if L2 > 1e-12 else np.zeros_like(dx)
        m[j0:j1 + 1, i0:i1 + 1] |= ((xs[None, :] - (a + t * (c - a))) ** 2 + (ys[:, None] - (b + t * (d - b))) ** 2) <= (w / 2 + .5 * RES) ** 2
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if not ap: continue
        rr = max(ap.w, ap.h) / 2 + RES
        if not (X0 - rr <= fx <= X1 + rr and Y0 - rr <= fy <= Y1 + rr): continue
        i0 = max(0, int((fx - rr - X0) / RES)); i1 = min(NX - 1, int((fx + rr - X0) / RES) + 1)
        j0 = max(0, int((fy - rr - Y0) / RES)); j1 = min(NY - 1, int((fy + rr - Y0) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        xs = X0 + (np.arange(i0, i1 + 1) + .5) * RES; ys = Y0 + (np.arange(j0, j1 + 1) + .5) * RES
        m[j0:j1 + 1, i0:i1 + 1] |= (np.abs(xs[None, :] - fx) <= ap.w / 2 + .5 * RES) & (np.abs(ys[:, None] - fy) <= ap.h / 2 + .5 * RES)
    return m

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
MT = build(gtl); MB = build(gbl)
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)

# 贯通孔打通两层
MTb, MBb = MT.copy(), MB.copy()
holes = []
for (x, y, dia, t) in dpth.holes:
    i, j = pxi(x, y)
    if 0 <= i < NX and 0 <= j < NY:
        rr = max(1, int((dia / 2) / RES) + 1)
        MTb[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1] = True
        MBb[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1] = True
        holes.append((i, j))

def minwidth(mask, ia, ja, ib, jb, hi=200):
    k, best = 1, 0
    while k <= hi:
        er = ndimage.binary_erosion(mask, structure=st, iterations=k)
        if not er.any(): break
        l2, _ = ndimage.label(er, structure=st)
        w = 25
        sa = set(np.unique(l2[max(0, ja - w):ja + w + 1, max(0, ia - w):ia + w + 1])) - {0}
        sb = set(np.unique(l2[max(0, jb - w):jb + w + 1, max(0, ib - w):ib + w + 1])) - {0}
        if sa & sb: best = k; k *= 2
        else: break
    lo, hi2 = best, min(best * 2, hi)
    while lo + 1 < hi2:
        mid = (lo + hi2) // 2
        er = ndimage.binary_erosion(mask, structure=st, iterations=mid)
        if er.any():
            l2, _ = ndimage.label(er, structure=st)
            w = 25
            sa = set(np.unique(l2[max(0, ja - w):ja + w + 1, max(0, ia - w):ia + w + 1])) - {0}
            sb = set(np.unique(l2[max(0, jb - w):jb + w + 1, max(0, ib - w):ib + w + 1])) - {0}
            ok = bool(sa & sb)
        else: ok = False
        if ok: lo = mid
        else: hi2 = mid
    return lo

ia, ja = pxi(*PAD['U2_3'][:2])
P("U2.3(VIN) 位置 = (%.3f, %.3f)" % PAD['U2_3'][:2])
P()
P("%-34s %-12s %-12s %-12s" % ("目标焊盘", "仅顶层", "仅底层", "双层合并"))
P("-" * 76)
for name in ('C4_2', 'C5_2', 'R2_1', 'Q1_1', 'Q1_2', 'Q1_3'):
    x, y, net = PAD[name]
    ib, jb = pxi(x, y)
    wt = minwidth(MT, ia, ja, ib, jb)
    wb = minwidth(MB, ia, ja, ib, jb)
    wa = minwidth(MTb | MBb, ia, ja, ib, jb)
    P("%-34s %-12s %-12s %-12s" % ("%s (%s)" % (name, net),
      "%.3f mm" % (2 * wt * RES), "%.3f mm" % (2 * wb * RES), "%.3f mm" % (2 * wa * RES)))
P()
P("注：'仅顶层'/'仅底层'= 只用该层自己的铜（不含过孔贯通）；'双层合并'= 两层+过孔一起算")
_LOGF.close()
