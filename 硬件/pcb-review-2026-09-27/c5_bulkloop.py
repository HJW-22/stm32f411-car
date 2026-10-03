# -*- coding: utf-8 -*-
"""电机侧 PWM 回路实测：C14/C17(2x100uF) 到 U7/U6 的 VBB 之间，铜最窄有多宽？
   方法：顶层铜栅格化 -> 连通域 -> 二分侵蚀，量出"两个点之间最细的连续铜宽"。
"""
import sys, os, json
import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c5_bulkloop.txt'), 'w', encoding='utf-8')


class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()


sys.stdout = _T()


def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()


sys.path.insert(0, HERE)
from gb import Gerber

G27 = os.path.join(HERE, 'g27')
RES = 0.01
X0, Y0, X1, Y1 = 18.0, 6.0, 60.0, 30.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
P("窗口 x[%.0f,%.0f] y[%.0f,%.0f] @ %.2f -> %dx%d" % (X0, X1, Y0, Y1, RES, NX, NY))

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = {p['PIN_NAME']: p for p in (dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows'])}


def PXY(name):
    p = pins[name]
    return (p['PIN_X'] * MIL, p['PIN_Y'] * MIL)


def pxi(x, y):
    return int(round((x - X0) / RES)), int(round((y - Y0) / RES))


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


P("\n栅格化顶层 ...")
MT = build(Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL')))
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
P("  顶层铜 %.1f mm2" % (MT.sum() * RES * RES))


def seed(pt, rad=0.35):
    i, j = pxi(pt[0], pt[1]); r = max(1, int(rad / RES))
    z = np.zeros_like(MT)
    z[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1] = True
    return z & MT


def minwidth(A, B, hi=220):
    """二分：最大 k，使 A、B 在 mask 侵蚀 k 次后仍连通。返回 (k, 是否原本连通)"""
    lab0, _ = ndimage.label(MT, structure=st)
    la0 = np.unique(lab0[A]); lb0 = np.unique(lab0[B])
    la0 = la0[la0 > 0]; lb0 = lb0[lb0 > 0]
    if la0.size == 0 or lb0.size == 0: return None, False
    if not set(la0.tolist()) & set(lb0.tolist()): return None, False
    SA, SB = A.copy(), B.copy()
    lo, best = 0, 0
    while lo < hi:
        mid = (lo + hi + 1) // 2
        e = ndimage.binary_erosion(MT, iterations=mid, border_value=0)
        # 种子也一起侵蚀，保证落在剩余体内部
        ea = ndimage.binary_erosion(SA, iterations=mid, border_value=0)
        eb = ndimage.binary_erosion(SB, iterations=mid, border_value=0)
        ok = False
        if ea.any() and eb.any():
            l, _ = ndimage.label(e, structure=st)
            va = np.unique(l[ea]); vb = np.unique(l[eb])
            va = va[va > 0]; vb = vb[vb > 0]
            ok = bool(set(va.tolist()) & set(vb.tolist()))
        if ok: best = mid; lo = mid
        else: hi = mid - 1
    return best, True


P("\n" + "=" * 78)
P("电机侧 PWM 回路：储能电容 -> A4950 VBB 的最细连续铜宽")
P("=" * 78)
jobs = [
    ('C17_1', 'U6_5', '左电机：C17(100uF) -> U6.5(VBB)'),
    ('C14_1', 'U7_5', '右电机：C14(100uF) -> U7.5(VBB)'),
    ('C13_2', 'U6_5', '左电机：C13(0.22uF) -> U6.5(VBB)'),
    ('C16_2', 'U7_5', '右电机：C16(0.22uF) -> U7.5(VBB)'),
    ('C17_1', 'C14_1', '两个 100uF 储能之间'),
    ('C5_2', 'U2_3', 'TPS62933：C5(100nF) -> U2.3(VIN)'),
    ('C4_2', 'U2_3', 'TPS62933：C4(10uF) -> U2.3(VIN)'),
    ('C5_1', 'C4_1', 'TPS62933：两电容 GND 端之间'),
]
for (a, b, note) in jobs:
    pa, pb = PXY(a), PXY(b)
    SA, SB = seed(pa), seed(pb)
    if not SA.any() or not SB.any():
        P("  %-40s  种子落在铜外 (A=%s B=%s)" % (note, SA.any(), SB.any())); continue
    k, conn = minwidth(SA, SB)
    if not conn:
        P("  %-40s  ❌ 顶层不连通" % note); continue
    P("  %-40s  最细连续宽度 = %6.3f mm   (%s -> %s)"
      % (note, k * RES, "%.3f,%.3f" % pa, "%.3f,%.3f" % pb))

_LOGF.close()
