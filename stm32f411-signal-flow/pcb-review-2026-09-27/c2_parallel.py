# -*- coding: utf-8 -*-
"""决定性测试：U4_1 到 Q1_3 之间，除了顶层那道 1.77mm 的接缝之外，
   底层（GBL）有没有并行的第二条路？

方法：顶层/底层分别栅格化 -> 各自连通域 -> 用钻孔把两层并起来（并查集）。
   1) 全铜：U4_1 与 Q1_3 是否连通
   2) 把顶层 x[66.5, 67.6] 这条带挖掉：还连通吗？
      - 还连通 => 底层有并行通路
      - 断了   => 顶层那道缝是唯一通路
"""
import sys, os, json
import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c2_parallel.txt'), 'w', encoding='utf-8')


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
RES = 0.01
X0, Y0, X1, Y1 = 44.0, 8.0, 76.0, 32.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
P("窗口 x[%.0f,%.0f] y[%.0f,%.0f]  %.0fx%.0f mm @ %.2f -> %dx%d (%d px)"
  % (X0, X1, Y0, Y1, X1 - X0, Y1 - Y0, RES, NX, NY, NX * NY))

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = {p['PIN_NAME']: p for p in (dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows'])}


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


P("\n读 Gerber ...")
gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
P("  顶层 bbox = %s" % (gtl.bbox,))
P("  底层 bbox = %s" % (gbl.bbox,))


class MultiDrill:
    def __init__(self, paths):
        self.holes = []
        for p in paths:
            d = Drill(p)
            P("    + %-32s %4d 孔  tools=%s" % (os.path.basename(p), len(d.holes),
                                                {k: v for k, v in sorted(d.tools.items())}))
            self.holes += d.holes


drl = MultiDrill([os.path.join(G27, f) for f in sorted(os.listdir(G27))
                  if f.lower().endswith('.drl') and 'npth' not in f.lower()])
P("  用于连接两层的金属化孔 = %d 个" % len(drl.holes))
if drl.holes:
    hx = [h[0] for h in drl.holes]; hy = [h[1] for h in drl.holes]
    P("  钻孔范围 x[%.2f, %.2f] y[%.2f, %.2f]" % (min(hx), max(hx), min(hy), max(hy)))

MT = build(gtl)
MB = build(gbl)
P("  顶层铜 %.2f mm2 / 底层铜 %.2f mm2 (本窗口)" % (MT.sum() * RES * RES, MB.sum() * RES * RES))

st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)


def probe_label(lab, pt, rad=12):
    i, j = pxi(pt[0], pt[1])
    for r in range(0, rad + 1):
        sub = lab[max(0, j - r):j + r + 1, max(0, i - r):i + r + 1]
        v = sub[sub > 0]
        if v.size: return int(np.bincount(v).argmax())
    return 0


U41 = (pins['U4_1']['PIN_X'] * MIL, pins['U4_1']['PIN_Y'] * MIL)
Q13 = (pins['Q1_3']['PIN_X'] * MIL, pins['Q1_3']['PIN_Y'] * MIL)
P("\n探针 A = U4_1 (%.3f, %.3f)   [缝左侧]" % U41)
P("探针 B = Q1_3 (%.3f, %.3f)   [缝右侧]" % Q13)


class DSU:
    def __init__(s, n): s.p = list(range(n))
    def f(s, a):
        while s.p[a] != a:
            s.p[a] = s.p[s.p[a]]; a = s.p[a]
        return a
    def u(s, a, b):
        ra, rb = s.f(a), s.f(b)
        if ra != rb: s.p[rb] = ra


def solve(MTm, MBm, tag):
    lt, nt = ndimage.label(MTm, structure=st)
    lb, nb = ndimage.label(MBm, structure=st)
    dsu = DSU(nt + nb + 1)
    r_drill = 0.30
    hits = 0
    for (hx, hy, hd, ht) in drl.holes:
        if not (X0 <= hx <= X1 and Y0 <= hy <= Y1): continue
        rr = max(hd, 0.3) / 2 + 0.05
        i0 = max(0, int((hx - rr - X0) / RES)); i1 = min(NX - 1, int((hx + rr - X0) / RES) + 1)
        j0 = max(0, int((hy - rr - Y0) / RES)); j1 = min(NY - 1, int((hy + rr - Y0) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        a = lt[j0:j1 + 1, i0:i1 + 1]; b = lb[j0:j1 + 1, i0:i1 + 1]
        ta = sorted(set(a[a > 0].ravel().tolist())); tb = sorted(set(b[b > 0].ravel().tolist()))
        if not ta and not tb: continue
        base = (ta[0] if ta else (nt + tb[0]))
        for v in ta[1:]: dsu.u(base, v)
        for v in tb: dsu.u(base, nt + v)
        hits += 1
    la = probe_label(lt, U41); lb_ = probe_label(lt, Q13)
    if la == 0 or lb_ == 0:
        P("  [%s] 探测失败 la=%d lb=%d" % (tag, la, lb_)); return
    same = dsu.f(la) == dsu.f(nt + 1 - 1) if False else (dsu.f(la) == dsu.f(lb_))
    P("  [%s] 参与连接的孔 %d 个；U4_1 岛#%d  根=%d ；Q1_3 岛#%d  根=%d  -> %s"
      % (tag, hits, la, dsu.f(la), lb_, dsu.f(lb_),
         "连通 ✅" if same else "断开 ❌"))
    return same


P("\n" + "=" * 78)
P("测试 1：完整铜（顶+底+孔）")
P("=" * 78)
solve(MT, MB, "全铜")

P("\n" + "=" * 78)
P("测试 2：把顶层 x[66.5, 67.6] 整条带挖掉（模拟那道缝彻底断开）")
P("=" * 78)
MT2 = MT.copy()
i0 = max(0, int((66.5 - X0) / RES)); i1 = min(NX, int((67.6 - X0) / RES))
MT2[:, i0:i1] = False
solve(MT2, MB, "挖掉顶层窄带")

P("\n" + "=" * 78)
P("x = 67.0 处的竖向切面")
P("=" * 78)
for xprobe in (66.0, 66.8, 67.0, 67.2, 68.0):
    ix = int(round((xprobe - X0) / RES))
    for nm, M in (("顶层", MT), ("底层", MB), ("合并", MT | MB)):
        col = M[:, ix]
        segs = []
        j = 0
        while j < NY:
            if col[j]:
                j0 = j
                while j < NY and col[j]: j += 1
                segs.append((Y0 + j0 * RES, Y0 + j * RES))
            else: j += 1
        P("  x=%5.2f  %s 总宽 %.3f mm   段: %s"
          % (xprobe, nm, sum(b - a for a, b in segs), " | ".join("%.2f~%.2f" % s for s in segs)))
    P("")

_LOGF.close()
