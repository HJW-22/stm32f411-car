# -*- coding: utf-8 -*-
"""_geo6_u9c.py —— 定位 U9(ESP8266 正点原子模块) 的丝印外框，确定天线端朝向，
并在 GTL/GBL 上核查该区域有没有铜。

产出 tools/_geo6_u9c.txt
"""
import zipfile, io, sys, os, re, math, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_u9c.txt')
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
    flashes, traces, fills = [], [], []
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
                    traces.append((cur_d, px * S, py * S, x * S, y * S))
            elif d == 3:
                flashes.append((cur_d, x * S, y * S))
            px, py = x, y
    return flashes, traces, fills


z = zipfile.ZipFile(ZIP)

# ---- 1) GTO: 找包含 U9 附近的"大轮廓多边形"（填充块 或 长周长细线簇）----
GTO = z.read('Gerber_TopSilkscreenLayer.GTO').decode('utf-8', 'replace')
ap_ = load_ap(GTO)
fl, tr, fi = parse(GTO)


def bbox(poly):
    xs = [p[0] for p in poly]
    ys = [p[1] for p in poly]
    return min(xs), max(xs), min(ys), max(ys)


P('=' * 96)
P('一、GTO 填充块中"大尺寸"的（可能是模块外框）')
P('=' * 96)
P('  %-6s %7s %24s %16s %s' % ('块#', '顶点', 'bbox x[min,max] y[min,max]', '尺寸 mm', '是否含 U9 中心'))
for k, poly in enumerate(fi):
    x0, x1, y0, y1 = bbox(poly)
    if (x1 - x0) >= 5 or (y1 - y0) >= 5:
        inside = x0 <= U9[0] <= x1 and y0 <= U9[1] <= y1
        P('  %-6d %7d  x[%8.2f,%8.2f] y[%8.2f,%8.2f]  %6.2f × %-6.2f  %s'
          % (k, len(poly), x0, x1, y0, y1, x1 - x0, y1 - y0, '★是' if inside else ''))
big = [(k, poly) for k, poly in enumerate(fi) if (bbox(poly)[1] - bbox(poly)[0]) >= 5 or (bbox(poly)[3] - bbox(poly)[2]) >= 5]
if not big:
    P('  （没有 ≥5mm 的丝印填充块）')

# ---- 2) 用"细线网络"还原模块矩形轮廓：找 U9 周围水平/垂直线段的最长跨度 ----
P('')
P('=' * 96)
P('二、U9 周围丝印线段跨度（找模块矩形边）')
P('=' * 96)
near = [t for t in tr if abs(t[1] - U9[0]) < 22 and abs(t[3] - U9[0]) < 22
        and abs(t[2] - U9[1]) < 22 and abs(t[4] - U9[1]) < 22]
P('  U9 周围 22mm 内丝印线 %d 条' % len(near))
hor = sorted((max(t[1], t[3]) - min(t[1], t[3]), min(t[2], t[4]), min(t[1], t[3]), max(t[1], t[3]))
             for t in near if abs(t[2] - t[4]) < 1e-6)
ver = sorted((max(t[2], t[4]) - min(t[2], t[4]), min(t[1], t[3]), min(t[2], t[4]), max(t[2], t[4]))
             for t in near if abs(t[1] - t[3]) < 1e-6)
P('  水平线 %d 条，最长的 8 条（长度, y, x0, x1）:' % len(hor))
for h in sorted(hor, reverse=True)[:8]:
    P('     len=%7.2f  y=%8.2f  x[%8.2f,%8.2f]' % h)
P('  垂直线 %d 条，最长的 8 条（长度, x, y0, y1）:' % len(ver))
for v in sorted(ver, reverse=True)[:8]:
    P('     len=%7.2f  x=%8.2f  y[%8.2f,%8.2f]' % v)

# ---- 3) 铜：U9 周围 24mm 方形分格统计（4mm 网格），看哪块最"空" ----
P('')
P('=' * 96)
P('三、GTL 顶层铜 4mm 网格密度图（U9 中心 ±20mm；数字=格内走线总长 mm）')
P('=' * 96)
GTL = z.read('Gerber_TopLayer.GTL').decode('utf-8', 'replace')
gfl, gtr, gfi = parse(GTL)
STEP = 4.0


def grid_map(x0c, y0c, half, traces):
    nx = int(2 * half / STEP)
    m = [[0.0] * nx for _ in range(nx)]
    for t in traces:
        for k in range(21):
            u = k / 20
            x = t[1] + u * (t[3] - t[1])
            y = t[2] + u * (t[4] - t[2])
            i = int((x - (x0c - half)) / STEP)
            j = int((y - (y0c - half)) / STEP)
            if 0 <= i < nx and 0 <= j < nx:
                m[j][i] += math.hypot(t[3] - t[1], t[4] - t[2]) / 21
    return m


HALF = 20.0
m = grid_map(U9[0], U9[1], HALF, gtr)
P('  y 从下往上（每格 %.0fmm；★=U9 中心所在格）' % STEP)
for j in range(len(m) - 1, -1, -1):
    yv = U9[1] - HALF + j * STEP
    row = ''
    for i in range(len(m[j])):
        xv = U9[0] - HALF + i * STEP
        c = '★' if (xv <= U9[0] < xv + STEP and yv <= U9[1] < yv + STEP) else ' '
        v = m[j][i]
        row += ('%s%5.0f' % (c, v))
    P('  y=%6.1f %s' % (yv, row))
P('  x 轴: %s' % ' '.join('%5.0f' % (U9[0] - HALF + i * STEP) for i in range(len(m[0]))))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
