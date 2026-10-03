# -*- coding: utf-8 -*-
"""_geo6_u9.py —— 定稿 U9(ESP8266) 位置取证 + 天线区铺铜检查。

1) 从 .epru 的 PCB 文档区段里取 U9 的轮廓几何（PRIMITIVE / FILL / LINE），
   换算到板坐标，得出模块本体与"天线端"在定稿里的真实位置。
2) 用该真实位置在**新** Gerber 的 GTL/GBL 上检查：走线、焊盘、G36/G37 铺铜
   是否落在天线端区域（含丝印 GTO 的同区对比）。

产出 tools/_geo6_u9.txt
"""
import zipfile, io, sys, os, re, json, math, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_u9.txt')
EPRO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
ZIP = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
S = 1e-5

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def attrs_of(l):
    i = l.find('||{')
    if i < 0:
        return None
    try:
        return json.loads(l[i + 2:].rstrip('|'))
    except Exception:
        return None


# ================= 1) .epru 里 U9 的轮廓 =================
z = zipfile.ZipFile(EPRO)
name = [n for n in z.namelist() if n.endswith('.epru')][0]
lines = z.read(name).decode('utf-8', 'replace').split('\n')

comp, attrs_by_parent, lay_recs = {}, collections.defaultdict(list), {}
for i, l in enumerate(lines):
    if l.startswith('{"type":"COMPONENT"'):
        a = attrs_of(l)
        if not a or 'layerId' not in a:
            continue
        m = re.match(r'\{"type":"COMPONENT","ticket":(\d+),"id":"([^"]+)"', l)
        comp[m.group(2)] = a
    elif l.startswith('{"type":"ATTR"'):
        a = attrs_of(l)
        if a and a.get('key') == 'Designator':
            attrs_by_parent[a.get('parentId')] = a.get('value')

u9id = next((cid for cid, a in comp.items() if attrs_by_parent.get(cid) == 'U9'), None)
P('=' * 92)
P('一、.epru 中 U9 的记录')
P('=' * 92)
P('  U9 component id = %s' % u9id)
P('  attrs = %s' % json.dumps(comp[u9id], ensure_ascii=False))

# U9 的轮廓图元（parentId == u9id）
kids = collections.defaultdict(list)
for l in lines:
    t = re.match(r'\{"type":"([A-Za-z0-9_]+)"', l)
    if not t:
        continue
    a = attrs_of(l)
    if a and a.get('parentId') == u9id:
        kids[t.group(1)].append((l, a))
P('  U9 名下图元: %s' % {k: len(v) for k, v in kids.items()})


def bounds(items, keyx='x', keyy='y'):
    xs, ys = [], []
    for l, a in items:
        for kx, ky in ((keyx, keyy), ('x1', 'y1'), ('x2', 'y2')):
            if a.get(kx) is not None and a.get(ky) is not None:
                xs.append(float(a[kx]))
                ys.append(float(a[ky]))
    return (min(xs), max(xs), min(ys), max(ys)) if xs else None


for typ in ('PRIMITIVE', 'FILL', 'LINE', 'RECT', 'ARC', 'CIRCLE', 'POLY'):
    if kids.get(typ):
        b = bounds(kids[typ])
        P('    %-10s %3d 个  本地坐标 bbox=%s' % (typ, len(kids[typ]), b))

P('')
P('  提示：Footprint 本地坐标原点在元件锚点，需判断哪个方向是"天线端"。')
P('  先列出 U9 名下的图元原文（前 8 条）:')
n = 0
for typ, items in kids.items():
    for l, a in items:
        P('     %-10s %s' % (typ, l[:280]))
        n += 1
        if n >= 8:
            break
    if n >= 8:
        break

# ================= 2) 新 Gerber 上按 U9 位置查铜 =================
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


def pt_in_poly(pt, poly):
    x, y = pt
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi + 1e-12) + xi:
            inside = not inside
        j = i
    return inside


U9 = (8.890, 12.573)
BOXES = {
    'U9 本体 ±13mm': (U9[0] - 13, U9[0] + 13, U9[1] - 13, U9[1] + 13),
    'U9 左下 13×13': (U9[0] - 13, U9[0], U9[1] - 13, U9[1]),
    'U9 右侧 13×13': (U9[0], U9[0] + 13, U9[1] - 13, U9[1] + 13),
    'U9 左侧 13×13': (U9[0] - 13, U9[0], U9[1] - 13, U9[1] + 13),
    'U9 上侧 13×13': (U9[0] - 13, U9[0] + 13, U9[1], U9[1] + 13),
    'U9 下侧 13×13': (U9[0] - 13, U9[0] + 13, U9[1] - 13, U9[1]),
    '旧报告盒 x[-6.5,-1]y[5.5,9]': (-6.5, -1.0, 5.5, 9.0),
}

zg = zipfile.ZipFile(ZIP)
layers = {}
for lid, gn in ((1, 'Gerber_TopLayer.GTL'), (2, 'Gerber_BottomLayer.GBL'), (3, 'Gerber_TopSilkscreenLayer.GTO')):
    txt = zg.read(gn).decode('utf-8', 'replace')
    fl, tr, fi = parse(txt)
    layers[lid] = {'flash': fl, 'trace': tr, 'fill': fi, 'ap': load_ap(txt)}
    P('')
    P('  %s: Flash=%d 走线=%d 填充块=%d' % (gn, len(fl), len(tr), len(fi)))

P('')
P('=' * 92)
P('二、U9 天线区检查（U9 定稿锚点 (%.3f, %.3f) mm；PnP 量的是元件中心）' % U9)
P('=' * 92)
for tag, (x0, x1, y0, y1) in BOXES.items():
    P('')
    P('  【%s】x[%.2f,%.2f] y[%.2f,%.2f]' % (tag, x0, x1, y0, y1))
    for lid, ltag in ((1, 'GTL 顶层铜'), (2, 'GBL 底层铜'), (3, 'GTO 顶层丝印')):
        L = layers[lid]
        ints = [t for t in L['trace']
                if x0 <= t[1] <= x1 and x0 <= t[3] <= x1 and y0 <= t[2] <= y1 and y0 <= t[4] <= y1]
        pads = [f for f in L['flash'] if x0 <= f[1] <= x1 and y0 <= f[2] <= y1]
        # 铺铜：多边形与盒子是否重叠 + 盒子中心是否在铜内
        ov = []
        for k, poly in enumerate(L['fill']):
            px = [p[0] for p in poly]; py = [p[1] for p in poly]
            ox = max(0, min(max(px), x1) - max(min(px), x0))
            oy = max(0, min(max(py), y1) - max(min(py), y0))
            if ox > 0.05 and oy > 0.05:
                ov.append((k, ox, oy))
        ctr = ((x0 + x1) / 2, (y0 + y1) / 2)
        inpour = [k for k, poly in enumerate(L['fill']) if pt_in_poly(ctr, poly)]
        P('     %-10s 完全在内走线 %3d 条 | 焊盘 %3d 个 | 与 %d 块铺铜重叠 | 盒中心在铺铜内: %s'
          % (ltag, len(ints), len(pads), len(ov), inpour or '否'))
        ws = collections.Counter(round(L['ap'][t[0]][1][0], 4) for t in ints if t[0] in L['ap'])
        if ws:
            P('        走线宽度分布: %s' % dict(ws))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
