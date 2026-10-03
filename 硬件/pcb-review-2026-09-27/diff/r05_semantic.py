# -*- coding: utf-8 -*-
"""r05_semantic.py —— 剔除「易变内部字段」后的语义级 diff：
  · DOCHEAD: 忽略 updateTime / version / client（每次保存都变）
  · POURED : 只保留 fill/path/strokeWidth（内部 fill id 每次重算都变）
  · ELE_PLACEHOLDER: 去掉 max（内部计数器）
再对 VIA 做过孔几何配准（区分「移动」与「删除/新增」），对 LINE（走线）按网络统计增删。
"""
import zipfile, io, sys, os, json, re, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'
MIL = 0.0254

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def load(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    raw = z.read(name).decode('utf-8', 'replace')
    recs = []
    cur = {}
    for ln, line in enumerate(raw.split('\n'), 1):
        s = line.strip()
        if not s:
            continue
        if s.endswith('|'):
            s = s[:-1]
        a, _, b = s.partition('||')
        b = b.rstrip('|')
        try:
            to = json.loads(a)
        except Exception:
            continue
        try:
            d = json.loads(b) if b else None
        except Exception:
            d = b
        t = to.get('type')
        if t == 'DOCHEAD':
            cur = {'uuid': (d or {}).get('uuid'), 'dt': (d or {}).get('docType'),
                   'title': (d or {}).get('title')}
        recs.append({'ln': ln, 'doc': cur.get('uuid'), 'dt': cur.get('dt'), 'type': t,
                     'id': to.get('id'), 'pay': d})
    return recs


VOLATILE = {'updateTime', 'version', 'client'}


def strip(p, t):
    if p is None:
        return None
    if t == 'DOCHEAD' and isinstance(p, dict):
        return {k: v for k, v in p.items() if k not in VOLATILE}
    if t == 'POURED' and isinstance(p, dict):
        out = {}
        for k, v in p.items():
            if k == 'pourFill' and isinstance(v, list):
                out[k] = [{kk: vv for kk, vv in it.items() if kk != 'id'} for it in v]
            else:
                out[k] = v
        return out
    if t == 'ELE_PLACEHOLDER' and isinstance(p, dict):
        return {k: v for k, v in p.items() if k != 'max'}
    return p


def canon(p):
    return json.dumps(p, ensure_ascii=False, sort_keys=True, default=str)


ro, rn = load(OLD), load(NEW)
io_, in_ = collections.defaultdict(list), collections.defaultdict(list)
for r in ro:
    io_[(r['doc'], r['type'], str(r['id']))].append(r)
for r in rn:
    in_[(r['doc'], r['type'], str(r['id']))].append(r)

added, removed, changed = [], [], []
for k in set(io_) | set(in_):
    a, b = io_.get(k), in_.get(k)
    if a and not b:
        removed.append((k, a))
    elif b and not a:
        added.append((k, b))
    else:
        ca = [canon(strip(x['pay'], k[1])) for x in a]
        cb = [canon(strip(x['pay'], k[1])) for x in b]
        if ca != cb:
            changed.append((k, a, b, ca, cb))

P('=' * 108)
P('语义级 diff（剔除 updateTime/version/client、POURED.fill.id、ELE_PLACEHOLDER.max）')
P('=' * 108)
P('  新增 %d   删除 %d   修改 %d' % (len(added), len(removed), len(changed)))
P('')
P('  按 docType × type:')
agg = collections.Counter()
for k, v in added:
    agg[(v[0]['dt'], k[1], '+')] += 1
for k, v in removed:
    agg[(v[0]['dt'], k[1], '-')] += 1
for k, a, b, ca, cb in changed:
    agg[(a[0]['dt'], k[1], '~')] += 1
P('  %-14s %-20s %6s %6s %6s' % ('docType', 'type', '+', '-', '~'))
for d, t in sorted(set((x, y) for x, y, _ in agg)):
    P('  %-14s %-20s %6d %6d %6d' % (d, t, agg[(d, t, '+')], agg[(d, t, '-')], agg[(d, t, '~')]))

P('')
P('  非 PCB 文档的语义级变化（除 DOCHEAD）：')
for k, v in sorted(added, key=lambda t: str(t[1][0]['dt'])):
    if v[0]['dt'] == 'PCB' or k[1] == 'DOCHEAD':
        continue
    P('   [+ %-11s %-14s] doc=%s id=%s pay=%s' % (v[0]['dt'], k[1], k[0], k[2], canon(v[0]['pay'])[:200]))
for k, v in sorted(removed, key=lambda t: str(t[1][0]['dt'])):
    if v[0]['dt'] == 'PCB' or k[1] == 'DOCHEAD':
        continue
    P('   [- %-11s %-14s] doc=%s id=%s pay=%s' % (v[0]['dt'], k[1], k[0], k[2], canon(v[0]['pay'])[:200]))
for k, a, b, ca, cb in sorted(changed, key=lambda t: str(t[1][0]['dt'])):
    if a[0]['dt'] == 'PCB' or k[1] == 'DOCHEAD':
        continue
    P('   [~ %-11s %-14s] doc=%s id=%s' % (a[0]['dt'], k[1], k[0], k[2]))
    P('        OLD %s' % ca[0][:300])
    P('        NEW %s' % cb[0][:300])

# =====================================================================
# VIA 几何配准
# =====================================================================
def vias(recs):
    out = []
    for r in recs:
        if r['dt'] != 'PCB' or r['type'] != 'VIA' or not isinstance(r['pay'], dict):
            continue
        p = r['pay']
        out.append({'id': r['id'], 'x': p.get('centerX'), 'y': p.get('centerY'),
                    'hole': p.get('holeDiameter'), 'dia': p.get('viaDiameter'),
                    'net': p.get('netName') or '', 'type': p.get('viaType'),
                    'pay': p})
    return out


vo, vn = vias(ro), vias(rn)
P('')
P('=' * 108)
P('过孔几何配准（先按 (net,x,y) 精确配，再按同网络最近邻 ≤1mil 配为「移动」）')
P('=' * 108)
P('  OLD VIA %d    NEW VIA %d    Δ%+d' % (len(vo), len(vn), len(vn) - len(vo)))
used_o, used_n = set(), set()
key_o = collections.defaultdict(list)
key_n = collections.defaultdict(list)
for n, v in enumerate(vo):
    key_o[(v['net'], round(v['x'], 4), round(v['y'], 4))].append(n)
for n, v in enumerate(vn):
    key_n[(v['net'], round(v['x'], 4), round(v['y'], 4))].append(n)
same = 0
for k in key_o:
    if k in key_n:
        m = min(len(key_o[k]), len(key_n[k]))
        for i in range(m):
            used_o.add(key_o[k][i])
            used_n.add(key_n[k][i])
        same += m
P('  位置+网络完全相同的过孔 %d 个' % same)

moved = []
rem_o = [n for n in range(len(vo)) if n not in used_o]
rem_n = [n for n in range(len(vn)) if n not in used_n]
for n in rem_n:
    v = vn[n]
    best = None
    for m in rem_o:
        w = vo[m]
        if w['net'] != v['net']:
            continue
        d = ((w['x'] - v['x']) ** 2 + (w['y'] - v['y']) ** 2) ** 0.5
        if best is None or d < best[1]:
            best = (m, d)
    if best and best[1] <= 1.0:
        used_o.add(best[0])
        used_n.add(n)
        moved.append((vo[best[0]], v, best[1]))
P('  判定为「移动」的过孔 %d 个' % len(moved))
P('     %-28s %-28s %s' % ('OLD (x,y) mil', 'NEW (x,y) mil', '位移'))
for w, v, d in sorted(moved, key=lambda t: -t[2]):
    P('     net=%-12s (%9.3f,%9.3f) → (%9.3f,%9.3f)  %.3f mil = %.4f mm'
      % (v['net'] or '(无)', w['x'], w['y'], v['x'], v['y'], d, d * MIL))
gone = [vo[n] for n in range(len(vo)) if n not in used_o]
newv = [vn[n] for n in range(len(vn)) if n not in used_n]
P('')
P('  ▶ 真删除的过孔 %d 个:' % len(gone))
for v in sorted(gone, key=lambda v: (v['y'], v['x'])):
    P('     net=%-14s x=%-11.3f y=%-11.3f hole=%-8s dia=%-8s' % (v['net'] or '(无)', v['x'], v['y'], v['hole'], v['dia']))
P('  ▶ 真新增的过孔 %d 个:' % len(newv))
for v in sorted(newv, key=lambda v: (v['y'], v['x'])):
    P('     net=%-14s x=%-11.3f y=%-11.3f hole=%-8s dia=%-8s' % (v['net'] or '(无)', v['x'], v['y'], v['hole'], v['dia']))

def netcnt(vs):
    return collections.Counter(v['net'] or '(无)' for v in vs)


P('')
P('  按网络过孔数 OLD vs NEW:')
allnets = sorted(set(netcnt(vo)) | set(netcnt(vn)))
P('     %-14s %6s %6s %6s' % ('网络', 'OLD', 'NEW', 'Δ'))
for n in allnets:
    a, b = netcnt(vo)[n], netcnt(vn)[n]
    P('     %-14s %6d %6d %+6d%s' % (n, a, b, b - a, '   ★' if a != b else ''))

# =====================================================================
# 走线 LINE 按网络统计
# =====================================================================
def lines(recs):
    out = []
    for r in recs:
        if r['dt'] == 'PCB' and r['type'] == 'LINE' and isinstance(r['pay'], dict):
            out.append(r['pay'])
    return out


lo, ln = lines(ro), lines(rn)
P('')
P('=' * 108)
P('PCB 走线 (LINE) 统计')
P('=' * 108)
P('  OLD LINE %d   NEW LINE %d' % (len(lo), len(ln)))
byO = collections.Counter((p.get('layerId'), p.get('netName') or '') for p in lo)
byN = collections.Counter((p.get('layerId'), p.get('netName') or '') for p in ln)
P('  %-6s %-14s %6s %6s %6s' % ('层', '网络', 'OLD', 'NEW', 'Δ'))
for k in sorted(set(byO) | set(byN)):
    a, b = byO[k], byN[k]
    if a != b:
        P('  %-6s %-14s %6d %6d %+6d  ★' % (k[0], k[1] or '(无)', a, b, b - a))
P('  （只列有变化的）')

with open(os.path.join(HERE, 'r05_semantic.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r05_semantic.txt')
