# -*- coding: utf-8 -*-
"""Gerber 解析 v4 —— 基于已验证可用的解析器（_dbg.py 版本）+ 光圈选择识别。"""
import zipfile, io, sys, re, json, collections
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

DIR = r'C:\Users\16117\Desktop\Harness\资料\pcb工程'
OUT = r'C:\Users\16117\Desktop\Harness\硬件\tools\_geo.json'
S = 1e-5

COORD = re.compile(r'^(?:G(\d+))?(?:X(-?\d+))?(?:Y(-?\d+))?(?:I(-?\d+))?(?:J(-?\d+))?D0?([123])$')
ADD = re.compile(r'%ADD(\d+)([A-Za-z_0-9]+),([\d.Xx]+)\*%')


def load_ap(text):
    aps = {}
    for m in ADD.finditer(text):
        aps[int(m.group(1))] = (m.group(2), [float(v) for v in m.group(3).split('X') if v])
    return aps


def ap_size(spec):
    shape, p = spec
    if not p:
        return (0.0, 0.0)
    return (p[0], p[0]) if len(p) == 1 else (p[0], p[1])


def parse(text, dbg=False):
    flashes, draws, arcs = [], [], []
    cur_d = None
    x = y = px = py = 0
    interp = 1
    nsel = 0
    for raw in text.split('\n'):
        line = raw.strip()
        if not line or line.startswith('%') or line.startswith('G04'):
            continue
        if not line.endswith('*'):
            continue
        body = line[:-1]
        # 先处理光圈选择（可能整行就是 G54Dnn）
        msel = re.fullmatch(r'(?:G54)?D(\d+)', body)
        if msel:
            cur_d = int(msel.group(1))
            nsel += 1
            continue
        if re.fullmatch(r'G\d+', body):
            g = int(body[1:])
            if g in (1, 2, 3):
                interp = g
            continue
        for sub in re.findall(r'(?:G\d+)|(?:[XYIJ]-?\d+)*D0?[123]', body):
            m = COORD.match(sub)
            if not m:
                m2 = re.fullmatch(r'G(\d+)', sub)
                if m2 and int(m2.group(1)) in (1, 2, 3):
                    interp = int(m2.group(1))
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
                if interp == 2:
                    arcs.append((cur_d, px, py, x, y, int(i_ or 0), int(j_ or 0)))
                else:
                    draws.append((cur_d, px, py, x, y))
            elif d == 2:
                pass
            elif d == 3:
                flashes.append((cur_d, x, y))
            px, py = x, y
    if dbg:
        print('   光圈选择次数=%d  flashes=%d  draws=%d  arcs=%d' % (nsel, len(flashes), len(draws), len(arcs)))
        print('   flash 中 cur_d=None: %d    draw 中 cur_d=None: %d'
              % (sum(1 for d, _, _ in flashes if d is None), sum(1 for d, *_ in draws if d is None)))
    return flashes, draws, arcs


z = zipfile.ZipFile(DIR + r'\Gerber_PCB1_2026-09-26.zip')
geo = {'traces': [], 'pads': [], 'arcs': []}
for layer, gname in ((1, 'Gerber_TopLayer.GTL'), (2, 'Gerber_BottomLayer.GBL')):
    text = z.read(gname).decode('utf-8', 'replace')
    aps = load_ap(text)
    print('%s' % gname)
    fl, dr, ar = parse(text, dbg=True)
    for d, fx, fy in fl:
        if d in aps:
            w, h = ap_size(aps[d])
            geo['pads'].append({'layer': layer, 'shape': aps[d][0], 'x': fx * S, 'y': fy * S, 'w': w, 'h': h})
    for d, x1, y1, x2, y2 in dr:
        if d in aps:
            w, h = ap_size(aps[d])
            geo['traces'].append({'layer': layer, 'shape': aps[d][0], 'w': w, 'h': h,
                                  'x1': x1 * S, 'y1': y1 * S, 'x2': x2 * S, 'y2': y2 * S})
    for d, x1, y1, x2, y2, i_, j_ in ar:
        if d in aps:
            w, _ = ap_size(aps[d])
            geo['arcs'].append({'layer': layer, 'w': w, 'x1': x1 * S, 'y1': y1 * S,
                                'x2': x2 * S, 'y2': y2 * S, 'i': i_ * S, 'j': j_ * S})

json.dump(geo, open(OUT, 'w', encoding='utf-8'), ensure_ascii=False)
print('\npads=%d traces=%d arcs=%d' % (len(geo['pads']), len(geo['traces']), len(geo['arcs'])))

for layer, tag in ((1, '顶层'), (2, '底层')):
    d = collections.defaultdict(float)
    for t in geo['traces']:
        if t['layer'] == layer:
            L = ((t['x2'] - t['x1']) ** 2 + (t['y2'] - t['y1']) ** 2) ** 0.5
            d[round(t['w'], 4)] += L
    print('\n[%s] 走线宽度分布' % tag)
    print('   %-10s %-9s %s' % ('mm', 'mil', '总长mm'))
    for w in sorted(d, reverse=True):
        print('   %-10.4f %-9.1f %.1f' % (w, w / 0.0254, d[w]))
