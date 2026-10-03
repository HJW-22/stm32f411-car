# -*- coding: utf-8 -*-
"""最终检查：走线（排除 G36/G37 填充区）+ 间距 + 天线净空 + 底层铺地。"""
import zipfile, io, sys, re, json, collections, math
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

DIR = r'C:\Users\16117\Desktop\Harness\资料\pcb工程'
OUT = r'C:\Users\16117\Desktop\Harness\硬件\tools\_geo.json'
S = 1e-5
COORD = re.compile(r'^(?:G(\d+))?(?:X(-?\d+))?(?:Y(-?\d+))?(?:I(-?\d+))?(?:J(-?\d+))?D0?([123])$')
ADD = re.compile(r'%ADD(\d+)([A-Za-z_0-9]+),([\d.Xx]+)\*%')


def load_ap(text):
    return {int(m.group(1)): (m.group(2), [float(v) for v in m.group(3).split('X') if v])
            for m in ADD.finditer(text)}


def ap_size(spec):
    shape, p = spec
    if not p:
        return (0.0, 0.0)
    return (p[0], p[0]) if len(p) == 1 else (p[0], p[1])


def parse(text):
    flashes, traces, arcs, fills = [], [], [], []
    cur_d = None
    x = y = px = py = 0
    interp = 1
    in_region = False
    region_pts = []
    for raw in text.split('\n'):
        line = raw.strip()
        if not line or line.startswith('%') or line.startswith('G04') or not line.endswith('*'):
            continue
        body = line[:-1]
        if body == 'G36':
            in_region = True; region_pts = []; continue
        if body == 'G37':
            if len(region_pts) >= 3:
                fills.append(region_pts)
            in_region = False; region_pts = []; continue
        msel = re.fullmatch(r'(?:G54)?D(\d+)', body)
        if msel:
            cur_d = int(msel.group(1)); continue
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
                    region_pts.append((x * S, y * S))
                elif cur_d is not None:
                    traces.append((cur_d, px * S, py * S, x * S, y * S))
            elif d == 3:
                flashes.append((cur_d, x * S, y * S))
            px, py = x, y
    return flashes, traces, fills


z = zipfile.ZipFile(DIR + r'\Gerber_PCB1_2026-09-26.zip')
geo = {'traces': [], 'pads': [], 'fills': {}}
for layer, gname in ((1, 'Gerber_TopLayer.GTL'), (2, 'Gerber_BottomLayer.GBL')):
    text = z.read(gname).decode('utf-8', 'replace')
    aps = load_ap(text)
    fl, tr, fills = parse(text)
    print('%-26s  Flash%5d  走线%5d  填充区%4d' % (gname, len(fl), len(tr), len(fills)))
    for d, fx, fy in fl:
        if d in aps:
            w, h = ap_size(aps[d])
            geo['pads'].append({'layer': layer, 'shape': aps[d][0], 'x': fx, 'y': fy, 'w': w, 'h': h})
    for d, x1, y1, x2, y2 in tr:
        if d in aps:
            w, h = ap_size(aps[d])
            geo['traces'].append({'layer': layer, 'shape': aps[d][0], 'w': w, 'h': h,
                                  'x1': x1, 'y1': y1, 'x2': x2, 'y2': y2})
    geo['fills'][layer] = fills
    if fills:
        allp = [p for f in fills for p in f]
        xs = [p[0] for p in allp]; ys = [p[1] for p in allp]
        print('     填充区 bbox x[%.2f,%.2f] y[%.2f,%.2f] mm' % (min(xs), max(xs), min(ys), max(ys)))

json.dump(geo, open(OUT, 'w', encoding='utf-8'), ensure_ascii=False)
print('\n走线 %d 条，焊盘 %d 个' % (len(geo['traces']), len(geo['pads'])))

print('\n=== 走线宽度分布（已排除铺铜填充）===')
for layer, tag in ((1, '顶层'), (2, '底层')):
    d = collections.defaultdict(float)
    for t in geo['traces']:
        if t['layer'] == layer:
            d[round(t['w'], 4)] += math.hypot(t['x2'] - t['x1'], t['y2'] - t['y1'])
    print('  [%s]' % tag)
    for w in sorted(d, reverse=True):
        print('     %-9.4f mm = %-6.1f mil   总长 %7.1f mm' % (w, w / 0.0254, d[w]))

# ---- 电机线宽度核对（4 条 PWM 相关最粗的线）
print('\n=== 最粗的走线（宽 >= 0.79mm）端点 ===')
big = [t for t in geo['traces'] if t['w'] >= 0.79]
print('  共 %d 段' % len(big))
for t in big[:30]:
    print('    层%d w=%.4f  (%.2f,%.2f) -> (%.2f,%.2f)' % (t['layer'], t['w'], t['x1'], t['y1'], t['x2'], t['y2']))
