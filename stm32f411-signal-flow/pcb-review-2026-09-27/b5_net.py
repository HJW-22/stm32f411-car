# -*- coding: utf-8 -*-
"""按网络选铜岛，再量宽度。核心：先给每个铜岛标上它承载的网络。"""
import sys, os, json
import numpy as np
from scipy import ndimage
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b5_net.txt'), 'w', encoding='utf-8')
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
X0, Y0, X1, Y1 = 63.0, 22.0, 73.0, 32.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
P("窗口 %.1f x %.1f mm @ %.2f mm/px -> %d x %d" % (X1 - X0, Y1 - Y0, RES, NX, NY))

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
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
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)

def netislands(M, layer):
    lab, n = ndimage.label(M, structure=st)
    isl = {}
    for p in pins:
        if p['LAYER'] != layer: continue
        x, y = p['PIN_X'] * MIL, p['PIN_Y'] * MIL
        if not (X0 <= x <= X1 and Y0 <= y <= Y1): continue
        i, j = pxi(x, y)
        # 找最近的有铜像素
        found = 0
        for rad in (0, 1, 2, 3, 5, 8, 13):
            sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
            if sub.any(): found = int(sub.max()); break
        if found:
            isl.setdefault(found, {}).setdefault(p['NET_NAME'], []).append(p['PIN_NAME'])
    return lab, isl

P()
P("=" * 84)
P("顶层：每个铜岛承载的网络")
P("=" * 84)
labT, islT = netislands(MT, 'T')
for k in sorted(islT):
    nets = islT[k]
    area = int((labT == k).sum()) * RES * RES
    tag = "  <== 混网（短路？）" if len(nets) > 1 else ""
    P("  岛#%-3d 面积%7.2f mm2  网络: %s%s" % (k, area, ", ".join("%s(%d)" % (n, len(v)) for n, v in nets.items()), tag))
    for n, names in nets.items():
        P("        %-12s %s" % (n, ", ".join(sorted(set(names)))))

P()
P("=" * 84)
P("底层：每个铜岛承载的网络")
P("=" * 84)
labB, islB = netislands(MB, 'B')
for k in sorted(islB):
    nets = islB[k]
    area = int((labB == k).sum()) * RES * RES
    tag = "  <== 混网（短路？）" if len(nets) > 1 else ""
    P("  岛#%-3d 面积%7.2f mm2  网络: %s%s" % (k, area, ", ".join("%s(%d)" % (n, len(v)) for n, v in nets.items()), tag))

# ---------------------------------------------------------------- 在 VIN_12V 那一片里量
def width_within(mask, ia, ja, ib, jb, hi=300):
    k, best = 1, 0
    while k <= hi:
        er = ndimage.binary_erosion(mask, structure=st, iterations=k)
        if not er.any(): break
        l2, _ = ndimage.label(er, structure=st)
        w = 20
        sa = set(np.unique(l2[max(0, ja - w):ja + w + 1, max(0, ia - w):ia + w + 1])) - {0}
        sb = set(np.unique(l2[max(0, jb - w):jb + w + 1, max(0, ib - w):ib + w + 1])) - {0}
        if sa & sb: best = k; k *= 2
        else: break
    lo, hi2 = best, min(best * 2, hi)
    while lo + 1 < hi2:
        mid = (lo + hi2) // 2
        er = ndimage.binary_erosion(mask, structure=st, iterations=mid)
        ok = False
        if er.any():
            l2, _ = ndimage.label(er, structure=st)
            w = 20
            sa = set(np.unique(l2[max(0, ja - w):ja + w + 1, max(0, ia - w):ia + w + 1])) - {0}
            sb = set(np.unique(l2[max(0, jb - w):jb + w + 1, max(0, ib - w):ib + w + 1])) - {0}
            ok = bool(sa & sb)
        if ok: lo = mid
        else: hi2 = mid
    return 2 * lo * RES

P()
P("=" * 84)
P("在 VIN_12V 各自那一片铜里，U2.3 到其它 VIN_12V 焊盘的最小宽度")
P("=" * 84)
targets = ['U2_3', 'C4_2', 'C5_2', 'R2_1', 'Q1_1', 'Q1_2', 'Q1_3']
pos = {}
for p in pins:
    if p['PIN_NAME'] in targets and p['LAYER'] == 'T':
        pos[p['PIN_NAME']] = (p['PIN_X'] * MIL, p['PIN_Y'] * MIL, p['NET_NAME'])
if 'U2_3' in pos:
    xa, ya, _ = pos['U2_3']
    ia, ja = pxi(xa, ya)
    isl = int(labT[ja, ia]) if MT[ja, ia] else 0
    P("  U2.3 在顶层铜岛 #%d" % isl)
    sub = (labT == isl) if isl else np.zeros_like(MT)
    P("  该铜岛总面积 %.2f mm2" % (int(sub.sum()) * RES * RES))
    P()
    for name in targets:
        if name not in pos or name == 'U2_3': continue
        ib, jb = pxi(pos[name][0], pos[name][1])
        ib2 = int(labT[jb, ib]) if MT[jb, ib] else 0
        same = (ib2 == isl)
        w = width_within(sub, ia, ja, ib, jb) if same else 0.0
        P("  U2.3 -> %-6s (%-10s)  %s   %s" % (name, pos[name][2],
          "同一片" if same else "**不同片**", ("宽度 %.3f mm" % w) if same else ""))
P()
P("=" * 84)
P("IPC-2221 载流（1oz）：TPS62933 输入 典型 0.12A / 峰值 0.25A")
P("=" * 84)
def ipc(w, dT):
    A = w / 0.0254 * 1.378
    return 0.048 * (dT ** 0.44) * (A ** 0.725)
for w in (0.16, 0.3, 0.5, 0.8, 1.27, 2.0, 2.92):
    P("   %5.2f mm (%5.1f mil):  I@10C=%5.2f A  I@20C=%5.2f A  I@30C=%5.2f A" % (w, w / MIL, ipc(w, 10), ipc(w, 20), ipc(w, 30)))
_LOGF.close()
