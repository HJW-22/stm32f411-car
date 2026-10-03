# -*- coding: utf-8 -*-
"""_geo6_cmp.py —— 旧(13:08 版) vs 新(18:55 定稿) 对比。

注意：旧基线保存在以下**未被覆盖**的文件里（脚本本身不写自己的 .txt，旧输出是外部重定向留下的）：
    tools/_drill.txt        (13:16, 旧板框/钻孔/阻焊)
    tools/_geo5.txt         (13:17, 旧走线宽度分布)
    tools/_geo.json.old13.txt (13:17, 旧焊盘/走线/填充区全量)
新结果来自本轮重跑：tools/_geo6_board.txt / _geo5.new.txt / _geo.json

产出 tools/_geo6_cmp.txt
"""
import io, sys, os, re, json, math, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_cmp.txt')

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def rd(p):
    p = os.path.join(HERE, p)
    return open(p, encoding='utf-8', errors='replace').read() if os.path.exists(p) else ''


def poly_area(poly):
    a = 0.0
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        a += x1 * y2 - x2 * y1
    return abs(a) / 2.0


OLD = json.load(open(os.path.join(HERE, '_geo.json.old13.txt'), encoding='utf-8'))
NEW = json.load(open(os.path.join(HERE, '_geo.json'), encoding='utf-8'))

P('=' * 100)
P('零、_geo.json 全量几何对比（旧 13:17 / 新 18:55）')
P('=' * 100)
P('  %-16s %12s %12s %12s' % ('项', '旧(13:08)', '新(18:55)', '变化'))
P('  ' + '-' * 60)
for key in ('pads', 'traces', 'arcs'):
    P('  %-16s %12d %12d %+12d' % (key, len(OLD.get(key, [])), len(NEW.get(key, [])),
                                   len(NEW.get(key, [])) - len(OLD.get(key, []))))
for key in ('pads', 'traces'):
    for lay, tag in ((1, '顶层'), (2, '底层')):
        a = sum(1 for x in OLD.get(key, []) if x.get('layer') == lay)
        b = sum(1 for x in NEW.get(key, []) if x.get('layer') == lay)
        P('  %-16s %12d %12d %+12d' % ('%s(%s)' % (key, tag), a, b, b - a))

# 走线总长
for tag, G in (('旧', OLD), ('新', NEW)):
    for lay, ltag in ((1, '顶层'), (2, '底层')):
        L = sum(math.hypot(t['x2'] - t['x1'], t['y2'] - t['y1'])
                for t in G['traces'] if t['layer'] == lay)
        P('  %s 走线总长(%s) = %.1f mm' % (tag, ltag, L))

# 填充区
P('')
P('  %-22s %10s %14s %10s %14s' % ('填充区', '旧块数', '旧面积mm²', '新块数', '新面积mm²'))
P('  ' + '-' * 76)
for lay, ltag in ((1, '顶层 GTL'), (2, '底层 GBL')):
    of = OLD.get('fills', {}).get(str(lay), [])
    nf = NEW.get('fills', {}).get(str(lay), [])
    P('  %-22s %10d %14.1f %10d %14.1f'
      % (ltag, len(of), sum(poly_area(p) for p in of), len(nf), sum(poly_area(p) for p in nf)))

P('')
P('=' * 100)
P('一、钻孔数量对比（旧 = _drill.txt 13:16；新 = _geo6_board.txt）')
P('=' * 100)
P('  【旧】')
for l in rd('_drill.txt').split('\n'):
    if re.search(r'孔总数|坐标范围|###', l):
        P('    %s' % l.rstrip())
P('  【新】')
for l in rd('_geo6_board.txt').split('\n'):
    if re.search(r'孔总数|条数|钻孔表|\[PTH|\[VIA|\[NPTH', l):
        P('    %s' % l.rstrip())

P('')
P('=' * 100)
P('二、板框对比')
P('=' * 100)
P('  【旧 _drill.txt】')
sec = rd('_drill.txt').split('二、板框')[-1].split('三、阻焊')[0]
for l in sec.split('\n'):
    if l.strip() and 'G04' not in l and not l.strip().startswith('%'):
        P('    %s' % l.rstrip())
P('  【新 _geo6_board.txt】')
sec = rd('_geo6_board.txt').split('二、板框')[-1].split('三、钻孔表')[0]
for l in sec.split('\n'):
    if l.strip():
        P('    %s' % l.rstrip())

P('')
P('=' * 100)
P('三、走线宽度分布对比（旧 _geo5.txt / 新 _geo5.new.txt）')
P('=' * 100)
P('  【旧】')
for l in rd('_geo5.txt').split('=== 走线宽度分布')[1].split('=== 最粗')[0].split('\n'):
    if l.strip():
        P('    %s' % l.rstrip())
P('  【新】')
_r2 = rd('_geo6_run.txt')
_new5 = _r2.split('### RUN _geo5.py')[1].split('### RUN _geo6_board.py')[0]
for l in _new5.split('=== 走线宽度分布')[1].split('=== 最粗')[0].split('\n'):
    if l.strip():
        P('    %s' % l.rstrip())

P('')
P('=' * 100)
P('四、_final2 的关键结论（旧 13:18 备份 vs 新）')
P('=' * 100)
def pick(txt):
    return [l.rstrip() for l in txt.split('\n')
            if re.search(r'落在铺铜内部的走线|完全落在盒内的走线|填充区#|检查盒|\[层', l)]
P('  【旧】')
for l in pick(rd('_final2.txt.old13.txt')):
    P('    %s' % l)
P('  【新】')
for l in pick(rd('_final2.txt')):
    P('    %s' % l)

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
