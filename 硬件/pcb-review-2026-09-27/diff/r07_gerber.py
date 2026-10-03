# -*- coding: utf-8 -*-
"""r07_gerber.py —— Gerber / Excellon 层面对比：
  · 每个 zip 的条目清单与 CRC
  · 每个图层文件头部的 G04 注释（EasyEDA Pro 版本 + 时间戳）、G04 Copper Areas 计数、单位/格式
  · DRL 钻孔文件：刀具表(T#C#)、每刀孔数、总孔数、孔径汇总表
  · GTL / GBL 的 ADD 光圈列表（全量 + 差异）
  · GKO 板框：外框路径、包围盒(bbox)、面积、对象数、与 OLD 是否逐字节相同
"""
import zipfile, io, sys, os, re, json, collections, hashlib

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
ZOLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
ZNEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-27.zip'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def read_layer(z, name):
    for i in z.infolist():
        raw = i.filename.encode('cp437') if not i.flag_bits & 0x800 else None
        try:
            fn = i.filename
        except Exception:
            fn = None
        if fn == name:
            return z.read(i).decode('utf-8', 'replace')
    raise KeyError(name)


def names(z):
    out = []
    for i in z.infolist():
        try:
            out.append(i.filename)
        except Exception:
            out.append(repr(i.orig_filename))
    return out


zo, zn = zipfile.ZipFile(ZOLD), zipfile.ZipFile(ZNEW)

P('=' * 108)
P('一、zip 条目对比（名称 / 大小 / CRC32）')
P('=' * 108)
no, nn = names(zo), names(zn)
P('  %-42s %12s %12s %-10s %s' % ('条目', 'OLD size', 'NEW size', 'Δsize', 'CRC 相同?'))
cro = {i.filename: (i.file_size, i.CRC) for i in zo.infolist()}
crn = {i.filename: (i.file_size, i.CRC) for i in zn.infolist()}
for n in no + [x for x in nn if x not in no]:
    a, b = cro.get(n), crn.get(n)
    sa = a[0] if a else None
    sb = b[0] if b else None
    same = (a and b and a[1] == b[1])
    P('  %-42s %12s %12s %12s %s'
      % (n, sa if sa is not None else '-', sb if sb is not None else '-',
         (sb - sa) if (sa is not None and sb is not None) else '-',
         '相同' if same else '★不同'))

LAYERS = [n for n in no if n.startswith('Gerber_')]

P('')
P('=' * 108)
P('二、每层文件头部 G04 注释（EasyEDA Pro 版本 + 时间戳）、Copper Areas 计数、格式声明')
P('=' * 108)
HEADKEYS = {}


def headinfo(txt):
    d = {'ver': None, 'copper': None, 'fmt': None, 'unit': None, 'polarity': None,
         'g04': [], 'lines': 0, 'bytes': len(txt.encode('utf-8', 'replace'))}
    for line in txt.split('\n'):
        line = line.rstrip('\r')
        d['lines'] += 1
        if line.startswith('G04'):
            body = line[3:].strip()
            d['g04'].append(body)
            m = re.match(r'^EasyEDA Pro\s+(\S+?),\s*(\d+)\s*$', body)
            if m:
                d['ver'] = (m.group(1), m.group(2))
            m = re.match(r'^Copper Areas:\s*(\d+)', body)
            if m:
                d['copper'] = int(m.group(1))
        if line.startswith('%FSLA'):
            d['fmt'] = line.strip()
        if line.startswith('%MO'):
            d['unit'] = line.strip()
        if line.startswith('%LPD'):
            d['polarity'] = 'D'
    return d


infos = {}
for tag, z in (('OLD', zo), ('NEW', zn)):
    for n in LAYERS:
        try:
            txt = read_layer(z, n)
        except KeyError:
            continue
        infos[(tag, n)] = headinfo(txt)

P('  %-34s %-8s %-26s %-8s %-22s %s' % ('图层', '版本', 'EasyEDA Pro 时间戳(原始)', 'Copper', 'FS/MO', 'G04 头行'))
for n in LAYERS:
    for tag in ('OLD', 'NEW'):
        d = infos.get((tag, n))
        if not d:
            continue
        ver = d['ver'][0] if d['ver'] else '?'
        ts = d['ver'][1] if d['ver'] else '?'
        # EasyEDA 的注释里 <timestamp> 紧跟版本，形如 "EasyEDA Pro v3.2.186, ..." 或独立行
        extra = [g for g in d['g04'] if g and not g.startswith('EasyEDA Pro') and not g.startswith('Copper Areas')]
        P('  %-34s %-8s %-26s %-8s %-22s %s'
          % ('%s %s' % (n, tag), ver, ts, d['copper'], '%s | %s' % (d['fmt'], d['unit']), '; '.join(d['g04'])[:120]))
    P('')

P('  ---- 各层「原始 EasyEDA 时间戳」明细（含版本行所在行号） ----')
for tag, z in (('OLD', zo), ('NEW', zn)):
    P('  [%s]' % tag)
    for n in LAYERS:
        try:
            txt = read_layer(z, n)
        except KeyError:
            continue
        for ln, line in enumerate(txt.split('\n')[:25], 1):
            if 'EasyEDA' in line:
                P('     %-34s line%-4d %s' % (n, ln, line.rstrip()))

P('')
P('=' * 108)
P('三、Copper Areas 计数（各铜层）与新增/删除')
P('=' * 108)
P('  %-34s %8s %8s %8s' % ('图层', 'OLD', 'NEW', 'Δ'))
for n in LAYERS:
    a = infos.get(('OLD', n), {}).get('copper')
    b = infos.get(('NEW', n), {}).get('copper')
    if a is None and b is None:
        continue
    P('  %-34s %8s %8s %8s' % (n, a, b, (b - a) if (a is not None and b is not None) else '-'))

# ------------------------------------------------------------------ DRL
P('')
P('=' * 108)
P('四、钻孔文件 (Excellon) 对比')
P('=' * 108)


def parse_drl(txt):
    tools = {}
    holes = []
    cur = None
    unit = None
    fmt = None
    for line in txt.split('\n'):
        s = line.strip()
        if not s:
            continue
        if s.startswith(';'):
            continue
        m = re.match(r'^METRIC|^INCH', s)
        if m:
            unit = s
        if s.startswith('%'):
            fmt = s
        m = re.match(r'^T(\d+)C([\d.]+)', s)
        if m:
            tools[int(m.group(1))] = float(m.group(2))
            continue
        m = re.match(r'^T(\d+)$', s)
        if m:
            cur = int(m.group(1))
            continue
        m = re.match(r'^X(-?[\d.]+)Y(-?[\d.]+)', s)
        if m and cur is not None:
            holes.append((cur, float(m.group(1)), float(m.group(2))))
    cnt = collections.Counter(t for t, _, _ in holes)
    return {'tools': tools, 'count': cnt, 'total': len(holes), 'holes': holes, 'unit': unit, 'fmt': fmt}


DRLS = ['Drill_PTH_Through.DRL', 'Drill_PTH_Through_Via.DRL', 'Drill_NPTH_Through.DRL']
drl = {}
for tag, z in (('OLD', zo), ('NEW', zn)):
    for n in DRLS:
        drl[(tag, n)] = parse_drl(read_layer(z, n))

for n in DRLS:
    a, b = drl[('OLD', n)], drl[('NEW', n)]
    P('')
    P('  【%s】' % n)
    P('     单位/格式: OLD %s %s   NEW %s %s' % (a['unit'], a['fmt'], b['unit'], b['fmt']))
    P('     总孔数: OLD %d   NEW %d   Δ%+d' % (a['total'], b['total'], b['total'] - a['total']))
    P('     刀具表:')
    P('       %-6s %-12s %-8s %-8s %-8s %s' % ('T号', '直径(mm)', 'OLD孔数', 'NEW孔数', 'Δ', '备注'))
    for t in sorted(set(a['tools']) | set(b['tools'])):
        da, db = a['tools'].get(t), b['tools'].get(t)
        ca, cb = a['count'].get(t, 0), b['count'].get(t, 0)
        note = ''
        if da is None:
            note = '★仅 NEW 有'
        elif db is None:
            note = '★仅 OLD 有'
        elif abs(da - db) > 1e-9:
            note = '★直径不同'
        P('       T%-5s %-12s %-8d %-8d %+-8d %s' % (t, da if da is not None else db, ca, cb, cb - ca, note))
    # 按孔径汇总
    def bydia(d):
        m = collections.Counter()
        for t, c in d['count'].items():
            m[d['tools'].get(t)] += c
        return m
    ma, mb = bydia(a), bydia(b)
    P('     孔径汇总表:')
    P('       %-14s %8s %8s %8s' % ('孔径(mm)', 'OLD', 'NEW', 'Δ'))
    for d0 in sorted(set(ma) | set(mb), key=lambda x: (x is None, x)):
        P('       %-14s %8d %8d %+8d' % (d0, ma.get(d0, 0), mb.get(d0, 0), mb.get(d0, 0) - ma.get(d0, 0)))

P('')
P('  ▶ 三个 DRL 合计:')
to = sum(drl[('OLD', n)]['total'] for n in DRLS)
tn = sum(drl[('NEW', n)]['total'] for n in DRLS)
P('     OLD 总孔数 %d    NEW 总孔数 %d    Δ%+d' % (to, tn, tn - to))

# ------------------------------------------------------------------ ADD
P('')
P('=' * 108)
P('五、GTL / GBL 光圈 (%ADD) 列表对比')
P('=' * 108)


def apertures(txt):
    aps = {}
    order = []
    for line in txt.split('\n'):
        line = line.rstrip('\r')
        m = re.match(r'^%ADD(\d+)([A-Za-z_$][\w$.]*),?(.*?)\*%?\s*$', line)
        if m:
            d = int(m.group(1))
            aps[d] = '%s,%s' % (m.group(2), m.group(3).rstrip('*').rstrip('%'))
            order.append(d)
    return aps, order


for n in ('Gerber_TopLayer.GTL', 'Gerber_BottomLayer.GBL'):
    ao, oo = apertures(read_layer(zo, n))
    an, on = apertures(read_layer(zn, n))
    P('')
    P('  【%s】光圈数: OLD %d   NEW %d' % (n, len(ao), len(an)))
    P('    %-6s %-34s %-34s %s' % ('D码', 'OLD 定义', 'NEW 定义', '差异'))
    for d in sorted(set(ao) | set(an)):
        x, y = ao.get(d), an.get(d)
        if x == y:
            continue
        P('    %-6s %-34s %-34s %s' % ('D%d' % d, x or '(无)', y or '(无)',
                                       '仅 OLD' if y is None else ('仅 NEW' if x is None else '★不同')))
    P('    完整 ADD 列表 OLD: %s' % '; '.join('D%d=%s' % (d, ao[d]) for d in oo))
    P('    完整 ADD 列表 NEW: %s' % '; '.join('D%d=%s' % (d, an[d]) for d in on))
    # D 码使用次数
    def used(txt):
        c = collections.Counter()
        for line in txt.split('\n'):
            for m in re.finditer(r'D(\d+)\*', line):
                c[int(m.group(1))] += 1
        return c
    uo, un = used(read_layer(zo, n)), used(read_layer(zn, n))
    P('    D 码调用次数（含 D01/D02/D03 与光圈选择）:')
    P('      %-6s %-32s %8s %8s %8s' % ('D码', '定义', 'OLD', 'NEW', 'Δ'))
    for d in sorted(set(list(ao) + list(an) + [1, 2, 3])):
        if d in (1, 2, 3):
            continue
        a, b = uo.get(d, 0), un.get(d, 0)
        P('      %-6s %-32s %8d %8d %+8d%s' % ('D%d' % d, (ao.get(d) or an.get(d))[:32], a, b, b - a, '  ★' if a != b else ''))

# ------------------------------------------------------------------ GKO
P('')
P('=' * 108)
P('六、板框 Gerber_BoardOutlineLayer.GKO')
P('=' * 108)


def gko(txt):
    coords = []
    fmt = None
    unit = None
    obj = collections.Counter()
    g04 = []
    for line in txt.split('\n'):
        line = line.rstrip('\r').strip()
        if not line:
            continue
        if line.startswith('G04'):
            g04.append(line)
        if line.startswith('%FSLA'):
            fmt = line.strip()
        if line.startswith('%MO'):
            unit = line.strip()
        m = re.match(r'^(?:G0[123])?X(-?\d+)Y(-?\d+)D0([123])\*', line)
        if m:
            coords.append((int(m.group(1)), int(m.group(2)), int(m.group(3))))
            obj['D0%s' % m.group(3)] += 1
        elif re.match(r'^D0([123])\*', line):
            obj[line[:4]] += 1
          # 单位换算：EasyEDA 导出 GKO 通常 %MOMM% 且 FSLAX46Y46（4.6 格式）
        if line.startswith('G54D') or line.startswith('D1'):
            pass
    div = 1e6 if (fmt and 'X46' in fmt) else 1e4
    if unit and 'INCH' in unit:
        mm = [(x * 25.4 / div, y * 25.4 / div) for x, y, _ in coords]
    else:
        mm = [(x / div, y / div) for x, y, _ in coords]
    bb = (min(p[0] for p in mm), min(p[1] for p in mm), max(p[0] for p in mm), max(p[1] for p in mm)) if mm else None
    return {'fmt': fmt, 'unit': unit, 'div': div, 'n': len(coords), 'obj': dict(obj),
            'bb': bb, 'mm': mm, 'txt': txt, 'g04': g04}


go = gko(read_layer(zo, 'Gerber_BoardOutlineLayer.GKO'))
gn = gko(read_layer(zn, 'Gerber_BoardOutlineLayer.GKO'))
P('  文件字节数: OLD %d   NEW %d' % (len(go['txt'].encode('utf-8', 'replace')), len(gn['txt'].encode('utf-8', 'replace'))))
P('  逐字节相同: %s' % ('是' if go['txt'] == gn['txt'] else '★否'))
P('  SHA1: OLD %s' % hashlib.sha1(go['txt'].encode('utf-8', 'replace')).hexdigest())
P('        NEW %s' % hashlib.sha1(gn['txt'].encode('utf-8', 'replace')).hexdigest())
P('  格式/单位: OLD %s %s   NEW %s %s' % (go['fmt'], go['unit'], gn['fmt'], gn['unit']))
P('  G04 头: OLD %s' % ' | '.join(go['g04']))
P('          NEW %s' % ' | '.join(gn['g04']))
P('  坐标点数: OLD %d   NEW %d' % (go['n'], gn['n']))
P('  对象统计: OLD %s   NEW %s' % (go['obj'], gn['obj']))
for tag, g in (('OLD', go), ('NEW', gn)):
    bb = g['bb']
    if bb:
        P('  %s 包围盒 (mm): X %.4f ~ %.4f  (宽 %.4f)   Y %.4f ~ %.4f  (高 %.4f)   面积 %.4f mm²'
          % (tag, bb[0], bb[2], bb[2] - bb[0], bb[1], bb[3], bb[3] - bb[1],
             (bb[2] - bb[0]) * (bb[3] - bb[1])))
if go['bb'] and gn['bb']:
    a, b = go['bb'], gn['bb']
    P('  Δ包围盒 (NEW-OLD) mm: Xmin %+.4f  Ymin %+.4f  Xmax %+.4f  Ymax %+.4f   宽 %+.4f  高 %+.4f'
      % (b[0] - a[0], b[1] - a[1], b[2] - a[2], b[3] - a[3], (b[2] - b[0]) - (a[2] - a[0]), (b[3] - b[1]) - (a[3] - a[1])))
P('')
P('  OLD 原始坐标序列 (前 60): %s' % go['mm'][:60])
P('  NEW 原始坐标序列 (前 60): %s' % gn['mm'][:60])
P('')
P('  ---- GKO 原始文本 ----')
P('  [OLD]')
for l in go['txt'].split('\n'):
    P('    ' + l.rstrip())
P('  [NEW]')
for l in gn['txt'].split('\n'):
    P('    ' + l.rstrip())

with open(os.path.join(HERE, 'r07_gerber.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r07_gerber.txt')
