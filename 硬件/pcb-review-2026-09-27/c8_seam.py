# -*- coding: utf-8 -*-
"""接缝处逐列分解：POUR14 / POUR8 / POUR9 各自在每一列占多少，并集是否连续。
   目的：确认"电流必须穿过的截面"到底由谁提供、多宽。"""
import sys, os, json
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c8_seam.txt'), 'w', encoding='utf-8')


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
        return [(x * MIL, y * MIL), ((x + w) * MIL, y * MIL),
                ((x + w) * MIL, (y + h) * MIL), (x * MIL, (y + h) * MIL)]
    pts = []; i = 0
    while i < len(flat):
        v = flat[i]
        if isinstance(v, str): i += 1; continue
        if i + 1 < len(flat) and isinstance(flat[i + 1], (int, float)):
            pts.append((v * MIL, flat[i + 1] * MIL)); i += 2
        else: i += 1
    return pts


WANT = {'POUR14', 'POUR8', 'POUR9', 'POUR3'}
POLY = {}
for b in pours:
    nm = b.get('name', '')
    if nm in WANT and str(b.get('netName', '')).strip() == 'VIN_12V':
        POLY[nm] = poly_of(b.get('path'))

P("=== 三个铺铜多边形的顶点数与逐个顶点（mm）===")
for nm in ['POUR14', 'POUR8', 'POUR9']:
    p = POLY.get(nm)
    if not p: P("  %s 缺失" % nm); continue
    P("\n  %s  顶点数 = %d" % (nm, len(p)))
    for (x, y) in p:
        P("      (%8.4f, %8.4f)" % (x, y))


def col_runs(pts, xprobe):
    """在 x = xprobe 竖线上求多边形内部的所有 y 区间（偶奇规则）。"""
    if not pts or len(pts) < 3: return []
    p = np.asarray(pts, float)
    xa, ya = p[:, 0], p[:, 1]
    xb, yb = np.roll(xa, -1), np.roll(ya, -1)
    sel = ((xa <= xprobe) & (xb > xprobe)) | ((xb <= xprobe) & (xa > xprobe))
    if not sel.any(): return []
    p1, q1, p2, q2 = xa[sel], ya[sel], xb[sel], yb[sel]
    t = (xprobe - p1) / (p2 - p1)
    ys = q1 + t * (q2 - q1)
    dd = np.where(p2 > p1, 1, -1)
    o = np.argsort(ys, kind='stable'); ys = ys[o]; dd = dd[o]
    w = np.cumsum(dd)
    out = []; s = None; pv = 0
    for i in range(len(ys)):
        if pv == 0 and w[i] != 0: s = ys[i]
        elif pv != 0 and w[i] == 0:
            if s is not None and ys[i] - s > 1e-4: out.append((s, ys[i]))
        pv = w[i]
    return out


def merge(runs):
    if not runs: return []
    rs = sorted(runs); out = [list(rs[0])]
    for a, b in rs[1:]:
        if a <= out[-1][1] + 1e-4: out[-1][1] = max(out[-1][1], b)
        else: out.append([a, b])
    return [(a, b) for a, b in out]


P("\n\n" + "=" * 100)
P("接缝带逐列分解  (x 从 64.40 到 69.40，步长 0.05 mm)")
P("=" * 100)
P("  %-8s | %-30s | %-30s | %-30s | %s" % ("x (mm)", "POUR14", "POUR9", "POUR8", "三块并集"))
P("  " + "-" * 96)
for i in range(101):
    x = 64.40 + i * 0.05
    segs = {}
    for nm in ['POUR14', 'POUR9', 'POUR8']:
        segs[nm] = col_runs(POLY.get(nm), x)
    allr = merge(segs['POUR14'] + segs['POUR9'] + segs['POUR8'])
    fmt = lambda rs: (" ".join("%.2f~%.2f(%.2f)" % (a, b, b - a) for a, b in rs)) or "—"
    tot = sum(b - a for a, b in allr)
    mark = ""
    if x >= 66.95 and x <= 67.15: mark = "  <<< 接缝带"
    P("  %-8.2f | %-30s | %-30s | %-30s | %s  =%.3f%s"
      % (x, fmt(segs['POUR14']), fmt(segs['POUR9']), fmt(segs['POUR8']), fmt(allr), tot, mark))

P("\n\n" + "=" * 100)
P("POUR9（那座桥）自身的截面扫描：它在 x 方向上的高度是不是恒定 1.27 mm")
P("=" * 100)
h = []
for i in range(0, 281):
    x = 64.60 + i * 0.01
    rs = col_runs(POLY.get('POUR9'), x)
    tot = sum(b - a for a, b in rs)
    h.append((x, tot))
act = [t for x, t in h if t > 0.001]
if act:
    P("  POUR9 起止 x = %.3f ~ %.3f mm   长度 %.3f mm" % (h[0][0], h[-1][0], h[-1][0] - h[0][0]))
    P("  高度：最小 %.4f   最大 %.4f   中位 %.4f mm" % (min(act), max(act), sorted(act)[len(act) // 2]))
    P("\n  两端渐变过程（每 0.05 mm）:")
    for i in range(0, 281, 5):
        x, t = h[i]
        if t > 0.001:
            P("     x=%.2f  高度 %.4f mm" % (x, t))
_LOGF.close()
