# -*- coding: utf-8 -*-
"""能定死的检查：走线是否穿进铺铜填充区内部（真间距违规）+ 天线区铜的构成。"""
import json, io, sys, math, collections
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

G = json.load(open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\tools\_geo.json', encoding='utf-8'))
traces = G['traces']
fills = {int(k): v for k, v in G['fills'].items()}


def pt_in_poly(pt, poly):
    x, y = pt
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]; xj, yj = poly[j]
        if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi + 1e-12) + xi:
            inside = not inside
        j = i
    return inside


def seg_inside_count(a, b, poly, steps=20):
    """线段上采样，返回落在多边形内部的采样点数"""
    n = 0
    for k in range(steps + 1):
        t = k / steps
        p = (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]))
        if pt_in_poly(p, poly):
            n += 1
    return n


print('=' * 72)
print('一、走线是否"钻进"铺铜内部（真违规；铺铜已按 6mil 挖空的话不该发生）')
print('=' * 72)
for layer in (1, 2):
    fl = [f for f in fills.get(layer, []) if len(f) >= 3]
    ts = [t for t in traces if t['layer'] == layer]
    hits = []
    for poly in fl:
        px = [p[0] for p in poly]; py = [p[1] for p in poly]
        bx0, bx1, by0, by1 = min(px), max(px), min(py), max(py)
        for t in ts:
            if max(t['x1'], t['x2']) < bx0 or min(t['x1'], t['x2']) > bx1:
                continue
            if max(t['y1'], t['y2']) < by0 or min(t['y1'], t['y2']) > by1:
                continue
            mid = ((t['x1'] + t['x2']) / 2, (t['y1'] + t['y2']) / 2)
            if pt_in_poly(mid, poly):
                c = seg_inside_count((t['x1'], t['y1']), (t['x2'], t['y2']), poly)
                hits.append((c, t))
    hits.sort(key=lambda x: -x[0])
    print('\n  [层%d] 中点落在铺铜内部的走线: %d 条' % (layer, len(hits)))
    for c, t in hits[:15]:
        print('     采样点 %2d/21 在铜内  w%.3f (%.2f,%.2f)-(%.2f,%.2f)'
              % (c, t['w'], t['x1'], t['y1'], t['x2'], t['y2']))
    if not hits:
        print('     ✅ 没有任何走线钻进铺铜内部')

print('\n' + '=' * 72)
print('二、天线区铜的构成（逐块列出，判断是天线自己的走线还是"入侵"）')
print('=' * 72)
BOX = (-6.5, -1.0, 5.5, 9.0)
print('  检查盒 x[%.1f,%.1f] y[%.1f,%.1f]（U9 在 (9.65,0.89)，天线端朝左下）' % BOX)
for layer in (1, 2):
    print('\n  [层%d]' % layer)
    ts = [t for t in traces if t['layer'] == layer]
    inn = [t for t in ts if all(BOX[0] <= v <= BOX[2] for v in (t['x1'], t['x2'])) and
           all(BOX[1] <= v <= BOX[3] for v in (t['y1'], t['y2']))]
    print('    完全落在盒内的走线 %d 条:' % len(inn))
    for t in inn[:14]:
        print('       w%.3f  (%.2f,%.2f)-(%.2f,%.2f)  长%.2fmm'
              % (t['w'], t['x1'], t['y1'], t['x2'], t['y2'],
                 math.hypot(t['x2'] - t['x1'], t['y2'] - t['y1'])))
    fl = [f for f in fills.get(layer, []) if len(f) >= 3]
    for k, poly in enumerate(fl):
        px = [p[0] for p in poly]; py = [p[1] for p in poly]
        ox = max(0, min(max(px), BOX[2]) - max(min(px), BOX[0]))
        oy = max(0, min(max(py), BOX[3]) - max(min(py), BOX[1]))
        if ox > 0.2 and oy > 0.2:
            print('    填充区#%d 与此盒重叠 %.1f × %.1f mm（顶点数 %d）' % (k, ox, oy, len(poly)))
            print('       顶点范围 x[%.2f,%.2f] y[%.2f,%.2f]' % (min(px), max(px), min(py), max(py)))
