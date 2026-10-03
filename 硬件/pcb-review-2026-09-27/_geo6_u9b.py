# -*- coding: utf-8 -*-
"""_geo6_u9b.py —— 用 GTO 丝印几何反推 U9 模块本体尺寸与"天线端"朝向，
再据此在 GTL/GBL 上核查天线禁布区有没有铜。

做法：
  1) 取 GTO 上全部细线（0.1524mm 等）与填充块，按 U9 定稿位置 (8.890,12.573)
     取邻域内的图元，做连通聚类（端点相接视为连通）。
  2) 输出最大簇的 bbox —— 即模块丝印外框，据此判断天线端。
  3) 在 U9 各方向 13mm 盒内统计顶层铜（走线/焊盘/铺铜）覆盖。

产出 tools/_geo6_u9b.txt
"""
import zipfile, io, sys, os, re, math, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_u9b.txt')
ZIP = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
S = 1e-5
U9 = (8.890, 12.573)

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)

COORD = re.compile(r'^(?:G(\d+))?(?:X(-?\d+))?(?:Y(-?\d+))?(?:I(-?\d+))?(?:J(-?\d+))?D0?([123])$')
ADD = re.compile(r'%ADD(\d+)([A-Za-z_0-9]+),([\d.Xx]+)\*%')


def load_ap(text):
    return {int(m.group(1)): (m.group(2), [float(v) for v in m.group(3).split('X') if v])
            for m in ADD.finditer(text)}


def parse(text):
    flashes, traces, fills, arcs = [], [], [], []
    cur_d, x, y, px, py, interp = None, 0, 0, 0, 0, 1
    in_region, pts = False, []
    for raw in text.split('\n'):
        line = raw.strip()
        if not line or line.startswith('%') or line.startswith('G04') or not line.endswith('*'):
            continue
        body = line[:-1]
        if body == 'G36':
            in_region, pts = True, []
            continue
        if body == 'G37':
            if len(pts) >= 3:
                fills.append(pts)
            in_region, pts = False, []
            continue
        msel = re.fullmatch(r'(?:G54)?D(\d+)', body)
        if msel:
            cur_d = int(msel.group(1))
            continue
        if re.fullmatch(r'G\d+', body):
            g = int(body[1:])
            if g in (1, 2, 3):
                interp = g
            continue
        for sub in re.findall(r'(?:G\d+)|(?:[XYIJ]-?\d+)*D0?[123]', body):
            m = COORD.match(sub)
            if not m:
                continue
            g, xs, ys, i_, j_, ds = m.groups()
            if g and int(g) in (1, 2, 3):
                interp = int(g)
            if xs is not None:
                x = int(xs)
            if ys is not None:
                y = int(ys)
            d = int(ds)
            if d == 1:
                if in_region:
                    pts.append((x * S, y * S))
                elif cur_d is not None:
                    if interp == 2:
                        arcs.append((cur_d, px * S, py * S, x * S, y * S))
                    else:
                        traces.append((cur_d, px * S, py * S, x * S, y * S))
            elif d == 3:
                flashes.append((cur_d, x * S, y * S))
            px, py = x, y
    return flashes, traces, fills, arcs


z = zipfile.ZipFile(ZIP)
GTO = z.read('Gerber_TopSilkscreenLayer.GTO').decode('utf-8', 'replace')
ap = load_ap(GTO)
fl, tr, fi, ar = parse(GTO)
P('=' * 90)
P('一、GTO 顶层丝印盘点')
P('=' * 90)
P('  Flash=%d  线=%d  填充块=%d  圆弧=%d' % (len(fl), len(tr), len(fi), len(ar)))
wcnt = collections.Counter(round(ap[t[0]][1][0], 4) for t in tr if t[0] in ap)
P('  线宽分布: %s' % dict(wcnt))

# --- U9 邻域 ---
R = 20.0
near = [t for t in tr if abs(t[1] - U9[0]) < R and abs(t[3] - U9[0]) < R
        and abs(t[2] - U9[1]) < R and abs(t[4] - U9[1]) < R]
P('  U9 邻域 %.0fmm 内丝印线 %d 条' % (R, len(near)))

# --- 连通聚类（端点距离 < 0.05mm 视为连通）---
EPS = 0.05
parent = list(range(len(near)))


def find(a):
    while parent[a] != a:
        parent[a] = parent[parent[a]]
        a = parent[a]
    return a


def uni(a, b):
    ra, rb = find(a), find(b)
    if ra != rb:
        parent[rb] = ra


def key(p):
    return (round(p[0] / EPS), round(p[1] / EPS))


grid = collections.defaultdict(list)
for i, t in enumerate(near):
    for p in ((t[1], t[2]), (t[3], t[4])):
        grid[key(p)].append(i)
for i, t in enumerate(near):
    for p in ((t[1], t[2]), (t[3], t[4])):
        kx, ky = key(p)
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for j in grid.get((kx + dx, ky + dy), []):
                    if i != j:
                        uni(i, j)

clusters = collections.defaultdict(list)
for i in range(len(near)):
    clusters[find(i)].append(i)

P('')
P('  连通簇 %d 个（列前 8 大）:' % len(clusters))
order = sorted(clusters.values(), key=len, reverse=True)
for ci, cl in enumerate(order[:8]):
    xs0 = min(min(near[i][1], near[i][3]) for i in cl)
    xs1 = max(max(near[i][1], near[i][3]) for i in cl)
    ys0 = min(min(near[i][2], near[i][4]) for i in cl)
    ys1 = max(max(near[i][2], near[i][4]) for i in cl)
    P('    簇#%d: %3d 条线  bbox x[%7.2f,%7.2f] y[%7.2f,%7.2f]  = %.2f × %.2f mm  中心(%.2f,%.2f)'
      % (ci, len(cl), xs0, xs1, ys0, ys1, xs1 - xs0, ys1 - ys0, (xs0 + xs1) / 2, (ys0 + ys1) / 2))

# --- GTO 填充块（丝印实心块，可能是模块外框或 logo）---
P('')
P('  U9 邻域 GTO 填充块:')
for k, poly in enumerate(fi):
    xs = [p[0] for p in poly]
    ys = [p[1] for p in poly]
    if min(xs) < U9[0] + R and max(xs) > U9[0] - R and min(ys) < U9[1] + R and max(ys) > U9[1] - R:
        P('    块#%d 顶点 %d  bbox x[%.2f,%.2f] y[%.2f,%.2f] = %.2f × %.2f mm'
          % (k, len(poly), min(xs), max(xs), min(ys), max(ys), max(xs) - min(xs), max(ys) - min(ys)))

# --- 顶层铜在 U9 邻域 ---
GTL = z.read('Gerber_TopLayer.GTL').decode('utf-8', 'replace')
gfl, gtr, gfi, gar = parse(GTL)
P('')
P('=' * 90)
P('二、GTL 顶层铜在 U9 邻域的分布（4 个 10×10mm 象限，看哪一侧"干净"）')
P('=' * 90)
QUAD = {
    '左下': (U9[0] - 15, U9[0], U9[1] - 15, U9[1]),
    '右下': (U9[0], U9[0] + 15, U9[1] - 15, U9[1]),
    '左上': (U9[0] - 15, U9[0], U9[1], U9[1] + 15),
    '右上': (U9[0], U9[0] + 15, U9[1], U9[1] + 15),
}
P('  %-6s %10s %10s %10s %10s %10s' % ('象限', '走线数', '总长mm', '焊盘', '铺铜块重叠', '结论'))
for tag, (x0, x1, y0, y1) in QUAD.items():
    ts = [t for t in gtr if x0 <= t[1] <= x1 and x0 <= t[3] <= x1 and y0 <= t[2] <= y1 and y0 <= t[4] <= y1]
    L = sum(math.hypot(t[3] - t[1], t[4] - t[2]) for t in ts)
    pd = [f for f in gfl if x0 <= f[1] <= x1 and y0 <= f[2] <= y1]
    ov = 0
    for poly in gfi:
        xs = [p[0] for p in poly]; ys = [p[1] for p in poly]
        if max(0, min(max(xs), x1) - max(min(xs), x0)) > 0.05 and max(0, min(max(ys), y1) - max(min(ys), y0)) > 0.05:
            ov += 1
    P('  %-6s %10d %10.1f %10d %10d %10s' % (tag, len(ts), L, len(pd), ov, '有铜'))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
