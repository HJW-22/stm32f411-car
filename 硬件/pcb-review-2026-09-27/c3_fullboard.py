# -*- coding: utf-8 -*-
"""整板确认：顶层 x[66.5, 67.6] 那条带被挖掉后，U4_1 与 Q1_3 是否还连通？
   若整板范围内都断开 => 底层没有任何绕行通路，那道 1.78mm 的缝是唯一必经。
   分辨率 0.02mm（缝宽 1.78mm ≈ 89 px，足够）。"""
import sys, os, json
import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c3_fullboard.txt'), 'w', encoding='utf-8')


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
from gb import Gerber, Drill

G27 = os.path.join(HERE, 'g27')
RES = 0.02
X0, Y0, X1, Y1 = -7.0, 0.0, 85.0, 58.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
P("整板窗口 x[%.1f,%.1f] y[%.1f,%.1f] @ %.2f mm -> %dx%d = %.1f M px"
  % (X0, X1, Y0, Y1, RES, NX, NY, NX * NY / 1e6))

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = {p['PIN_NAME']: p for p in (dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows'])}


def pxi(x, y):
    return int(round((x - X0) / RES)), int(round((y - Y0) / RES))


def build(G, tagname):
    m = np.zeros((NY, NX), dtype=bool)
    for pi, poly in enumerate(G.regions):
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
        if pi % 300 == 0:
            P("      %s region %d/%d" % (tagname, pi, len(G.regions)))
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


P("\n读 Gerber ...")
gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))


class MD:
    def __init__(s, ps):
        s.holes = []
        for p in ps:
            d = Drill(p); s.holes += d.holes


drl = MD([os.path.join(G27, f) for f in sorted(os.listdir(G27))
          if f.lower().endswith('.drl') and 'npth' not in f.lower()])

P("栅格化顶层 ...")
MT = build(gtl, 'TOP')
P("栅格化底层 ...")
MB = build(gbl, 'BOT')
P("  顶层铜 %.1f mm2 / 底层铜 %.1f mm2" % (MT.sum() * RES * RES, MB.sum() * RES * RES))

st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)


def probe(lab, pt, rad=20):
    i, j = pxi(pt[0], pt[1])
    for r in range(0, rad + 1):
        sub = lab[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1]
        v = sub[sub > 0]
        if v.size: return int(np.bincount(v).argmax())
    return 0


class DSU:
    def __init__(s, n): s.p = list(range(n))
    def f(s, a):
        while s.p[a] != a:
            s.p[a] = s.p[s.p[a]]; a = s.p[a]
        return a
    def u(s, a, b):
        ra, rb = s.f(a), s.f(b)
        if ra != rb: s.p[rb] = ra


U41 = (pins['U4_1']['PIN_X'] * MIL, pins['U4_1']['PIN_Y'] * MIL)
Q13 = (pins['Q1_3']['PIN_X'] * MIL, pins['Q1_3']['PIN_Y'] * MIL)


def solve(MTm, tag):
    lt, nt = ndimage.label(MTm, structure=st)
    lb, nb = ndimage.label(MB, structure=st)
    P("  [%s] 顶层岛 %d / 底层岛 %d" % (tag, nt, nb))
    dsu = DSU(nt + nb + 1)
    hits = 0
    for (hx, hy, hd, ht) in drl.holes:
        rr = max(hd, 0.3) / 2 + 0.06
        i0 = max(0, int((hx - rr - X0) / RES)); i1 = min(NX - 1, int((hx + rr - X0) / RES) + 1)
        j0 = max(0, int((hy - rr - Y0) / RES)); j1 = min(NY - 1, int((hy + rr - Y0) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        a = lt[j0:j1 + 1, i0:i1 + 1]; b = lb[j0:j1 + 1, i0:i1 + 1]
        ta = sorted(set(a[a > 0].ravel().tolist())); tb = sorted(set(b[b > 0].ravel().tolist()))
        if not ta and not tb: continue
        base = ta[0] if ta else (nt + tb[0])
        for v in ta[1:]: dsu.u(base, v)
        for v in tb: dsu.u(base, nt + v)
        hits += 1
    la = probe(lt, U41); lb3 = probe(lt, Q13)
    if la == 0 or lb3 == 0:
        P("  [%s] 探测失败 %d %d" % (tag, la, lb3)); return None
    ra, rb = dsu.f(la), dsu.f(lb3)
    ok = (ra == rb)
    P("  [%s] 参与连接孔 %d；U4_1 岛#%d 根=%d ；Q1_3 岛#%d 根=%d  ->  %s"
      % (tag, hits, la, ra, lb3, rb, "连通 ✅" if ok else "断开 ❌"))
    return ok


P("\n" + "=" * 76)
P("测试 1：完整铜（整板，顶层+底层+金属化孔）")
P("=" * 76)
solve(MT, "全铜")

P("\n" + "=" * 76)
P("测试 2：挖掉顶层 x[66.5, 67.6] 整条带（全板高，模拟那道缝彻底断开）")
P("=" * 76)
MT2 = MT.copy()
i0 = max(0, int((66.5 - X0) / RES)); i1 = min(NX, int((67.6 - X0) / RES))
P("  挖掉列 %d..%d  (x %.2f ~ %.2f mm)" % (i0, i1, X0 + i0 * RES, X0 + i1 * RES))
MT2[:, i0:i1] = False
solve(MT2, "挖掉顶层窄带")

P("\n" + "=" * 76)
P("对照：分别只挖顶层/只挖底层，看谁断")
P("=" * 76)
MB0 = MB.copy(); MB[:, :] = False
solve(MT2, "顶层挖掉 + 底层也全挖（必然断）")
MB[:, :] = MB0

_LOGF.close()
