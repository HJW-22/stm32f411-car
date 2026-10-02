# -*- coding: utf-8 -*-
"""找出 VIN_12V 顶层铜的"最窄脖子"在哪、多宽 —— 用逐渐腐蚀找第一次断裂的位置。"""
import sys, os, json
import numpy as np
from scipy import ndimage
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b7_neck.txt'), 'w', encoding='utf-8')
class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()
sys.stdout = _T()
def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
RES = 0.01
X0, Y0, X1, Y1 = 66.0, 22.0, 74.0, 32.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
P("窗口 %.0f x %.0f mm @ %.2f mm/px -> %dx%d" % (X1 - X0, Y1 - Y0, RES, NX, NY))

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
def pxi(x, y): return int(round((x - X0) / RES)), int(round((y - Y0) / RES))

def build(G, drop_8mil=False):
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
        if drop_8mil and abs(w - 0.2032) < 1e-6: continue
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
MT = build(gtl)
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)

# --- 网络归属：按焊盘标签
lab, n = ndimage.label(MT, structure=st)
isl = {}
for p in pins:
    if p['LAYER'] != 'T': continue
    x, y = p['PIN_X'] * MIL, p['PIN_Y'] * MIL
    if not (X0 <= x <= X1 and Y0 <= y <= Y1): continue
    i, j = pxi(x, y)
    f = 0
    for rad in (0, 1, 2, 3, 5, 8, 13):
        sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
        if sub.any(): f = int(sub.max()); break
    if f: isl.setdefault(f, {}).setdefault(p['NET_NAME'], []).append(p['PIN_NAME'])

P()
P("顶层铜岛（本窗口）")
for k in sorted(isl):
    nets = isl[k]
    P("  岛#%-3d %7.2f mm2  %s" % (k, int((lab == k).sum()) * RES * RES,
      ", ".join("%s(%d)" % (a, len(b)) for a, b in nets.items())))

# VIN_12V 的岛
v12k = [k for k, v in isl.items() if 'VIN_12V' in v]
P()
P("VIN_12V 顶层岛: %s" % v12k)
if not v12k:
    P("没用 VIN_12V 岛，退出"); sys.exit()
k0 = v12k[0]
mask = (lab == k0)
P("面积 %.2f mm2" % (int(mask.sum()) * RES * RES))

# --- 逐渐腐蚀，找第一次"裂开"
P()
P("=" * 78)
P("逐渐腐蚀：找最窄脖子（第一次裂开的位置）")
P("=" * 78)
prev_n = 1
for k in range(1, 130):
    er = ndimage.binary_erosion(mask, structure=st, iterations=k)
    if not er.any():
        P("  k=%-3d 铜全部消失（最小宽度 <= %.3f mm）" % (k, 2 * k * RES)); break
    l2, n2 = ndimage.label(er, structure=st)
    if n2 > prev_n:
        # 找断裂点：原岛里，被腐蚀断开的两个大块之间
        sizes = ndimage.sum(np.ones_like(l2), l2, range(1, n2 + 1))
        big = sorted(range(1, n2 + 1), key=lambda i: -sizes[i - 1])[:2]
        cen = ndimage.center_of_mass(er, l2, big)
        P("  k=%-3d (宽度 %.3f mm)  铜裂成 %d 块" % (k, 2 * k * RES, n2))
        for bidx, c in zip(big, cen):
            P("        块#%d 面积%7.3f mm2  中心 (%.2f, %.2f) [y 已翻转]"
              % (bidx, sizes[bidx - 1] * RES * RES, X0 + c[1] * RES, Y1 - c[0] * RES))
        prev_n = n2
        if k > 60: break

P()
P("=" * 78)
P("电流与温升（IPC-2221, 1oz 外层）")
P("=" * 78)
def dT(w_mm, I):
    A = w_mm / 0.0254 * 1.378
    return (I / (0.048 * (A ** 0.725))) ** (1 / 0.44)
def Imax(w_mm, d):
    A = w_mm / 0.0254 * 1.378
    return 0.048 * (d ** 0.44) * (A ** 0.725)
P("  本板 12V 电流：典型 0.84 A / 单电机堵转 3.68 A / 双电机堵转 6.65 A（硬件手册 §7.3）")
P()
P("  %-10s %-12s %-12s %-12s %-12s" % ("宽度", "I@10C", "I@20C", "I@30C", "6.65A时温升"))
for w in (0.16, 0.5, 1.27, 2.286, 2.92, 3.5):
    P("  %-10s %-12s %-12s %-12s %-12s" % ("%.3f mm" % w,
      "%.2f A" % Imax(w, 10), "%.2f A" % Imax(w, 20), "%.2f A" % Imax(w, 30),
      "%.0f C" % dT(w, 6.65)))
P()
P("  同样宽度下 0.84A（正常行驶）的温升：")
for w in (0.16, 0.5, 1.27, 2.286, 2.92):
    P("     %.3f mm -> %.1f C" % (w, dT(w, 0.84)))
P()
P("  连接 TPS62933 那一段（0.32A 输入）：")
for w in (0.16, 0.5, 1.27):
    P("     %.3f mm -> %.1f C" % (w, dT(w, 0.32)))
_LOGF.close()
