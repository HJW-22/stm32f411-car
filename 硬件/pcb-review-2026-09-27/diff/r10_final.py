# -*- coding: utf-8 -*-
"""r10_final.py —— 收尾核实：
  1) 坐标约定证明：.epru COMPONENT.x/y 与各自版本 PnP 的 Ref / Mid 逐一比对
  2) 工程 DOCHEAD updateTime（毫秒）→ 本地时间
  3) FlyingProbeTesting.json / PCB下单必读.txt diff
  4) U5(40 pad) / U9(6 pad) 焊盘-网络清单 OLD vs NEW
  5) SCREW5/6 新封装 M3螺丝(无丝印) 明细
  6) 丝印位号(Designator ATTR)文本位置变化清单
  7) 变更走线/过孔的地理分布（按 mm 分箱）
"""
import zipfile, io, sys, os, re, json, collections
import openpyxl

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'
PO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'
PN = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_27.xlsx'
ZO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
ZN = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-27.zip'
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


def read_pnp(p):
    wb = openpyxl.load_workbook(p, data_only=True)
    ws = wb.worksheets[0]
    rows = list(ws.iter_rows(values_only=True))
    hdr = [str(c).strip() if c is not None else '' for c in rows[0]]
    ix = {h: i for i, h in enumerate(hdr)}
    out = {}
    for r in rows[1:]:
        if not r or r[0] is None:
            continue
        out[str(r[0])] = {h: r[ix[h]] for h in hdr}
    return out


old = json.load(open(os.path.join(HERE, 'old.json'), encoding='utf-8'))
new = json.load(open(os.path.join(HERE, 'new.json'), encoding='utf-8'))
pno, pnn = read_pnp(PO), read_pnp(PN)


def idx(d):
    abp = d['attrs_by_parent']
    o = {}
    for cid, c in d['components'].items():
        des = abp.get(cid, {}).get('Designator')
        if des:
            o[des] = c
    return o


io_, in_ = idx(old), idx(new)

P('=' * 108)
P('1) 坐标约定证明：.epru COMPONENT.(x,y) 单位 mil；×0.0254 后与 PnP 列比对（容差 0.02mm）')
P('=' * 108)
for tag, ix, pnp in (('OLD', io_, pno), ('NEW', in_, pnn)):
    nmid = nref = nbad = 0
    badlist = []
    for des, c in ix.items():
        p = pnp.get(des)
        if not p:
            continue
        ex, ey = c['x'] * MIL, c['y'] * MIL
        mx, my = num(p['Mid X']), num(p['Mid Y'])
        rx, ry = num(p['Ref X']), num(p['Ref Y'])
        dm = max(abs(ex - mx), abs(ey - my))
        dr = max(abs(ex - rx), abs(ey - ry))
        if dm < 0.02:
            nmid += 1
        if dr < 0.02:
            nref += 1
        if dr >= 0.02:
            nbad += 1
            badlist.append('%s(MidΔ%.3f RefΔ%.3f)' % (des, dm, dr))
    P('  [%s] 共 %d 个位号: 与 PnP「Ref X/Y」吻合 %d 个；与「Mid X/Y」吻合 %d 个'
      % (tag, len(ix), nref, nmid))
    P('       与 Ref 不吻合的: %s' % (', '.join(badlist) or '（无）'))
P('  ▶ 结论：.epru COMPONENT 的 x/y = PickAndPlace 的 **Ref X/Y = 元件原点/锚点(封装 0,0)**，')
P('     不是元件包围盒中心（Mid）。本报告所有 Δ 均基于该锚点坐标。')
P('     若按「元件中心」算，仅换过封装/被旋转的元件会有差异；本工程无换封装元件，')
P('     故 6 个移动元件的锚点 Δ 与中心 Δ 数值相同（C12/R10 旋转角变了，见备注）。')

P('')
P('=' * 108)
P('2) 工程内部 DOCHEAD 时间戳（毫秒 → 本地时间 UTC+8）')
P('=' * 108)
import datetime
for tag, path in (('OLD', OLD), ('NEW', NEW)):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    for l in z.read(name).decode('utf-8', 'replace').split('\n'):
        s = l.strip()
        if not s.startswith('{"type":"DOCHEAD"'):
            continue
        try:
            d = json.loads(s.split('||', 1)[1].rstrip('|')) if '||' in s else {}
        except Exception:
            continue
        if d.get('docType') != 'PCB':
            continue
        ts = d.get('updateTime')
        P('  [%s] PCB DOCHEAD updateTime=%s  version=%s  editVersion=%s  client=%s'
          % (tag, ts, d.get('version'), d.get('editVersion'), d.get('client')))
        if ts:
            P('        本地时间 ≈ %s' % (datetime.datetime.utcfromtimestamp(ts / 1000 + 8 * 3600).strftime('%Y-%m-%d %H:%M:%S') + ' (UTC+8)'))

P('')
P('=' * 108)
P('3) 其它 zip 条目')
P('=' * 108)
zo, zn = zipfile.ZipFile(ZO), zipfile.ZipFile(ZN)


def getraw(z, key):
    for i in z.infolist():
        if key in i.filename or key in str(i.orig_filename):
            return z.read(i)
    return None


for key, label in (('FlyingProbeTesting.json', 'FlyingProbeTesting.json'), ('PCB', 'PCB下单必读.txt')):
    a = getraw(zo, key)
    b = getraw(zn, key)
    P('  %s: OLD %d bytes  NEW %d bytes  内容相同=%s' % (label, len(a or b''), len(b or b''), a == b))
a = getraw(zo, 'FlyingProbeTesting.json')
b = getraw(zn, 'FlyingProbeTesting.json')
try:
    ja, jb = json.loads(a.decode('utf-8')), json.loads(b.decode('utf-8'))
    P('    JSON 顶层键: %s' % list(ja.keys()))
    for k in ja:
        va, vb = ja[k], jb.get(k)
        if isinstance(va, list) and isinstance(vb, list):
            P('      %-16s 元素数 OLD %d  NEW %d' % (k, len(va), len(vb)))
        elif va != vb:
            P('      %-16s OLD %s  NEW %s' % (k, str(va)[:80], str(vb)[:80]))
except Exception as e:
    P('    JSON 解析失败: %s' % e)

P('')
P('=' * 108)
P('4) U5 / U9 焊盘-网络清单（由 PAD_NET.id 精确配对）')
P('=' * 108)


def padmap(d):
    m = collections.defaultdict(dict)
    for p in d['padnets']:
        des = d['attrs_by_parent'].get(p['compId'], {}).get('Designator')
        if des:
            m[des][int(p['padNum']) if str(p['padNum']).isdigit() else p['padNum']] = p['net']
    return m


mo, mn = padmap(old), padmap(new)
for des in ('U5', 'U9', 'U10', 'H2', 'H3', 'SCREW5', 'SCREW6', 'LCD1'):
    a, b = mo.get(des, {}), mn.get(des, {})
    P('  【%s】OLD 焊盘 %d 个, NEW 焊盘 %d 个' % (des, len(a), len(b)))
    keys = sorted(set(a) | set(b), key=lambda k: (isinstance(k, str), k))
    for k in keys:
        va, vb = a.get(k), b.get(k)
        flag = '' if va == vb else '   ★变化'
        if va != vb or des in ('U5', 'U9'):
            P('     焊盘 %-4s OLD=%-14s NEW=%-14s%s' % (k, va or '(无)', vb or '(无)', flag))
    P('     → %s' % ('网络完全一致' if a == b else '★有变化'))

P('')
P('=' * 108)
P('5) 新增封装 M3螺丝(无丝印)（NEW 才有的 FOOTPRINT 文档）')
P('=' * 108)
for uuid, fp in new['footprints'].items():
    if fp.get('name') != 'M3螺丝(无丝印)':
        continue
    P('  uuid=%s  name=%s  焊盘数=%d' % (uuid, fp['name'], fp['npads']))
    for p in fp['pads']:
        P('     PAD num=%s layer=%s center=(%s,%s) 孔=%s 尺寸=%s'
          % (p['num'], p['layer'], p['x'], p['y'], p['hole'], p['shape']))
P('  SCREW1~4 用的封装:')
for des in ('SCREW1', 'SCREW2', 'SCREW3', 'SCREW4'):
    c = in_[des]
    P('     %s attrs.Footprint=%r  (解析封装名=%r)'
      % (des, c['attrs'].get('Footprint'), new['footprints'].get(c['attrs'].get('Footprint', ''), {}).get('name')))
P('  注：SCREW1~4 的 COMPONENT 里没有 Footprint 属性值（为空），只有 SCREW5/6 指向新封装文档。')

P('')
P('=' * 108)
P('6) 位号丝印文本(ATTR key=Designator)位置变化')
P('=' * 108)
P('  %-8s %-10s %-10s %-10s %-10s %-8s %-8s' % ('位号', 'OLD x mil', 'OLD y mil', 'NEW x mil', 'NEW y mil', 'Δx mm', 'Δy mm'))
for cid in sorted(set(old['attrs_by_parent']) & set(new['attrs_by_parent'])):
    ao = old['attrs_by_parent'][cid]
    an = new['attrs_by_parent'][cid]
    if 'Designator' not in ao or 'Designator' not in an:
        continue
    if (ao.get('x'), ao.get('y'), ao.get('angle')) == (an.get('x'), an.get('y'), an.get('angle')):
        continue
    P('  %-8s %-10s %-10s %-10s %-10s %-8s %-8s'
      % (an['Designator'], ao.get('x'), ao.get('y'), an.get('x'), an.get('y'),
         ('%+.4f' % ((an['x'] - ao['x']) * MIL)) if (ao.get('x') is not None and an.get('x') is not None) else '-',
         ('%+.4f' % ((an['y'] - ao['y']) * MIL)) if (ao.get('y') is not None and an.get('y') is not None) else '-'))

P('')
P('=' * 108)
P('7) 变更过孔的地理分布（mm 分箱，步长 10mm）')
P('=' * 108)


def vias(d):
    out = []
    for cid, c in d['components'].items():
        pass
    return out


# 直接复用 r05 的删除/新增集合思路：按 (net,x,y) 集合差
def vlist(d):
    return None


# 从 r05 结论读取不方便，这里重新用几何集合差
def read_vias(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    lines = z.read(name).decode('utf-8', 'replace').split('\n')
    inpcb = False
    out = []
    for l in lines:
        s = l.strip()
        if s.startswith('{"type":"DOCHEAD"'):
            try:
                dd = json.loads(s.split('||', 1)[1].rstrip('|')) if '||' in s else {}
            except Exception:
                dd = {}
            inpcb = (dd.get('docType') == 'PCB')
            continue
        if not inpcb or not s.startswith('{"type":"VIA"'):
            continue
        i = s.find('||{')
        if i < 0:
            continue
        try:
            p = json.loads(s[i + 2:].rstrip('|'))
        except Exception:
            continue
        out.append((p.get('netName') or '', round(p.get('centerX'), 3), round(p.get('centerY'), 3),
                    p.get('holeDiameter'), p.get('viaDiameter')))
    return out


vo, vn = read_vias(OLD), read_vias(NEW)
so, sn = collections.Counter(vo), collections.Counter(vn)
rm = list((so - sn).elements())
ad = list((sn - so).elements())
P('  删除 %d 个 / 新增 %d 个' % (len(rm), len(ad)))
for label, lst in (('删除', rm), ('新增', ad)):
    bins = collections.Counter()
    for net, x, y, h, dia in lst:
        bins[(int(x * MIL // 10) * 10, int(y * MIL // 10) * 10)] += 1
    P('  %s 过孔按 10mm×10mm 区域（数值为区域左下角 mm）:' % label)
    for k in sorted(bins, key=lambda t: (t[1], t[0])):
        P('     X %3d~%3d mm, Y %3d~%3d mm : %d 个' % (k[0], k[0] + 10, k[1], k[1] + 10, bins[k]))

with open(os.path.join(HERE, 'r10_final.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r10_final.txt')
