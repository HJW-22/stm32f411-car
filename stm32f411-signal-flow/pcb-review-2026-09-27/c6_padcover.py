# -*- coding: utf-8 -*-
"""每块 VIN_12V 铺铜与关键焊盘的重叠面积 —— 看储能/去耦电容到底"压"在铺铜上多少。"""
import sys, os, json
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c6_padcover.txt'), 'w', encoding='utf-8')


class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()


sys.stdout = _T()


def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()


MIL = 0.0254
EP = os.path.join(HERE, 'ep27', 'Altium_stm32f411校赛小车扩展板_2026-09-24.epru')
fp = json.load(open(os.path.join(HERE, 'g27', 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
byname = {p['PIN_NAME']: p for p in pins}

# ---------- 1. 抽出所有 POUR ----------
lines = [l.rstrip('|') for l in open(EP, encoding='utf-8', errors='replace').read().split('\n')]
pours = []
for ln in lines:
    if '"type":"POUR"' not in ln or '||' not in ln: continue
    try:
        pours.append(json.loads(ln.split('||', 1)[1]))
    except Exception:
        pass


def poly_of(path):
    flat = path
    while isinstance(flat, list) and len(flat) == 1 and isinstance(flat[0], list):
        flat = flat[0]
    if isinstance(flat, list) and flat and flat[0] == 'R':
        x, y, w, h = flat[1], flat[2], flat[3], flat[4]
        return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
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


# ---------- 2. 栅格化 ----------
RES = 0.01
X0, Y0, X1, Y1 = 20.0, 8.0, 73.0, 34.0
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
P("栅格 %dx%d @ %.2f mm  窗口 x[%.0f,%.0f] y[%.0f,%.0f]" % (NX, NY, RES, X0, X1, Y0, Y1))

xs = X0 + (np.arange(NX) + .5) * RES
ys = Y0 + (np.arange(NY) + .5) * RES
XX = xs[None, :]; YY = ys[:, None]


def raster(pts):
    m = np.zeros((NY, NX), dtype=bool)
    if len(pts) < 3: return m
    p = np.asarray(pts, float)
    xa, ya = p[:, 0], p[:, 1]
    xb, yb = np.roll(xa, -1), np.roll(ya, -1)
    for r in range(NY):
        yy = ys[r]
        sel = ((ya <= yy) & (yb > yy)) | ((yb <= yy) & (ya > yy))
        if not sel.any(): continue
        p1, q1, p2, q2 = xa[sel], ya[sel], xb[sel], yb[sel]
        t = (yy - q1) / (q2 - q1); xi = p1 + t * (p2 - p1)
        dd = np.where(q2 > q1, 1, -1); o = np.argsort(xi, kind='stable'); xi = xi[o]; dd = dd[o]
        w = np.cumsum(dd); s = None; pv = 0
        for i in range(len(xi)):
            if pv == 0 and w[i] != 0: s = xi[i]
            elif pv != 0 and w[i] == 0:
                a = max(0, int((s - X0) / RES)); b = min(NX, int((xi[i] - X0) / RES) + 1)
                if b > a: m[r, a:b] = True
            pv = w[i]
    return m


vp = [b for b in pours if str(b.get('netName', '')).strip() == 'VIN_12V' and b.get('layerId') == 1]
P("\n顶层 VIN_12V 铺铜块数: %d" % len(vp))
masks = {}
for b in vp:
    nm = b.get('name', '?')
    pts = poly_of(b.get('path'))
    if len(pts) < 3: continue
    m = raster(pts)
    a = m.sum() * RES * RES
    if a < 0.01: continue
    masks[nm] = m
    pa = np.asarray(pts)
    P("   %-9s  %-24s 面积 %8.2f mm2   bbox x[%7.2f,%7.2f] y[%7.2f,%7.2f]"
      % (nm, str(b.get('netName')), a, pa[:, 0].min(), pa[:, 0].max(), pa[:, 1].min(), pa[:, 1].max()))

UNION = np.zeros((NY, NX), dtype=bool)
for m in masks.values(): UNION |= m


# ---------- 3. 焊盘 vs 铺铜 ----------
def padrect(name):
    p = byname[name]
    w, h = p['PAD_SIZEX'] * MIL, p['PAD_SIZEY'] * MIL
    if int(p['PAD_ANGLE']) % 180 == 90: w, h = h, w
    cx, cy = p['PIN_X'] * MIL, p['PIN_Y'] * MIL
    m = (np.abs(XX - cx) <= w / 2) & (np.abs(YY - cy) <= h / 2)
    return m, w, h, cx, cy, p['NET_NAME']


P("\n" + "=" * 92)
P("关键焊盘被 VIN_12V 顶层铺铜覆盖的比例")
P("=" * 92)
P("  %-9s %-9s %-16s %8s %9s %9s   %s" % ("焊盘", "网络", "位置(mm)", "盘面积", "铺铜覆盖", "覆盖率", "覆盖它的铺铜块"))
P("  " + "-" * 88)
watch = ['C17_1', 'C17_2', 'C14_1', 'C13_2', 'C16_2', 'U6_5', 'U7_5',
         'C1_2', 'C4_2', 'C5_2', 'U2_3', 'Q1_1', 'Q1_2', 'Q1_3', 'U4_1', 'R2_1']
for nm in watch:
    if nm not in byname: continue
    m, w, h, cx, cy, net = padrect(nm)
    pa = m.sum() * RES * RES
    inter = (m & UNION)
    ia = inter.sum() * RES * RES
    who = []
    for pn, pm in sorted(masks.items()):
        o = (m & pm).sum() * RES * RES
        if o > 0.002: who.append("%s(%.2f)" % (pn, o))
    P("  %-9s %-9s (%6.2f,%6.2f) %7.2f  %8.2f  %7.1f%%   %s"
      % (nm, net, cx, cy, pa, ia, 100.0 * ia / pa if pa > 0 else 0, " ".join(who) if who else "—"))

# ---------- 4. 两块储能电容的铜"落点"竖向切面 ----------
P("\n" + "=" * 92)
P("C17_1 与 C14_1 所在列上的 VIN_12V 铺铜竖向切面（看焊盘是不是只挂了一条边）")
P("=" * 92)
for nm in ['C17_1', 'C14_1', 'C13_2', 'C16_2']:
    p = byname[nm]
    cx = p['PIN_X'] * MIL
    ix = int(round((cx - X0) / RES))
    if not (0 <= ix < NX): continue
    col = UNION[:, ix]
    segs = []
    j = 0
    while j < NY:
        if col[j]:
            j0 = j
            while j < NY and col[j]: j += 1
            segs.append((Y0 + j0 * RES, Y0 + j * RES))
        else: j += 1
    pad = padrect(nm)
    pc = pad[0][:, ix]
    ps = []
    j = 0
    while j < NY:
        if pc[j]:
            j0 = j
            while j < NY and pc[j]: j += 1
            ps.append((Y0 + j0 * RES, Y0 + j * RES))
        else: j += 1
    P("  %-8s x=%.3f  焊盘 y 段: %s" % (nm, cx, " | ".join("%.2f~%.2f" % s for s in ps)))
    P("           该列 VIN_12V 铺铜 y 段: %s" % (" | ".join("%.2f~%.2f" % s for s in segs) or "无"))

_LOGF.close()
