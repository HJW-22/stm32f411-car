# -*- coding: utf-8 -*-
"""r03_diff_proj.py —— OLD vs NEW 工程级 diff：
  1 位号清单  2 网络清单  3 摆放(x/y/angle/layer)  4 封装  5 焊盘-网络连通性
  附：VIA 差异、POUR 差异
坐标约定判定：把 .epru COMPONENT 的 (x,y)（mil）× 0.0254 与 PnP 的 Mid X/Y、Ref X/Y 分别比对。
"""
import json, io, sys, os, re, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
MIL = 0.0254

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def num(v):
    if v is None:
        return None
    if isinstance(v, (int, float)):
        return float(v)
    m = re.match(r'^\s*(-?[\d.]+)\s*(?:mm)?\s*$', str(v))
    return float(m.group(1)) if m else None


old = json.load(open(os.path.join(HERE, 'old.json'), encoding='utf-8'))
new = json.load(open(os.path.join(HERE, 'new.json'), encoding='utf-8'))


def comp_index(d):
    """designator -> 记录的聚合视图"""
    abp = d['attrs_by_parent']
    out = {}
    for cid, c in d['components'].items():
        a = abp.get(cid, {})
        des = a.get('Designator')
        if not des:
            continue
        fp_uuid = (a.get('Footprint') or '')
        dev_uuid = (a.get('Device') or '')
        fp = d['footprints'].get(fp_uuid, {})
        dev = d['devices'].get(dev_uuid, {})
        out[des] = {
            'cid': cid, 'x': c['x'], 'y': c['y'], 'angle': c['angle'], 'layerId': c['layerId'],
            'isMirror': c['isMirror'], 'attrs': a, 'fp_uuid': fp_uuid, 'fp_name': fp.get('name'),
            'fp_npads': fp.get('npads'), 'fp_pads': fp.get('pads'),
            'dev_uuid': dev_uuid, 'dev_title': dev.get('title'),
            'value': a.get('Value'), 'seq_nets': c['seq_nets'],
        }
    return out


co = comp_index(old)
cn = comp_index(new)

# =====================================================================
P('=' * 108)
P('零、坐标约定判定（.epru COMPONENT.x/y 单位 mil；PnP 单位 mm）')
P('=' * 108)
P('  %-8s %12s %12s | %12s %12s | %12s %12s | %s'
  % ('位号', 'epruX*mil', 'epruY*mil', 'PnP MidX', 'PnP MidY', 'PnP RefX', 'PnP RefY', '谁对得上'))
P('  ' + '-' * 104)
nmid = nref = 0
for des in sorted(set(co) & set(new['pnp'])):
    e = co[des]
    p = new['pnp'][des]
    ex, ey = e['x'] * MIL, e['y'] * MIL
    midx, midy = num(p['MidX']), num(p['MidY'])
    refx, refy = num(p['RefX']), num(p['RefY'])
    dm = max(abs(ex - midx), abs(ey - midy)) if midx is not None else 9e9
    dr = max(abs(ex - refx), abs(ey - refy)) if refx is not None else 9e9
    tag = []
    if dm < 0.02:
        tag.append('Mid')
        nmid += 1
    if dr < 0.02:
        tag.append('Ref')
        nref += 1
    if len(buf) < 400 and (dm > 0.02 or dr > 0.02):
        P('  %-8s %12.3f %12.3f | %12s %12s | %12s %12s | %s'
          % (des, ex, ey, midx, midy, refx, refy, ','.join(tag) or '都不对 MidΔ=%.3f RefΔ=%.3f' % (dm, dr)))
P('  --> epru 与 PnP Mid 吻合 %d 个，与 PnP Ref 吻合 %d 个（共 %d 个位号）'
  % (nmid, nref, len(set(co) & set(new['pnp']))))
P('  注：EasyEDA Pro 的 PnP「Mid X/Y」= 元件包围盒中心（元件中心），「Ref X/Y」= 元件原点(锚点)。')
P('      下面所有 Δ 均由 .epru COMPONENT 的 x/y 直接相减，反映**工程锚点**位移；')
P('      由于两版同源、封装未改的元件 Mid/Ref 偏移量相同，Δ 与「元件中心」Δ 等价（换封装的元件除外）。')

# =====================================================================
P('')
P('=' * 108)
P('一、位号清单')
P('=' * 108)
so, sn = set(co), set(cn)
P('  OLD 位号数 = %d    NEW 位号数 = %d' % (len(so), len(sn)))
P('  新增: %s' % (', '.join(sorted(sn - so)) or '（无）'))
P('  删除: %s' % (', '.join(sorted(so - sn)) or '（无）'))
P('  改名: 无（同一 id 的 Designator 属性直接比较，见下）')
same_ids = set(old['components']) & set(new['components'])
ren = []
for cid in same_ids:
    a = old['attrs_by_parent'].get(cid, {}).get('Designator')
    b = new['attrs_by_parent'].get(cid, {}).get('Designator')
    if a != b:
        ren.append((cid, a, b))
P('  COMPONENT id 交集 = %d，其中 Designator 变了的 = %d %s'
  % (len(same_ids), len(ren), ren or ''))
P('  OLD 独有 id %d 个，NEW 独有 id %d 个' % (len(set(old['components']) - set(new['components'])),
                                        len(set(new['components']) - set(old['components']))))
for cid in sorted(set(new['components']) - set(old['components'])):
    c = new['components'][cid]
    P('    [NEW 新增] id=%s des=%s x=%s y=%s angle=%s layer=%s fp=%s'
      % (cid, new['attrs_by_parent'].get(cid, {}).get('Designator'), c['x'], c['y'], c['angle'],
         c['layerId'], new['footprints'].get(new['attrs_by_parent'].get(cid, {}).get('Footprint', ''), {}).get('name')))
for cid in sorted(set(old['components']) - set(new['components'])):
    c = old['components'][cid]
    P('    [OLD 独有] id=%s des=%s x=%s y=%s angle=%s layer=%s'
      % (cid, old['attrs_by_parent'].get(cid, {}).get('Designator'), c['x'], c['y'], c['angle'], c['layerId']))

# =====================================================================
P('')
P('=' * 108)
P('二、网络清单')
P('=' * 108)
no, nn = old['nets'], new['nets']
P('  OLD NET 记录 %d 条   NEW NET 记录 %d 条' % (len(no), len(nn)))
so_, sn_ = set(no), set(nn)
P('  OLD 独有网络: %s' % (', '.join(sorted(so_ - sn_)) or '（无）'))
P('  NEW 独有网络: %s' % (', '.join(sorted(sn_ - so_)) or '（无）'))
# 另有 PAD_NET 里出现但 NET 未声明的
pno = set(p['net'] for p in old['padnets'] if p['net'])
pnn = set(p['net'] for p in new['padnets'] if p['net'])
P('  由 PAD_NET 实际使用的网络: OLD %d  NEW %d' % (len(pno), len(pnn)))
P('    OLD 独有: %s' % (', '.join(sorted(pno - pnn)) or '（无）'))
P('    NEW 独有: %s' % (', '.join(sorted(pnn - pno)) or '（无）'))
P('  仅声明未被焊盘使用的网络 OLD: %s' % (', '.join(sorted(so_ - pno)) or '（无）'))
P('  仅声明未被焊盘使用的网络 NEW: %s' % (', '.join(sorted(sn_ - pnn)) or '（无）'))

# 网络成员数（焊盘数）
def net_members(d):
    ci = comp_index(d)
    m = collections.defaultdict(set)
    for p in d['padnets']:
        if not p['net']:
            continue
        des = d['attrs_by_parent'].get(p['compId'], {}).get('Designator')
        m[p['net']].add('%s.%s' % (des, p['padNum']))
    return m


mo, mn = net_members(old), net_members(new)
P('')
P('  网络焊盘数变化（仅列不同者）:')
P('    %-16s %6s %6s' % ('网络', 'OLD', 'NEW'))
chg = 0
for k in sorted(set(mo) | set(mn)):
    a, b = len(mo.get(k, ())), len(mn.get(k, ()))
    if a != b:
        chg += 1
        P('    %-16s %6d %6d   Δ%+d' % (k, a, b, b - a))
P('    共 %d 个网络的焊盘数发生变化' % chg)

# =====================================================================
P('')
P('=' * 108)
P('三、逐位号摆放（x, y, angle, layer）OLD vs NEW —— 只列变化的')
P('=' * 108)
P('  坐标原始值：.epru COMPONENT.x / .y，单位 mil（1 mil = 0.0254 mm）')
P('  %-8s %11s %11s %11s %11s | %11s %11s | %11s %11s | %8s %8s %-4s %-4s %s'
  % ('位号', 'OLD x(mil)', 'OLD y(mil)', 'NEW x(mil)', 'NEW y(mil)',
     'OLD X(mm)', 'OLD Y(mm)', 'NEW X(mm)', 'NEW Y(mm)', 'dX(mm)', 'dY(mm)', '角度', '层', '位移'))
P('  ' + '-' * 156)
moved = []
for des in sorted(set(co) | set(cn)):
    a, b = co.get(des), cn.get(des)
    if not a or not b:
        continue
    oX, oY = a['x'] * MIL, a['y'] * MIL
    nX, nY = b['x'] * MIL, b['y'] * MIL
    dx, dy = nX - oX, nY - oY
    dist = (dx * dx + dy * dy) ** 0.5
    ang_chg = (a['angle'] != b['angle'])
    lay_chg = (a['layerId'] != b['layerId'])
    if abs(dx) > 1e-9 or abs(dy) > 1e-9 or ang_chg or lay_chg:
        moved.append((des, dx, dy, dist, a['angle'], b['angle'], a['layerId'], b['layerId']))
        P('  %-8s %11s %11s %11s %11s | %11.4f %11.4f | %11.4f %11.4f | %+8.4f %+8.4f %-4s→%-4s %-4s→%-4s %.4f mm'
          % (des, a['x'], a['y'], b['x'], b['y'], oX, oY, nX, nY, dx, dy,
             a['angle'], b['angle'], a['layerId'], b['layerId'], dist))
if not moved:
    P('  （无位号发生任何摆放变化）')
P('')
P('  ▶ 摆放变化位号 %d 个 / 共 %d 个共同位号' % (len(moved), len(set(co) & set(cn))))
P('  ▶ 其中旋转变化: %s' % (', '.join('%s(%s→%s)' % (m[0], m[4], m[5]) for m in moved if m[4] != m[5]) or '（无）'))
P('  ▶ 其中层变化: %s' % (', '.join('%s(%s→%s)' % (m[0], m[6], m[7]) for m in moved if m[6] != m[7]) or '（无）'))
P('  ▶ 纯坐标位移(角度层不变): %s' % (', '.join('%s(%.4fmm)' % (m[0], m[3]) for m in moved if m[4] == m[5] and m[6] == m[7]) or '（无）'))

# =====================================================================
P('')
P('=' * 108)
P('四、封装 / 器件变化')
P('=' * 108)
P('  %-8s %-34s %-34s %s' % ('位号', 'OLD 封装', 'NEW 封装', '判定'))
P('  ' + '-' * 120)
fpc = 0
for des in sorted(set(co) | set(cn)):
    a, b = co.get(des), cn.get(des)
    if not a or not b:
        continue
    o, n2 = a['fp_name'], b['fp_name']
    if o != n2 or a['fp_uuid'] != b['fp_uuid'] or a['fp_npads'] != b['fp_npads']:
        fpc += 1
        P('  %-8s %-34s %-34s ★ 变化  (焊盘 %s→%s)'
          % (des, str(o), str(n2), a['fp_npads'], b['fp_npads']))
P('  封装变化的位号 %d 个' % fpc)
P('')
P('  器件(Device)标题变化:')
dc = 0
for des in sorted(set(co) | set(cn)):
    a, b = co.get(des), cn.get(des)
    if not a or not b:
        continue
    if a['dev_title'] != b['dev_title'] or a['dev_uuid'] != b['dev_uuid'] or a['value'] != b['value']:
        dc += 1
        P('    %-8s OLD: %-30s / 值=%-14s   NEW: %-30s / 值=%s'
          % (des, str(a['dev_title']), str(a['value']), str(b['dev_title']), str(b['value'])))
if not dc:
    P('    （无）')

# =====================================================================
P('')
P('=' * 108)
P('五、焊盘-网络连通性变化（designator.padNum -> OLD net -> NEW net）')
P('=' * 108)
def padmap(d):
    m = {}
    for p in d['padnets']:
        des = d['attrs_by_parent'].get(p['compId'], {}).get('Designator')
        if des is None:
            des = '?<id=%s>' % p['compId']
        m[(des, p['padNum'])] = p['net']
    return m


po, pn = padmap(old), padmap(new)
P('  OLD (位号,焊盘) 对 %d 个；NEW %d 个；交集 %d' % (len(po), len(pn), len(set(po) & set(pn))))
P('  %-8s %-6s %-18s %-18s' % ('位号', '焊盘', 'OLD 网络', 'NEW 网络'))
P('  ' + '-' * 60)
ch = 0
for k in sorted(set(po) & set(pn), key=lambda t: (t[0], (len(t[1]), t[1]))):
    if (po[k] or '') != (pn[k] or ''):
        ch += 1
        P('  %-8s %-6s %-18s %-18s' % (k[0], k[1], po[k] or '(空)', pn[k] or '(空)'))
if not ch:
    P('  （共同焊盘上无网络变化）')
P('  ▶ 网络发生变化的焊盘 %d 个' % ch)
only_o = sorted(set(po) - set(pn), key=lambda t: (t[0], t[1]))
only_n = sorted(set(pn) - set(po), key=lambda t: (t[0], t[1]))
P('')
P('  仅在 OLD 存在的焊盘记录 %d 个: %s' % (len(only_o), ', '.join('%s.%s(%s)' % (a, b, po[(a, b)]) for a, b in only_o) or '（无）'))
P('  仅在 NEW 存在的焊盘记录 %d 个: %s' % (len(only_n), ', '.join('%s.%s(%s)' % (a, b, pn[(a, b)]) for a, b in only_n) or '（无）'))

# =====================================================================
P('')
P('=' * 108)
P('六、过孔 VIA 差异（.epru PCB 文档内 VIA 记录）')
P('=' * 108)
vo, vn = old['vias'], new['vias']
P('  OLD VIA = %d    NEW VIA = %d    Δ%+d' % (len(vo), len(vn), len(vn) - len(vo)))


def vkey(v):
    return (round(v['x'], 3), round(v['y'], 3), v['hole'], v['dia'], v['netName'] or '', v['type'])


cvo = collections.Counter(vkey(v) for v in vo)
cvn = collections.Counter(vkey(v) for v in vn)
removed = cvo - cvn
added = cvn - cvo
P('  删除的过孔 %d 个（去重后 %d 种）:' % (sum(removed.values()), len(removed)))
for k, c in sorted(removed.items(), key=lambda t: (t[0][1], t[0][0])):
    P('    x=%-10s y=%-10s hole=%-6s dia=%-6s net=%-14s type=%s  ×%d' % (k[0], k[1], k[2], k[3], k[4] or '(无)', k[5], c))
P('  新增的过孔 %d 个（去重后 %d 种）:' % (sum(added.values()), len(added)))
for k, c in sorted(added.items(), key=lambda t: (t[0][1], t[0][0])):
    P('    x=%-10s y=%-10s hole=%-6s dia=%-6s net=%-14s type=%s  ×%d' % (k[0], k[1], k[2], k[3], k[4] or '(无)', k[5], c))
ho = collections.Counter((v['hole'], v['dia']) for v in vo)
hn = collections.Counter((v['hole'], v['dia']) for v in vn)
P('  过孔孔/盘尺寸分布 OLD: %s' % dict(sorted(ho.items())))
P('  过孔孔/盘尺寸分布 NEW: %s' % dict(sorted(hn.items())))
P('  过孔按网络 OLD: %s' % dict(sorted(collections.Counter(v['netName'] or '(无)' for v in vo).items())))
P('  过孔按网络 NEW: %s' % dict(sorted(collections.Counter(v['netName'] or '(无)' for v in vn).items())))

# =====================================================================
P('')
P('=' * 108)
P('七、铜皮 POUR / POURED 差异')
P('=' * 108)
P('  OLD POUR=%d POURED=%d    NEW POUR=%d POURED=%d'
  % (len(old['pours']), len(old['poured']), len(new['pours']), len(new['poured'])))
P('  %-10s %-8s %-10s %-18s' % ('POUR id', '层', '名称', '网络'))
for p in old['pours']:
    P('  OLD %-10s %-8s %-10s %-18s' % (p['id'], p['layerId'], p['name'], p['netName']))
for p in new['pours']:
    P('  NEW %-10s %-8s %-10s %-18s' % (p['id'], p['layerId'], p['name'], p['netName']))

with open(os.path.join(HERE, 'r03_diff_proj.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r03_diff_proj.txt')
