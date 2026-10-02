# -*- coding: utf-8 -*-
"""定查：TPS62933(U2) 输入电容附近的 VIN_12V 铺铜是否被缝断开，实际连接多宽。"""
import sys, os, json, math, io
import numpy as np
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
RES = 0.01                       # 细网格：0.01 mm
XMIN, YMIN, XMAX, YMAX = 62.0, 20.0, 76.0, 34.0
NX = int((XMAX - XMIN) / RES) + 1
NY = int((YMAX - YMIN) / RES) + 1
MIL = 0.0254

fpj = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fpj['pins']['fields'], r)) for r in fpj['pins']['rows']]

def px(x, y):
    return int(round((x - XMIN) / RES)), int(round((y - YMIN) / RES))

print("=" * 92)
print("0) 先看清这一片的元件和网络")
print("=" * 92)
for name in ('U2', 'C4', 'C5', 'R1', 'R2', 'C2'):
    rows = [p for p in pins if p['PIN_NAME'].startswith(name + '_')]
    if not rows: continue
    seen = set()
    print("  %-4s" % name, end='')
    for p in sorted(rows, key=lambda p: p['PIN_NAME']):
        k = (p['PIN_NAME'], round(p['PIN_X'] * MIL, 3))
        if k in seen: continue
        seen.add(k)
        print("   %s=%-12s(%.3f,%.3f)" % (p['PIN_NAME'].split('_')[1], p['NET_NAME'],
                                          p['PIN_X'] * MIL, p['PIN_Y'] * MIL), end='')
    print()

# ---------------------------------------------------------------- 栅格化
def poly_mask(verts):
    m = np.zeros((NY, NX), dtype=bool)
    v = np.asarray(verts, float); x1, y1 = v[:, 0], v[:, 1]
    x2, y2 = np.roll(x1, -1), np.roll(y1, -1)
    r0 = max(0, int((min(y1.min(), y2.min()) - YMIN) / RES)); r1 = min(NY - 1, int((max(y1.max(), y2.max()) - YMIN) / RES) + 1)
    for r in range(r0, r1 + 1):
        yy = YMIN + (r + .5) * RES
        sel = ((y1 <= yy) & (y2 > yy)) | ((y2 <= yy) & (y1 > yy))
        if not sel.any(): continue
        xa, ya, xb, yb = x1[sel], y1[sel], x2[sel], y2[sel]
        t = (yy - ya) / (yb - ya); xs = xa + t * (xb - xa)
        dd = np.where(yb > ya, 1, -1); o = np.argsort(xs, kind='stable'); xs = xs[o]; dd = dd[o]
        w = np.cumsum(dd); ep = ((xs - XMIN) / RES).astype(int); s = None; pv = 0
        for i in range(len(xs)):
            if pv == 0 and w[i] != 0: s = ep[i]
            elif pv != 0 and w[i] == 0:
                a = max(0, s); b = min(NX, ep[i])
                if b > a: m[r, a:b] = True
            pv = w[i]
    return m

def seg(m, x1, y1, x2, y2, w):
    r = w / 2 + RES
    i0 = max(0, int((min(x1, x2) - r - XMIN) / RES)); i1 = min(NX - 1, int((max(x1, x2) + r - XMIN) / RES) + 1)
    j0 = max(0, int((min(y1, y2) - r - YMIN) / RES)); j1 = min(NY - 1, int((max(y1, y2) + r - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return
    xs = XMIN + (np.arange(i0, i1 + 1) + .5) * RES; ys = YMIN + (np.arange(j0, j1 + 1) + .5) * RES
    dx = xs[None, :] - x1; dy = ys[:, None] - y1
    L2 = (x2 - x1) ** 2 + (y2 - y1) ** 2
    t = np.clip((dx * (x2 - x1) + dy * (y2 - y1)) / L2, 0, 1) if L2 > 1e-12 else np.zeros_like(dx)
    m[j0:j1 + 1, i0:i1 + 1] |= ((xs[None, :] - (x1 + t * (x2 - x1))) ** 2 +
                                (ys[:, None] - (y1 + t * (y2 - y1))) ** 2) <= (w / 2 + .5 * RES) ** 2

def flash(m, fx, fy, ap):
    rr = max(ap.w, ap.h) / 2 + RES
    i0 = max(0, int((fx - rr - XMIN) / RES)); i1 = min(NX - 1, int((fx + rr - XMIN) / RES) + 1)
    j0 = max(0, int((fy - rr - YMIN) / RES)); j1 = min(NY - 1, int((fy + rr - YMIN) / RES) + 1)
    if i1 < i0 or j1 < j0: return
    xs = XMIN + (np.arange(i0, i1 + 1) + .5) * RES; ys = YMIN + (np.arange(j0, j1 + 1) + .5) * RES
    m[j0:j1 + 1, i0:i1 + 1] |= (np.abs(xs[None, :] - fx) <= ap.w / 2 + .5 * RES) & (np.abs(ys[:, None] - fy) <= ap.h / 2 + .5 * RES)

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))

def build(G, with_pour=True):
    m = np.zeros((NY, NX), dtype=bool)
    if with_pour:
        for poly in G.regions:
            if len(poly) >= 3: m |= poly_mask(poly)
    for (x1, y1, x2, y2, w) in G.draws:
        if w > 0: seg(m, x1, y1, x2, y2, max(w, RES))
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if ap: flash(m, fx, fy, ap)
    return m

print()
print("=" * 92)
print("1) 栅格化（只这一片，0.01 mm）")
print("=" * 92)
MT = build(gtl); MB = build(gbl)
PT = build(gtl, with_pour=True)
print("  窗口 x[%.1f,%.1f] y[%.1f,%.1f]  顶层铜 %.2f mm²  底层铜 %.2f mm²"
      % (XMIN, XMAX, YMIN, YMAX, MT.sum() * RES * RES, MB.sum() * RES * RES))

# ---------------------------------------------------------------- VIN_12V 连通性
from scipy import ndimage
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)

labT, _ = ndimage.label(MT, structure=st)
labB, _ = ndimage.label(MB, structure=st)
par = {}
def find(a):
    r = a
    while par.get(r, r) != r: r = par[r]
    while par.get(a, a) != a: par[a], a = r, par[a]
    return r
def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb: par[rb] = ra
for i in range(1, int(labT.max()) + 1): par[('T', i)] = ('T', i)
for i in range(1, int(labB.max()) + 1): par[('B', i)] = ('B', i)
for (x, y, dia, t) in dpth.holes:
    i, j = px(x, y)
    if 0 <= i < NX and 0 <= j < NY:
        a, b = int(labT[j, i]), int(labB[j, i])
        if a > 0 and b > 0: union(('T', a), ('B', b))

print()
print("=" * 92)
print("2) 这一片每个 VIN_12V 焊盘，从 Q1（12V 入口）过来的最小连续宽度")
print("=" * 92)

# 用全板粗网格找 Q1 的根（简化：直接看本窗口内 VIN_12V 铜是否自成一个连通块）
v12pads = {}
for p in pins:
    if p['NET_NAME'] != 'VIN_12V': continue
    x, y = p['PIN_X'] * MIL, p['PIN_Y'] * MIL
    if XMIN <= x <= XMAX and YMIN <= y <= YMAX:
        v12pads[p['PIN_NAME']] = (x, y)
print("  本窗口内的 VIN_12V 焊盘:", ", ".join(sorted(v12pads)))

groups = {}
for name, (x, y) in sorted(v12pads.items()):
    i, j = px(x, y)
    lt = int(labT[j, i]) if MT[j, i] else 0
    lb = int(labB[j, i]) if MB[j, i] else 0
    roots = set()
    if lt: roots.add(find(('T', lt)))
    if lb: roots.add(find(('B', lb)))
    if not roots:
        print("   %-8s (%.3f,%.3f)  **焊盘中心没有铜**" % (name, x, y)); continue
    r0 = sorted(roots)[0]
    groups.setdefault(r0, []).append(name)
    print("   %-8s (%.3f,%.3f)  铜岛=%s" % (name, x, y, sorted(roots)))

print()
print("  => 同一片铜上的 VIN_12V 焊盘分组：")
for g, names in groups.items():
    print("     组 %-14s : %s" % (str(g), ", ".join(names)))
print("     %s" % ("✅ 全部在同一片铜上" if len(groups) == 1 else "🔴 分成了 %d 片（中间有缝！）" % len(groups)))

# ---------------------------------------------------------------- 逐像素找"最窄处"
print()
print("=" * 92)
print("3) 找这一片 VIN_12V 铜的最窄通道（腐蚀法）")
print("=" * 92)
# 只保留 VIN_12V 的铜：用焊盘位置回推——取包含 VIN_12V 焊盘的连通块
mask = np.zeros((NY, NX), dtype=bool)
keep = set()
for name, (x, y) in v12pads.items():
    i, j = px(x, y)
    if MT[j, i]: keep.add(find(('T', int(labT[j, i]))))
    if MB[j, i]: keep.add(find(('B', int(labB[j, i]))))
for i in range(1, int(labT.max()) + 1):
    if find(('T', i)) in keep: mask |= (labT == i)
for i in range(1, int(labB.max()) + 1):
    if find(('B', i)) in keep: mask |= (labB == i)
print("  这片铜面积 %.2f mm²" % (mask.sum() * RES * RES))

# 找出两个 VIN_12V 焊盘之间最窄的必经通道
names = sorted(v12pads)
print()
for a in range(len(names)):
    for b in range(a + 1, len(names)):
        na, nb = names[a], names[b]
        (xa, ya), (xb, yb) = v12pads[na], v12pads[nb]
        ia, ja = px(xa, ya); ib, jb = px(xb, yb)
        best = 0
        for k in range(0, 400):
            er = ndimage.binary_erosion(mask, structure=st, iterations=k) if k else mask
            if not er.any(): break
            # 两端各找一个小窗口里还有没有铜
            ra = 30
            wa = er[max(0, ja - ra):ja + ra + 1, max(0, ia - ra):ia + ra + 1]
            wb = er[max(0, jb - ra):jb + ra + 1, max(0, ib - ra):ib + ra + 1]
            if not wa.any() or not wb.any(): break
            l2, _ = ndimage.label(er, structure=st)
            sa = set(np.unique(l2[max(0, ja - ra):ja + ra + 1, max(0, ia - ra):ia + ra + 1])) - {0}
            sb = set(np.unique(l2[max(0, jb - ra):jb + ra + 1, max(0, ib - ra):ib + ra + 1])) - {0}
            if sa & sb: best = k
            elif k > best + 3: break
        if best:
            print("  %-8s <-> %-8s   最小连续宽度 = %6.3f mm (%5.1f mil)  [%.2f,%.2f]-[%.2f,%.2f]"
                  % (na, nb, 2 * best * RES, 2 * best * RES / MIL, xa, ya, xb, yb))

# ---------------------------------------------------------------- 载流
print()
print("=" * 92)
print("4) IPC-2221 载流（1 oz 外层）")
print("=" * 92)
def ipc(w_mm, dT, oz=1.0, internal=False):
    k = 0.024 if internal else 0.048
    A = w_mm / 0.0254 * (1.378 * oz)
    return k * (dT ** 0.44) * (A ** 0.725)
for w in (1.27, 1.5, 2.0, 2.92):
    print("   宽度 %5.2f mm (%5.1f mil):  I@10C=%5.2f A   I@20C=%5.2f A   I@30C=%5.2f A"
          % (w, w / MIL, ipc(w, 10), ipc(w, 20), ipc(w, 30)))
print()
print("   参考：硬件手册 §7.3 的 TPS62933 输入电流 = 典型 0.12 A / 峰值 0.25 A")
