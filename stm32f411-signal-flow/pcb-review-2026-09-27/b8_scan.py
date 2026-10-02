# -*- coding: utf-8 -*-
"""切面扫描：从左到右切竖线，看 VIN_12V 铜的"总宽度"在哪最窄（U4/SMAJ15A 附近）。"""
import sys, os, json
import numpy as np
from scipy import ndimage
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b8_scan.txt'), 'w', encoding='utf-8')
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
X0, Y0, X1, Y1 = 56.0, 15.0, 67.0, 28.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254
P("窗口 x[%.0f,%.0f] y[%.0f,%.0f]  %.0fx%.0f mm @ %.2f -> %dx%d" % (X0, X1, Y0, Y1, X1 - X0, Y1 - Y0, RES, NX, NY))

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
MT = build(gtl)
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
lab, n = ndimage.label(MT, structure=st)

P()
P("本窗口内 U4(SMAJ15A) 的脚：")
for p in pins:
    if p['PIN_NAME'].startswith('U4_') and p['LAYER'] == 'T':
        P("   %-6s %-10s (%.3f, %.3f)" % (p['PIN_NAME'], p['NET_NAME'], p['PIN_X'] * MIL, p['PIN_Y'] * MIL))

# 找 VIN_12V 的岛
v12 = None
for p in pins:
    if p['PIN_NAME'] == 'U4_1' and p['LAYER'] == 'T':
        i, j = pxi(p['PIN_X'] * MIL, p['PIN_Y'] * MIL)
        for rad in (0, 1, 2, 3, 5, 8, 13, 20):
            sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
            if sub.any(): v12 = int(sub.max()); break
P()
if v12 is None:
    P("没找到 U4_1 的铜岛"); sys.exit()
mask = (lab == v12)
P("U4_1(VIN_12V) 所在顶层铜岛 #%d，面积 %.2f mm2" % (v12, int(mask.sum()) * RES * RES))
# 这个岛里都有谁的脚
names = {}
for p in pins:
    if p['LAYER'] != 'T': continue
    x, y = p['PIN_X'] * MIL, p['PIN_Y'] * MIL
    if not (X0 <= x <= X1 and Y0 <= y <= Y1): continue
    i, j = pxi(x, y)
    for rad in (0, 1, 2, 3, 5, 8, 13):
        sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
        if sub.any() and int(sub.max()) == v12:
            names.setdefault(p['NET_NAME'], []).append(p['PIN_NAME']); break
P("  岛上焊盘: %s" % ", ".join("%s: %s" % (k, ",".join(sorted(set(v)))) for k, v in names.items()))

# --- 竖线切面扫描
P()
P("=" * 84)
P("竖线切面扫描：每个 x 位置上，VIN_12V 铜被切到的总宽度")
P("=" * 84)
P("  %-8s %-12s %s" % ("x (mm)", "总宽度(mm)", "条带（每段的 y 范围）"))
prof = []
for ix in range(0, NX, 20):     # 每 0.2mm 切一次
    x = X0 + ix * RES
    col = mask[:, ix]
    if not col.any():
        prof.append((x, 0.0, [])); continue
    segs = []
    j = 0
    while j < NY:
        if col[j]:
            j0 = j
            while j < NY and col[j]: j += 1
            segs.append((Y0 + j0 * RES, Y0 + j * RES, (j - j0) * RES))
        else: j += 1
    tot = sum(s[2] for s in segs)
    prof.append((x, tot, segs))

cand = [p for p in prof if p[1] > 0.01]
mn = min(cand, key=lambda p: p[1]) if cand else None
for (x, tot, segs) in prof:
    mark = ""
    if mn and abs(x - mn[0]) < 0.001: mark = "   <<<< 最窄"
    if tot > 0.01:
        P("  %-8.2f %-12.3f %s%s" % (x, tot,
          " | ".join("%.2f~%.2f(%.2f)" % s for s in segs), mark))
P()
if mn:
    P("  >>> 最窄处 x=%.2f mm，VIN_12V 铜总宽 %.3f mm" % (mn[0], mn[1]))
_LOGF.close()
