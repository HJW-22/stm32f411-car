# -*- coding: utf-8 -*-
"""r08_fix.py —— 修正与补充：
  A. GKO 板框：按 %FSLAX45Y45（4 整数 + 5 小数，div=1e5）重算 bbox / 面积 / 逐段坐标对比
  B. GTL/GBL 光圈：按**几何定义**（而非 D 码序号）比较集合与调用次数
  C. PickAndPlace xlsx 逐行 diff
  D. 位号全表（含器件名 / 封装 / 坐标 / 旋转 / 层），标注 U9、U10、H2、H3、SCREW*、测试点类位号
  E. PCB 内 STRING（丝印文字）/ DIMENSION（尺寸标注）/ POLY（多边形）明细
"""
import zipfile, io, sys, os, re, json, collections
import openpyxl

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
ZOLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
ZNEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-27.zip'
OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'
PO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'
PN = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_27.xlsx'
MIL = 0.0254

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def zread(path, name):
    z = zipfile.ZipFile(path)
    return z.read(name).decode('utf-8', 'replace')


# ===================================================================== A
P('=' * 108)
P('A. 板框 GKO 几何（%FSLAX45Y45 → 4 整数 + 5 小数，除 1e5；%MOMM）')
P('=' * 108)


def gko_parse(txt):
    div = 1e5
    segs = []
    cur = None
    for line in txt.split('\n'):
        s = line.strip()
        m = re.match(r'^G0([123])X(-?\d+)Y(-?\d+)(?:I(-?\d+)J(-?\d+))?D0([123])\*$', s)
        if not m:
            continue
        g, x, y, i, j, d = m.group(1), int(m.group(2)), int(m.group(3)), m.group(4), m.group(5), int(m.group(6))
        pt = (x / div, y / div)
        if d == 2:
            cur = {'start': pt, 'items': []}
            segs.append(cur)
        elif d == 1 and cur is not None:
            it = {'to': pt, 'g': g}
            if i is not None:
                it['center'] = ((x - int(i)) / div, (y - int(j)) / div)
            cur['items'].append(it)
    return segs


def poly_area(pts):
    a = 0.0
    for k in range(len(pts)):
        x1, y1 = pts[k]
        x2, y2 = pts[(k + 1) % len(pts)]
        a += x1 * y2 - x2 * y1
    return abs(a) / 2


for tag, zp in (('OLD', ZOLD), ('NEW', ZNEW)):
    txt = zread(zp, 'Gerber_BoardOutlineLayer.GKO')
    segs = gko_parse(txt)
    P('  【%s】轮廓段数(D02 起笔) = %d' % (tag, len(segs)))
    allp = []
    for k, sg in enumerate(segs, 1):
        chain = [sg['start']] + [it['to'] for it in sg['items']]
        allp += chain
        P('    段%d: 起点 (%.5f, %.5f)  段类型 %s  终点 (%.5f, %.5f)'
          % (k, sg['start'][0], sg['start'][1],
             ','.join(it['g'] for it in sg['items']), chain[-1][0], chain[-1][1]))
        for it in sg['items']:
            extra = ''
            if 'center' in it:
                cx, cy = it['center']
                r0 = ((chain[0][0] - cx) ** 2 + (chain[0][1] - cy) ** 2) ** 0.5
                r1 = ((it['to'][0] - cx) ** 2 + (it['to'][1] - cy) ** 2) ** 0.5
                extra = ' 弧心(%.5f,%.5f) R起=%.5f R终=%.5f' % (cx, cy, r0, r1)
            P('        → %s (%.5f, %.5f)%s' % (it['g'], it['to'][0], it['to'][1], extra))
    xs = [p[0] for p in allp]
    ys = [p[1] for p in allp]
    P('    bbox: X %.5f ~ %.5f (宽 %.5f)   Y %.5f ~ %.5f (高 %.5f)'
      % (min(xs), max(xs), max(xs) - min(xs), min(ys), max(ys), max(ys) - min(ys)))
    if len(segs) == 1:
        P('    单闭合轮廓折线面积 ≈ %.5f mm²（按直线近似，未计圆弧凸出）' % poly_area([sg['start']] + [it['to'] for it in segs[0]['items']]))
    P('')

# 关键顶点对比
P('  关键尺寸对比（单位 mm）:')
P('    %-26s %14s %14s %10s' % ('项目', 'OLD', 'NEW', 'Δ'))
o_txt = zread(ZOLD, 'Gerber_BoardOutlineLayer.GKO')
n_txt = zread(ZNEW, 'Gerber_BoardOutlineLayer.GKO')
so, sn = gko_parse(o_txt), gko_parse(n_txt)
opo = [so[0]['start']] + [it['to'] for it in so[0]['items']]
npo = [sn[0]['start']] + [it['to'] for it in sn[0]['items']]
ox = [p[0] for p in opo] + [p[0] for sg in so for p in [sg['start']] + [it['to'] for it in sg['items']]]
oy = [p[1] for p in opo] + [p[1] for sg in so for p in [sg['start']] + [it['to'] for it in sg['items']]]
nx = [p[0] for p in npo]
ny = [p[1] for p in npo]
for label, a, b in (('X 最小(左侧凸块最左)', min(ox), min(nx)),
                    ('X 最大', max(ox), max(nx)),
                    ('Y 最小(板下沿)', min(oy), min(ny)),
                    ('Y 最大(板上沿)', max(oy), max(ny)),
                    ('板宽 (Xmax-Xmin)', max(ox) - min(ox), max(nx) - min(nx)),
                    ('板高 (Ymax-Ymin)', max(oy) - min(oy), max(ny) - min(ny))):
    P('    %-26s %14.5f %14.5f %+10.5f' % (label, a, b, b - a))

# ===================================================================== B
P('')
P('=' * 108)
P('B. GTL / GBL 光圈按「几何定义」比较（消除 D 码重编号影响）')
P('=' * 108)


def ap_geom(txt):
    aps = {}
    for line in txt.split('\n'):
        m = re.match(r'^%ADD(\d+)([A-Za-z_$][\w$.]*),?(.*?)\*%?\s*$', line)
        if m:
            aps[int(m.group(1))] = '%s,%s' % (m.group(2), m.group(3).rstrip('*').rstrip('%'))
    use = collections.Counter()
    cur = None
    for line in txt.split('\n'):
        for m in re.finditer(r'D(\d+)\*', line):
            d = int(m.group(1))
            if d >= 10:
                cur = d
        for m in re.finditer(r'D0([123])\*', line):
            if cur is not None:
                use[cur] += 1
    geo = collections.Counter()
    for d, g in aps.items():
        geo[g] += use.get(d, 0)
    return aps, use, geo


for n in ('Gerber_TopLayer.GTL', 'Gerber_BottomLayer.GBL'):
    ao, uo, go = ap_geom(zread(ZOLD, n))
    an, un, gn = ap_geom(zread(ZNEW, n))
    ao_set, an_set = set(ao.values()), set(an.values())
    P('')
    P('  【%s】唯一几何形状数: OLD %d   NEW %d' % (n, len(ao_set), len(an_set)))
    P('    仅 OLD 有的形状 (%d): %s' % (len(ao_set - an_set), ', '.join(sorted(ao_set - an_set)) or '（无）'))
    P('    仅 NEW 有的形状 (%d): %s' % (len(an_set - ao_set), ', '.join(sorted(an_set - ao_set)) or '（无）'))
    P('')
    P('    按几何形状的「绘制调用次数」对比（只列次数不同者）:')
    P('      %-30s %8s %8s %6s' % ('形状', 'OLD', 'NEW', 'Δ'))
    ch = 0
    for g in sorted(ao_set | an_set):
        a, b = go.get(g, 0), gn.get(g, 0)
        if a != b:
            ch += 1
            P('      %-30s %8d %8d %+6d' % (g, a, b, b - a))
    P('      共 %d 种形状调用次数不同' % ch)
    P('    完整几何形状集合 OLD (按调用次数降序): %s'
      % '; '.join('%s×%d' % (g, c) for g, c in sorted(go.items(), key=lambda t: -t[1])))
    P('    完整几何形状集合 NEW (按调用次数降序): %s'
      % '; '.join('%s×%d' % (g, c) for g, c in sorted(gn.items(), key=lambda t: -t[1])))

# ===================================================================== C
P('')
P('=' * 108)
P('C. PickAndPlace xlsx 逐行 diff')
P('=' * 108)
HDR = ['Designator', 'Device', 'Footprint', 'Mid X', 'Mid Y', 'Ref X', 'Ref Y', 'Pad X', 'Pad Y',
       'Pins', 'Layer', 'Rotation', 'SMD', 'Comment', 'Name']


def read_pnp(p):
    wb = openpyxl.load_workbook(p, data_only=True)
    ws = wb.worksheets[0]
    rows = list(ws.iter_rows(values_only=True))
    hdr = [str(c).strip() if c is not None else '' for c in rows[0]]
    out = collections.OrderedDict()
    for r in rows[1:]:
        if not r or r[0] is None:
            continue
        out[str(r[0])] = {hdr[i]: (r[i] if i < len(r) else None) for i in range(len(hdr))}
    return hdr, out


ho, po = read_pnp(PO)
hn, pn = read_pnp(PN)
P('  表头: OLD %s' % ' | '.join(ho))
P('      NEW %s' % ' | '.join(hn))
P('  位号数: OLD %d   NEW %d' % (len(po), len(pn)))
P('  新增: %s' % (', '.join(sorted(set(pn) - set(po))) or '（无）'))
P('  删除: %s' % (', '.join(sorted(set(po) - set(pn))) or '（无）'))
P('')
P('  逐位号字段 diff（仅列差异）:')
P('    %-8s %-12s %-26s %-26s' % ('位号', '字段', 'OLD', 'NEW'))
diffn = 0
for d in sorted(set(po) & set(pn)):
    a, b = po[d], pn[d]
    for k in HDR:
        if k not in a and k not in b:
            continue
        va, vb = a.get(k), b.get(k)
        if va != vb:
            diffn += 1
            P('    %-8s %-12s %-26s %-26s' % (d, k, va, vb))
P('    共 %d 处字段差异' % diffn)
P('')
P('  新增位号详情:')
for d in sorted(set(pn) - set(po)):
    P('    %-8s %s' % (d, {k: pn[d].get(k) for k in HDR}))

# ===================================================================== D
P('')
P('=' * 108)
P('D. 位号全表（OLD → NEW）：器件 / 封装 / 锚点坐标 / 旋转 / 层')
P('=' * 108)
old = json.load(open(os.path.join(HERE, 'old.json'), encoding='utf-8'))
new = json.load(open(os.path.join(HERE, 'new.json'), encoding='utf-8'))


def idx(d):
    abp = d['attrs_by_parent']
    o = {}
    for cid, c in d['components'].items():
        a = abp.get(cid, {})
        des = a.get('Designator')
        if not des:
            continue
        o[des] = {'cid': cid, 'x': c['x'], 'y': c['y'], 'angle': c['angle'], 'layerId': c['layerId'],
                  'fp': d['footprints'].get(a.get('Footprint', ''), {}).get('name'),
                  'dev': d['devices'].get(a.get('Device', ''), {}).get('title'),
                  'npads': d['footprints'].get(a.get('Footprint', ''), {}).get('npads'),
                  'lcsc': d['devices'].get(a.get('Device', ''), {}).get('lcsc'),
                  'value': a.get('Value')}
    return o


io_, in_ = idx(old), idx(new)
P('  %-8s %-30s %-34s %-8s %11s %11s %6s %5s %11s %11s %6s %5s'
  % ('位号', '器件(Device title)', '封装', '焊盘', 'OLD X mm', 'OLD Y mm', 'OLD角', '层',
     'NEW X mm', 'NEW Y mm', 'NEW角', '层'))
P('  ' + '-' * 190)
for des in sorted(set(io_) | set(in_)):
    a, b = io_.get(des), in_.get(des)
    r = b or a
    P('  %-8s %-30s %-34s %-8s %11s %11s %6s %5s %11s %11s %6s %5s%s'
      % (des, str(r['dev'])[:30], str(r['fp'])[:34], r['npads'],
         '%.4f' % (a['x'] * MIL) if a else '-', '%.4f' % (a['y'] * MIL) if a else '-',
         a['angle'] if a else '-', a['layerId'] if a else '-',
         '%.4f' % (b['x'] * MIL) if b else '-', '%.4f' % (b['y'] * MIL) if b else '-',
         b['angle'] if b else '-', b['layerId'] if b else '-',
         '   ← 仅 NEW' if not a else ('   ← 仅 OLD' if not b else '')))
P('')
P('  ▶ 关注位号:')
for k in ('U5', 'U6', 'U7', 'U8', 'U9', 'U10', 'H1', 'H2', 'H3', 'SCREW1', 'SCREW2', 'SCREW3',
          'SCREW4', 'SCREW5', 'SCREW6', 'LCD1', 'R_JUMP1', 'BUZZER1'):
    a, b = io_.get(k), in_.get(k)
    if not a and not b:
        continue
    P('    %-8s 器件=%-28s 封装=%-30s 焊盘=%s' % (k, str((b or a)['dev'])[:28], str((b or a)['fp'])[:30], (b or a)['npads']))
    P('             OLD x=%.4f y=%.4f ang=%s layer=%s' % (a['x'] * MIL, a['y'] * MIL, a['angle'], a['layerId']) if a else '             OLD 无')
    P('             NEW x=%.4f y=%.4f ang=%s layer=%s' % (b['x'] * MIL, b['y'] * MIL, b['angle'], b['layerId']) if b else '             NEW 无')

# ===================================================================== E
P('')
P('=' * 108)
P('E. PCB 内 STRING（丝印/文字）/ DIMENSION / POLY / RULE_SELECTOR 明细')
P('=' * 108)


def pcb_recs(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    lines = z.read(name).decode('utf-8', 'replace').split('\n')
    out = collections.defaultdict(list)
    inpcb = False
    for l in lines:
        s = l.strip()
        if s.startswith('{"type":"DOCHEAD"'):
            try:
                d = json.loads(s.split('||', 1)[1].rstrip('|')) if '||' in s else {}
            except Exception:
                d = {}
            inpcb = (d.get('docType') == 'PCB')
            continue
        if not inpcb or not s.startswith('{"type":"'):
            continue
        t = s[9:s.find('"', 9)]
        i = s.find('||{')
        try:
            pay = json.loads(s[i + 2:].rstrip('|')) if i >= 0 else None
        except Exception:
            pay = None
        out[t].append(pay)
    return out


ro_, rn_ = pcb_recs(OLD), pcb_recs(NEW)
for t in ('STRING', 'DIMENSION', 'POLY'):
    P('')
    P('  【%s】OLD %d 条   NEW %d 条' % (t, len(ro_[t]), len(rn_[t])))


def skey(p):
    if t == 'STRING':
        return (p.get('layerId'), str(p.get('text'))[:40] if p.get('text') else '', round(p.get('x', 0) or 0, 3), round(p.get('y', 0) or 0, 3))
    return json.dumps(p, sort_keys=True, default=str)[:200]


co_ = collections.Counter(skey(p) for p in ro_[t] if isinstance(p, dict))
cn_ = collections.Counter(skey(p) for p in rn_[t] if isinstance(p, dict))
for k, c in (co_ - cn_).items():
    P('     [- OLD 独有 ×%d] %s' % (c, k))
for k, c in (cn_ - co_).items():
    P('     [+ NEW 独有 ×%d] %s' % (c, k))

P('')
P('  【STRING 全部内容】')
for tag, r in (('OLD', ro_), ('NEW', rn_)):
    P('   [%s] %d 条:' % (tag, len(r['STRING'])))
    for p in r['STRING']:
        if not isinstance(p, dict):
            continue
        P('     layer=%-3s x=%-9s y=%-9s fs=%-7s ang=%-6s text=%r'
          % (p.get('layerId'), p.get('x'), p.get('y'), p.get('fontSize'), p.get('angle'), p.get('text')))

P('')
P('  【DIMENSION 全部内容（前 3 个 + 计数）】')
for tag, r in (('OLD', ro_), ('NEW', rn_)):
    P('   [%s] %d 条' % (tag, len(r['DIMENSION'])))
    for p in r['DIMENSION'][:3]:
        P('     %s' % json.dumps(p, ensure_ascii=False, default=str)[:400])

P('')
P('  【POLY 全部内容】')
for tag, r in (('OLD', ro_), ('NEW', rn_)):
    P('   [%s] %d 条:' % (tag, len(r['POLY'])))
    for p in r['POLY']:
        if not isinstance(p, dict):
            continue
        path = p.get('path')
        P('     layer=%-3s net=%-10s len(path)=%-5s path=%s'
          % (p.get('layerId'), p.get('netName'), len(path) if path else 0,
             json.dumps(path, default=str)[:300]))

with open(os.path.join(HERE, 'r08_fix.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r08_fix.txt')
