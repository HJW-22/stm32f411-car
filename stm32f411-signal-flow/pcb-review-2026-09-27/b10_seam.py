# -*- coding: utf-8 -*-
"""把 POUR3/8/9/14 各自栅格化，算实际重叠面积和接缝宽度。"""
import sys, os, json
import numpy as np
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b10_seam.txt'), 'w', encoding='utf-8')
class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()
sys.stdout = _T()
def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()

EP = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\ep27\Altium_stm32f411校赛小车扩展板_2026-09-24.epru"
MIL = 0.0254
RES = 0.005
X0, Y0, X1, Y1 = 61.0, 20.0, 72.0, 31.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
P("窗口 x[%.0f,%.0f] y[%.0f,%.0f] @ %.3f mm/px -> %dx%d" % (X0, X1, Y0, Y1, RES, NX, NY))

pours = {}
for ln in open(EP, encoding='utf-8', errors='replace'):
    ln = ln.rstrip().rstrip('|')
    if '"type":"POUR"' not in ln or '||' not in ln: continue
    try: b = json.loads(ln.split('||', 1)[1])
    except Exception: continue
    nm = b.get('name')
    if nm in ('POUR3', 'POUR8', 'POUR9', 'POUR14'):
        pours[nm] = b
P("找到铺铜: %s" % sorted(pours))

def verts(path):
    flat = path
    while isinstance(flat, list) and len(flat) == 1 and isinstance(flat[0], list):
        flat = flat[0]
    pts = []
    i = 0
    while i < len(flat):
        v = flat[i]
        if isinstance(v, str):
            i += 1; continue
        if i + 1 < len(flat) and isinstance(flat[i + 1], (int, float)):
            pts.append((v * MIL, flat[i + 1] * MIL)); i += 2
        else:
            i += 1
    return pts

def raster(path):
    v = verts(path)
    m = np.zeros((NY, NX), dtype=bool)
    if len(v) < 3: return m
    a = np.asarray(v, float)
    xa, ya = a[:, 0], a[:, 1]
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

M = {k: raster(v['path']) for k, v in pours.items()}
P()
P("各自的真实面积（本窗口内）:")
for k in sorted(M):
    P("   %-7s 网络=%-9s %7.3f mm2" % (k, pours[k].get('netName'), M[k].sum() * RES * RES))

P()
P("=" * 84)
P("两两的实际几何重叠（不是外接矩形）")
P("=" * 84)
ks = sorted(M)
for i in range(len(ks)):
    for j in range(i + 1, len(ks)):
        ov = M[ks[i]] & M[ks[j]]
        a = ov.sum() * RES * RES
        if a > 1e-6:
            ys, xs = np.where(ov)
            P("   %-7s ∩ %-7s = %8.4f mm2   x[%.3f,%.3f] y[%.3f,%.3f]  尺寸 %.2f x %.2f"
              % (ks[i], ks[j], a, X0 + xs.min() * RES, X0 + xs.max() * RES,
                 Y0 + ys.min() * RES, Y0 + ys.max() * RES,
                 (xs.max() - xs.min()) * RES, (ys.max() - ys.min()) * RES))
        else:
            P("   %-7s ∩ %-7s = 0  **没有重叠**" % (ks[i], ks[j]))

P()
P("=" * 84)
P("从 POUR14（电机侧大铺铜）到 POUR8（Q1/U2 侧）的通路")
P("=" * 84)
A, B = M.get('POUR14'), M.get('POUR8')
if A is not None and B is not None:
    P("   POUR14 ∩ POUR8      = %.4f mm2  %s" % ((A & B).sum() * RES * RES,
      "有直接重叠" if (A & B).any() else "**没有任何直接重叠 —— 必须靠 POUR9 桥接**"))
    U = A | B | M.get('POUR9', np.zeros_like(A))
    direct = A | B
    P("   POUR14 ∪ POUR8 ∪ POUR9 面积 = %.3f mm2" % (U.sum() * RES * RES))

# POUR9 的截面宽度：逐 x 切
P()
P("=" * 84)
P("POUR9 的逐 x 截面（它就是把 P14 和 P8 连起来的那块）")
P("=" * 84)
p9 = M.get('POUR9')
if p9 is not None:
    ys, xs = np.where(p9)
    x_lo, x_hi = X0 + xs.min() * RES, X0 + xs.max() * RES
    P("   POUR9 实际 x 范围 [%.3f, %.3f]  y 范围 [%.3f, %.3f]"
      % (x_lo, x_hi, Y0 + ys.min() * RES, Y0 + ys.max() * RES))
    P()
    P("   %-10s %-12s %s" % ("x (mm)", "截面高(mm)", "说明"))
    for ix in range(xs.min(), xs.max() + 1, max(1, int(0.25 / RES))):
        col = p9[:, ix]
        if not col.any(): continue
        yy = np.where(col)[0]
        h = (yy.max() - yy.min() + 1) * RES
        note = ""
        xx = X0 + ix * RES
        if A is not None and A[:, ix].any(): note += "在P14上 "
        if B is not None and B[:, ix].any(): note += "在P8上"
        P("   %-10.3f %-12.3f %s" % (xx, h, note))
_LOGF.close()
