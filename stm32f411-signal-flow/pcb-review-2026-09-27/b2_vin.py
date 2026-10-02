# -*- coding: utf-8 -*-
"""轻量：只测 TPS62933(U2) VIN 这一小片的铜宽。窗口 9x9mm，二分法，几秒钟。"""
import sys, os, json, io
import numpy as np
from scipy import ndimage
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b2_vin.txt'), 'w', encoding='utf-8')
class _Tee:
    def __init__(self, *s): self.s = s
    def write(self, t):
        for x in self.s:
            try: x.write(t)
            except Exception: pass
    def flush(self):
        for x in self.s:
            try: x.flush()
            except Exception: pass
sys.stdout = _Tee(io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace'), _LOGF)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
RES = 0.01
X0, Y0, X1, Y1 = 63.0, 23.0, 72.0, 32.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
print("窗口 %.0fx%.0f mm @ %.2f mm/px -> %dx%d" % (X1 - X0, Y1 - Y0, RES, NX, NY))

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
PAD = {}
for p in pins:
    PAD.setdefault(p['PIN_NAME'], (p['PIN_X'] * MIL, p['PIN_Y'] * MIL, p['NET_NAME']))

def pxi(x, y):
    return int(round((x - X0) / RES)), int(round((y - Y0) / RES))

def build(G):
    m = np.zeros((NY, NX), dtype=bool)
    # 铺铜多边形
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
    # 走线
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
    # 焊盘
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
print("顶层铜 %.2f mm2   底层铜 %.2f mm2" % (MT.sum() * RES * RES, MB.sum() * RES * RES))

dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
for (x, y, dia, t) in dpth.holes:
    i, j = pxi(x, y)
    if 0 <= i < NX and 0 <= j < NY:
        rr = max(1, int((dia / 2) / RES) + 1)
        MT[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1] = True
        MB[max(0, j - rr):j + rr + 1, max(0, i - rr):i + rr + 1] = True
M = MT | MB

print()
print("=" * 78)
print("本片 VIN_12V 焊盘")
print("=" * 78)
v12 = {}
for name, (x, y, net) in sorted(PAD.items()):
    if net != 'VIN_12V': continue
    if not (X0 <= x <= X1 and Y0 <= y <= Y1): continue
    v12[name] = (x, y)
    i, j = pxi(x, y)
    flag = "有铜" if M[j, i] else "**没铜**"
    print("   %-8s (%.3f, %.3f)  %s" % (name, x, y, flag))

lab, n = ndimage.label(M, structure=st)
print()
print("连通块数（本窗口内）= %d" % n)
for name, (x, y) in sorted(v12.items()):
    i, j = pxi(x, y)
    print("   %-8s -> 铜岛 #%d" % (name, lab[j, i]))

# ---------------------------------------------------------------- 二分法测最窄
def minalign(ia, ja, ib, jb, hi=200):
    """U2.3 与 目标焊盘 之间，能同时连上的最大腐蚀半径 -> 宽度 = 2k*RES"""
    lo, best = 0, 0
    k = 1
    while k <= hi:
        er = ndimage.binary_erosion(M, structure=st, iterations=k)
        if not er.any(): break
        l2, _ = ndimage.label(er, structure=st)
        win = 25
        sa = set(np.unique(l2[max(0, ja - win):ja + win + 1, max(0, ia - win):ia + win + 1])) - {0}
        sb = set(np.unique(l2[max(0, jb - win):jb + win + 1, max(0, ib - win):ib + win + 1])) - {0}
        if sa & sb: best = k; k *= 2
        else: break
    # 细化
    lo = best; hi2 = min(best * 2, hi)
    while lo + 1 < hi2:
        mid = (lo + hi2) // 2
        er = ndimage.binary_erosion(M, structure=st, iterations=mid)
        l2, _ = ndimage.label(er, structure=st) if er.any() else (np.zeros_like(M), 0)
        win = 25
        sa = set(np.unique(l2[max(0, ja - win):ja + win + 1, max(0, ia - win):ia + win + 1])) - {0}
        sb = set(np.unique(l2[max(0, jb - win):jb + win + 1, max(0, ib - win):ib + win + 1])) - {0}
        if sa & sb: lo = mid
        else: hi2 = mid
    return lo

print()
print("=" * 78)
print("U2.3(VIN) 到各 VIN_12V 焊盘的最小连续铜宽")
print("=" * 78)
if 'U2_3' in v12:
    ia, ja = pxi(*v12['U2_3'])
    for name, (x, y) in sorted(v12.items()):
        if name == 'U2_3': continue
        ib, jb = pxi(x, y)
        k = minalign(ia, ja, ib, jb)
        w = 2 * k * RES
        print("   U2.3 -> %-8s   %6.3f mm  (%5.1f mil)" % (name, w, w / MIL))

print()
print("=" * 78)
print("IPC-2221 载流（1oz 外层）+ 本板实际电流")
print("=" * 78)
def ipc(w, dT, oz=1.0):
    A = w / 0.0254 * (1.378 * oz)
    return 0.048 * (dT ** 0.44) * (A ** 0.725)
for w in (0.5, 0.8, 1.0, 1.27, 1.5, 2.0):
    print("   %5.2f mm (%5.1f mil):  I@10C=%5.2f A  I@20C=%5.2f A  I@30C=%5.2f A"
          % (w, w / MIL, ipc(w, 10), ipc(w, 20), ipc(w, 30)))
print()
print("   本板 TPS62933 输入电流：典型 0.12 A / 峰值 0.25 A（硬件手册 §7.3）")
