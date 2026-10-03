# -*- coding: utf-8 -*-
"""_geo6_board.py —— 针对 2026-09-26 18:55 定稿 Gerber 的独立复算。

产出（全部写到 tools/_geo6_board.txt）：
  1) 数据源指纹（各层 Gerber 头部时间戳）
  2) 板框（GKO）：顶点 bbox，mm + mil
  3) 钻孔：PTH / VIA / NPTH 刀径与孔数
  4) 安装孔（⌀3.2004）：坐标 + 孔距（X / Y / 对角）
  5) 铺铜填充区数量与面积（含 G36/G37 面积）
  6) 走线宽度分布（排除填充区）
  7) 最粗走线端点（电机线）
"""
import zipfile, io, sys, os, re, math

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_board.txt')
ZIP = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
S = 1e-5
MM2MIL = 1.0 / 0.0254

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


def ap_size(spec):
    shape, p = spec
    if not p:
        return (0.0, 0.0)
    return (p[0], p[0]) if len(p) == 1 else (p[0], p[1])


def parse(text, want_fills=False):
    """返回 flashes / traces / arcs / fills（单位 mm）"""
    flashes, traces, arcs, fills = [], [], [], []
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
    return flashes, traces, arcs, fills


def poly_area(poly):
    a = 0.0
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        a += x1 * y2 - x2 * y1
    return abs(a) / 2.0


z = zipfile.ZipFile(ZIP)

# ---------- 1) 指纹 ----------
P('=' * 74)
P('一、数据源指纹（Gerber 文件头 G04 时间戳）')
P('=' * 74)
P('  ZIP: %s' % ZIP)
P('  ZIP 文件时间: %s' % __import__('datetime').datetime.fromtimestamp(os.path.getmtime(ZIP)).strftime('%Y-%m-%d %H:%M:%S'))
for n in z.namelist():
    if n.lower().endswith(('.gtl', '.gbl', '.gko', '.drl', '.gto', '.gts')) or 'DRL' in n:
        t = z.read(n).decode('utf-8', 'replace')
        ts = [l for l in t.split('\n')[:8] if 'EasyEDA Pro' in l or ';EasyEDA Pro' in l]
        P('  %-38s %s' % (n, ts[0].strip('*; ') if ts else '(无时间戳)'))

# ---------- 2) 板框 ----------
P('')
P('=' * 74)
P('二、板框（Gerber_BoardOutlineLayer.GKO）')
P('=' * 74)
gko = z.read('Gerber_BoardOutlineLayer.GKO').decode('utf-8', 'replace')
_, gko_tr, gko_ar, _ = parse(gko)
apts = []
for d, x1, y1, x2, y2 in gko_tr:
    apts += [(x1, y1), (x2, y2)]
for d, x1, y1, x2, y2 in gko_ar:
    apts += [(x1, y1), (x2, y2)]
xs = [p[0] for p in apts]
ys = [p[1] for p in apts]
x0, x1_, y0, y1_ = min(xs), max(xs), min(ys), max(ys)
w_mm, h_mm = x1_ - x0, y1_ - y0
P('  线段 %d 段, 圆弧 %d 段, 端点顶点 %d 个' % (len(gko_tr), len(gko_ar), len(set(apts))))
P('  坐标范围 x[%.5f, %.5f]  y[%.5f, %.5f] mm' % (x0, x1_, y0, y1_))
P('  ▶ 实际板宽 = %.5f mm = %.1f mil = %.4f inch' % (w_mm, w_mm * MM2MIL, w_mm / 25.4))
P('  ▶ 实际板高 = %.5f mm = %.1f mil = %.4f inch' % (h_mm, h_mm * MM2MIL, h_mm / 25.4))
P('  ▶ 名义值（去 0.127 线宽外扩）≈ %.3f × %.3f mm = %.1f × %.1f mil'
  % (w_mm - 0.254, h_mm - 0.254, (w_mm - 0.254) * MM2MIL, (h_mm - 0.254) * MM2MIL))
P('  唯一顶点列表（去重后按 x,y 排序）:')
for p in sorted(set(apts)):
    P('      (%9.4f, %9.4f)' % p)

# ---------- 3) 钻孔 ----------
P('')
P('=' * 74)
P('三、钻孔表')
P('=' * 74)
drills = {}
for name, tag in (('Drill_PTH_Through.DRL', 'PTH 金属化孔'),
                  ('Drill_PTH_Through_Via.DRL', 'VIA 过孔'),
                  ('Drill_NPTH_Through.DRL', 'NPTH 非金属孔')):
    txt = z.read(name).decode('utf-8', 'replace')
    sizes = {int(m.group(1)): float(m.group(2))
             for m in re.finditer(r';Hole size (\d+) = ([\d.]+)', txt)}
    cur, holes, in_body = None, {}, False
    for line in txt.split('\n'):
        line = line.strip()
        if not line:
            continue
        if line == '%' or line == 'M95':
            in_body = True
            continue
        m = re.fullmatch(r'T0*(\d+)(?:C[\d.]+)?', line)
        if m and not line.startswith(';'):
            cur = int(m.group(1))
            holes.setdefault(cur, [])
            continue
        m = re.fullmatch(r'X(-?[\d.]+)Y(-?[\d.]+)', line)
        if m and cur is not None and in_body:
            holes[cur].append((float(m.group(1)), float(m.group(2))))
    tot = sum(len(v) for v in holes.values())
    P('')
    P('  [%s] %s' % (tag, name))
    P('    刀号  直径mm      直径mil   孔数')
    for t in sorted(holes):
        if holes[t] or t in sizes:
            P('    T%-3d  %8.4f   %7.1f   %4d' % (t, sizes.get(t, 0), sizes.get(t, 0) * MM2MIL, len(holes[t])))
    P('    ▶ 孔总数 = %d' % tot)
    drills[tag] = (sizes, holes)

# ---------- 4) 安装孔 ----------
P('')
P('=' * 74)
P('四、安装孔（⌀3.2004 mm = 126 mil）孔距')
P('=' * 74)
sizes, holes = drills['PTH 金属化孔']
mt = [t for t, d in sizes.items() if abs(d - 3.2004) < 1e-4]
mk = []
for t in mt:
    mk += holes.get(t, [])
P('  ⌀3.2004 孔数 = %d' % len(mk))
for p in sorted(mk, key=lambda q: (q[1], q[0])):
    P('      (%9.4f, %9.4f) mm   = (%8.1f, %8.1f) mil' % (p[0], p[1], p[0] * MM2MIL, p[1] * MM2MIL))
if len(mk) == 4:
    sx = sorted(set(round(p[0], 4) for p in mk))
    sy = sorted(set(round(p[1], 4) for p in mk))
    dx = sx[-1] - sx[0]
    dy = sy[-1] - sy[0]
    P('')
    P('  ▶ X 方向孔距 = %.4f mm = %.1f mil (%s)' % (dx, dx * MM2MIL, ' / '.join('%.4f' % v for v in sx)))
    P('  ▶ Y 方向孔距 = %.4f mm = %.1f mil (%s)' % (dy, dy * MM2MIL, ' / '.join('%.4f' % v for v in sy)))
    P('  ▶ 对角孔距   = %.4f mm = %.1f mil' % (math.hypot(dx, dy), math.hypot(dx, dy) * MM2MIL))
    P('  ▶ 孔心到板边（左/右）: %.4f / %.4f mm' % (sx[0] - x0, x1_ - sx[-1]))
    P('  ▶ 孔心到板边（下/上）: %.4f / %.4f mm' % (sy[0] - y0, y1_ - sy[-1]))

# ---------- 5) 铜层 / 铺铜 ----------
P('')
P('=' * 74)
P('五、铜层与铺铜')
P('=' * 74)
area_sum = {}
for layer, gname in ((1, 'Gerber_TopLayer.GTL'), (2, 'Gerber_BottomLayer.GBL')):
    txt = z.read(gname).decode('utf-8', 'replace')
    aps = load_ap(txt)
    fl, tr, ar, fills = parse(txt, want_fills=True)
    tag = '顶层 GTL' if layer == 1 else '底层 GBL'
    P('')
    P('  [%s]' % tag)
    P('    Flash 焊盘 %5d    走线 %5d 段    圆弧 %4d 段    G36/G37 填充区 %3d 块'
      % (len(fl), len(tr), len(ar), len(fills)))
    tot_a = 0.0
    for poly in fills:
        tot_a += poly_area(poly)
    area_sum[layer] = tot_a
    board_a = w_mm * h_mm
    P('    填充区总面积 = %.1f mm²   （占板面 %.1f%%；板面 %.1f mm²）' % (tot_a, tot_a / board_a * 100, board_a))
    if fills:
        allp = [p for f in fills for p in f]
        P('    填充区 bbox  x[%.2f,%.2f] y[%.2f,%.2f] mm'
          % (min(p[0] for p in allp), max(p[0] for p in allp),
             min(p[1] for p in allp), max(p[1] for p in allp)))
    # 走线宽度分布
    import collections
    d = collections.defaultdict(float)
    n = collections.defaultdict(int)
    for dd, ax, ay, bx, by in tr:
        if dd in aps:
            w, _ = ap_size(aps[dd])
            d[round(w, 4)] += math.hypot(bx - ax, by - ay)
            n[round(w, 4)] += 1
    P('    走线宽度分布（已排除填充区）:')
    P('       %-9s %-8s %8s %8s' % ('mm', 'mil', '段数', '总长mm'))
    for w in sorted(d, reverse=True):
        P('       %-9.4f %-8.1f %8d %8.1f' % (w, w / 0.0254, n[w], d[w]))
    big = [(dd, ax, ay, bx, by) for dd, ax, ay, bx, by in tr if dd in aps and ap_size(aps[dd])[0] >= 0.79]
    P('    最粗（≥0.79 mm）走线 %d 段，前 20 段端点:' % len(big))
    for dd, ax, ay, bx, by in big[:20]:
        w, _ = ap_size(aps[dd])
        P('       w=%.4f  (%7.2f,%7.2f) -> (%7.2f,%7.2f)' % (w, ax, ay, bx, by))

P('')
P('  顶层+底层填充区总面积 = %.1f mm²' % sum(area_sum.values()))

# ---------- 6) FlyingProbeTesting.json 交叉核对 ----------
P('')
P('=' * 74)
P('六、FlyingProbeTesting.json 交叉核对（元件清单/层/元件数）')
P('=' * 74)
try:
    import json as _json
    fp = _json.loads(z.read('FlyingProbeTesting.json').decode('utf-8', 'replace'))
    P('  顶层键: %s' % list(fp.keys()))
    comps = fp.get('components') or {}
    if isinstance(comps, dict):
        hdr = [str(v) for v in comps.get('fields', [])]
        body = comps.get('rows', [])
    else:
        hdr, body = [], []
    P('  components：表头 %s' % hdr)
    P('  components：数据行 %d 条' % len(body))
    if body:
        from collections import Counter
        li = hdr.index('LAYER') if 'LAYER' in hdr else 2
        cnt = Counter(str(r[li]) for r in body)
        P('  ▶ LAYER 分布: %s' % dict(cnt))
        bot = [r[1] for r in body if str(r[li]).upper() in ('B', 'BOTTOM', 'BOT')]
        P('  ▶ 底层元件: %s' % (', '.join(str(b) for b in bot) or '(无)'))
        xi = hdr.index('X_COORDINATE') if 'X_COORDINATE' in hdr else 3
        yi = hdr.index('Y_COORDINATE') if 'Y_COORDINATE' in hdr else 4
        P('  （坐标单位 mil → mm 抽查）')
        for r in body:
            if str(r[1]).upper() in ('U5', 'U6', 'U7', 'U8', 'LCD1', 'CN1', 'CN2', 'CN3', 'CN4', 'U9'):
                P('     %-6s %s layer=%s  (%s, %s) mil = (%.3f, %.3f) mm'
                  % (r[1], '', r[li], r[xi], r[yi], float(r[xi]) * 0.0254, float(r[yi]) * 0.0254))
    pins = fp.get('pins') or {}
    if isinstance(pins, dict):
        pf = [str(v) for v in pins.get('fields', [])]
        pr = pins.get('rows', [])
        P('  pins 表头 %s' % pf)
        P('  pins 行数 = %d' % len(pr))
        if pr:
            P('  pins 样例: %s' % (pr[0],))
    else:
        P('  pins 条目数 = %s' % (len(pins) if hasattr(pins, "__len__") else pins))
except Exception as e:
    P('  ⚠ 解析失败: %r' % (e,))

# ---------- 7) NPC 层文件统计 ----------
P('')
P('=' * 74)
P('七、钻进 / 板框一致性')
P('=' * 74)
sizes_p, holes_p = drills['PTH 金属化孔']
big = []
for t, dl in holes_p.items():
    if sizes_p.get(t, 0) >= 3.0:
        big += dl
P('  PTH 中 ⌀≥3 mm 的孔（安装孔）: %d 个' % len(big))
for p in sorted(big, key=lambda q: (q[1], q[0])):
    P('      (%8.3f, %8.3f) mm  = (%7.1f, %7.1f) mil' % (p[0], p[1], p[0] * MM2MIL, p[1] * MM2MIL))
sizes_n, holes_n = drills['NPTH 非金属孔']
for t, dl in holes_n.items():
    P('  NPTH ⌀%.4f mm 孔: %d 个' % (sizes_n.get(t, 0), len(dl)))
    for p in sorted(dl, key=lambda q: (q[1], q[0])):
        P('      (%8.3f, %8.3f) mm  = (%7.1f, %7.1f) mil' % (p[0], p[1], p[0] * MM2MIL, p[1] * MM2MIL))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
