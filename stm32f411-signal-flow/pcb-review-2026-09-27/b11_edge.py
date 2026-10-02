# -*- coding: utf-8 -*-
"""关键问题：POUR14 右边缘 与 POUR8 左边缘 在 x=67.06 处到底是贴着还是有缝？
   同时用 Gerber 实际填充出来的铜做交叉验证。"""
import sys, os, json
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b11_edge.txt'), 'w', encoding='utf-8')
class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()
sys.stdout = _T()
def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
EP = os.path.join(R, 'ep27', 'Altium_stm32f411校赛小车扩展板_2026-09-24.epru')
MIL = 0.0254

def verts(path):
    flat = path
    while isinstance(flat, list) and len(flat) == 1 and isinstance(flat[0], list): flat = flat[0]
    pts = []; i = 0
    while i < len(flat):
        v = flat[i]
        if isinstance(v, str): i += 1; continue
        if i + 1 < len(flat) and isinstance(flat[i + 1], (int, float)):
            pts.append((v * MIL, flat[i + 1] * MIL)); i += 2
        else: i += 1
    return pts

pours = {}
for ln in open(EP, encoding='utf-8', errors='replace'):
    ln = ln.rstrip().rstrip('|')
    if '"type":"POUR"' not in ln or '||' not in ln: continue
    try: b = json.loads(ln.split('||', 1)[1])
    except Exception: continue
    if b.get('name') in ('POUR3', 'POUR8', 'POUR9', 'POUR14'): pours[b['name']] = b

P("=" * 88)
P("1) POUR14 的右边缘  vs  POUR8 的左边缘")
P("=" * 88)
for nm in ('POUR14', 'POUR8', 'POUR9'):
    v = verts(pours[nm]['path'])
    xs = [p[0] for p in v]; ys = [p[1] for p in v]
    P("  %-7s 顶点数=%-4d  x[%.4f, %.4f]  y[%.4f, %.4f]" % (nm, len(v), min(xs), max(xs), min(ys), max(ys)))

# POUR14 右边缘（x 最大的那些顶点）
v14 = verts(pours['POUR14']['path'])
xr = max(p[0] for p in v14)
edge14 = sorted(set(round(p[1], 4) for p in v14 if abs(p[0] - xr) < 0.001))
P()
P("  POUR14 右边缘 x=%.4f，该边上顶点的 y: %s" % (xr, edge14))

v8 = verts(pours['POUR8']['path'])
xl = min(p[0] for p in v8)
edge8 = sorted(set(round(p[1], 4) for p in v8 if abs(p[0] - xl) < 0.001))
P("  POUR8  左边缘 x=%.4f，该边上顶点的 y: %s" % (xl, edge8))

P()
if abs(xr - xl) < 1e-6:
    P("  >>> 两边在同一个 x = %.4f" % xr)
    if edge14 and edge8:
        lo = max(min(edge14), min(edge8)); hi = min(max(edge14), max(edge8))
        P("  >>> 理论公共段 y ∈ [%.3f, %.3f]  长度 %.3f mm" % (lo, hi, hi - lo))
        P("      ⚠️ 但顶点只有几个，是否真的一段直边贴在一起，要看下面 Gerber 实测")
else:
    P("  >>> 两边 x 不同：POUR14 右缘 %.4f，POUR8 左缘 %.4f，间隙 %.4f mm" % (xr, xl, xl - xr))

# ---------------------------------------------------------------- Gerber 实测
P()
P("=" * 88)
P("2) Gerber 实际填充出来的铜 —— 逐 x 切面（这是最终会做出来的东西）")
P("=" * 88)
RES = 0.005
X0, Y0, X1, Y1 = 63.0, 22.0, 71.0, 30.0
NX = int((X1 - X0) / RES) + 1; NY = int((Y1 - Y0) / RES) + 1

def build(G):
    m = np.zeros((NY, NX), dtype=bool)
    for poly in G.regions:
        if len(poly) < 3: continue
        a = np.asarray(poly, float); xa, ya = a[:, 0], a[:, 1]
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
                    u = max(0, s); b2 = min(NX, ep[i])
                    if b2 > u: m[r, u:b2] = True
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

gtl = Gerber(os.path.join(R, 'g27', 'Gerber_TopLayer.GTL'))
mtl = build(gtl)

# 用 POUR14/P8/P9 的并集反推 VIN_12V（因为这些块就是 VIN_12V）
def raster_pours(names):
    m = np.zeros((NY, NX), dtype=bool)
    for nm in names:
        v = verts(pours[nm]['path'])
        if len(v) < 3: continue
        a = np.asarray(v, float); xa, ya = a[:, 0], a[:, 1]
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
                    u = max(0, s); b2 = min(NX, ep[i])
                    if b2 > u: m[r, u:b2] = True
                pv = w[i]
    return m

PV = raster_pours(['POUR14', 'POUR8', 'POUR9'])
P()
P("  %-9s %-12s %s" % ("x (mm)", "铜截面(mm)", "条带 y 范围"))
for ix in range(int((63.0 - X0) / RES), int((70.0 - X0) / RES) + 1, int(0.2 / RES)):
    x = X0 + ix * RES
    col = PV[:, ix]
    if not col.any():
        P("  %-9.3f %-12.3f %s" % (x, 0.0, "(空)")); continue
    segs = []; j = 0
    while j < NY:
        if col[j]:
            j0 = j
            while j < NY and col[j]: j += 1
            segs.append((Y0 + j0 * RES, Y0 + j * RES, (j - j0) * RES))
        else: j += 1
    tot = sum(s[2] for s in segs)
    mark = "  <<< 接缝处" if abs(x - 67.06) < 0.11 else ""
    P("  %-9.3f %-12.3f %s%s" % (x, tot, " | ".join("%.2f~%.2f(%.2f)" % s for s in segs), mark))
_LOGF.close()
