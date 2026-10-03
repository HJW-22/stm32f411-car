# -*- coding: utf-8 -*-
"""电机侧去耦铜岛的内部连接：POUR10/POUR19(左) 与 POUR12/POUR13(右)
   - 两两重叠面积
   - 用"最宽路径"(maximin on distance transform) 量出 电容焊盘 -> VBB 焊盘 的最细必经宽度
"""
import sys, os, json
import numpy as np
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c7_island.txt'), 'w', encoding='utf-8')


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
byname = {p['PIN_NAME']: p for p in (dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows'])}

lines = [l.rstrip('|') for l in open(EP, encoding='utf-8', errors='replace').read().split('\n')]
pours = []
for ln in lines:
    if '"type":"POUR"' not in ln or '||' not in ln: continue
    try: pours.append(json.loads(ln.split('||', 1)[1]))
    except Exception: pass


def poly_of(path):
    flat = path
    while isinstance(flat, list) and len(flat) == 1 and isinstance(flat[0], list):
        flat = flat[0]
    if isinstance(flat, list) and flat and flat[0] == 'R':
        x, y, w, h = flat[1], flat[2], flat[3], flat[4]
        return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
    pts = []; i = 0
    while i < len(flat):
        v = flat[i]
        if isinstance(v, str): i += 1; continue
        if i + 1 < len(flat) and isinstance(flat[i + 1], (int, float)):
            pts.append((v * MIL, flat[i + 1] * MIL)); i += 2
        else: i += 1
    return pts


RES = 0.01


def run(X0, Y0, X1, Y1, title, pairs):
    NX = int((X1 - X0) / RES) + 1
    NY = int((Y1 - Y0) / RES) + 1
    xs = X0 + (np.arange(NX) + .5) * RES
    ys = Y0 + (np.arange(NY) + .5) * RES
    XX = xs[None, :]; YY = ys[:, None]
    P("\n" + "=" * 92)
    P(title + "    窗口 x[%.1f,%.1f] y[%.1f,%.1f]  %dx%d" % (X0, X1, Y0, Y1, NX, NY))
    P("=" * 92)

    def raster(pts):
        m = np.zeros((NY, NX), dtype=bool)
        if len(pts) < 3: return m
        p = np.asarray(pts, float); xa, ya = p[:, 0], p[:, 1]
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

    masks = {}
    for b in pours:
        if str(b.get('netName', '')).strip() != 'VIN_12V' or b.get('layerId') != 1: continue
        nm = b.get('name', '?')
        pts = poly_of(b.get('path'))
        if len(pts) < 3: continue
        pa = np.asarray(pts)
        if pa[:, 0].max() < X0 or pa[:, 0].min() > X1 or pa[:, 1].max() < Y0 or pa[:, 1].min() > Y1: continue
        masks[nm] = raster(pts)
    U = np.zeros((NY, NX), dtype=bool)
    for m in masks.values(): U |= m
    P("  本窗口内 VIN_12V 铺铜块: %s" % ", ".join(sorted(masks)))
    P("\n  两两重叠面积 (mm2):")
    ks = sorted(masks)
    for i in range(len(ks)):
        for j in range(i + 1, len(ks)):
            o = (masks[ks[i]] & masks[ks[j]]).sum() * RES * RES
            if o > 0.0005:
                P("     %-8s ∩ %-8s = %8.3f" % (ks[i], ks[j], o))

    P("\n  最细必经宽度（焊盘 -> 焊盘，最宽路径法）:")
    D = ndimage.distance_transform_edt(U) * RES      # 到最近非铜的距离(mm)
    st8 = np.ones((3, 3), bool)

    def nearest_idx(pt):
        i, j = int(round((pt[0] - X0) / RES)), int(round((pt[1] - Y0) / RES))
        i = min(max(i, 0), NX - 1); j = min(max(j, 0), NY - 1)
        return j * NX + i

    for (a, b, note) in pairs:
        pa = (byname[a]['PIN_X'] * MIL, byname[a]['PIN_Y'] * MIL)
        pb = (byname[b]['PIN_X'] * MIL, byname[b]['PIN_Y'] * MIL)
        ia, ib = nearest_idx(pa), nearest_idx(pb)
        if not U.ravel()[ia] or not U.ravel()[ib]:
            P("     %-34s 探针不在铜上" % note); continue
        lo, hi, best = 0.0, float(D.max()), 0.0
        for _ in range(40):
            t = (lo + hi) / 2
            M = D >= t
            l, _ = ndimage.label(M, structure=st8)
            ra, rb = l.ravel()[ia], l.ravel()[ib]
            ok = (ra > 0 and ra == rb)
            if ok: best = t; lo = t
            else: hi = t
        P("     %-34s 最细宽 = %6.3f mm   (%s %.2f,%.2f -> %s %.2f,%.2f)"
          % (note, best * 2, a, pa[0], pa[1], b, pb[0], pb[1]))


run(21.0, 7.0, 35.0, 20.0, "【左电机】", [
    ('C17_1', 'U6_5', 'C17 100uF -> U6.5 VBB'),
    ('C13_2', 'U6_5', 'C13 0.22uF -> U6.5 VBB'),
    ('C17_1', 'C13_2', 'C17 储能 -> C13 高频'),
])
run(41.0, 7.0, 55.0, 20.0, "【右电机】", [
    ('C14_1', 'U7_5', 'C14 100uF -> U7.5 VBB'),
    ('C16_2', 'U7_5', 'C16 0.22uF -> U7.5 VBB'),
    ('C14_1', 'C16_2', 'C14 储能 -> C16 高频'),
])

_LOGF.close()
