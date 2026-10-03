# -*- coding: utf-8 -*-
"""_geo6_diff.py —— 定稿(.epru 工程摆放) vs 最终 PickAndPlace 的逐位号差异总账。

输出 tools/_geo6_diff.txt：
  * 完整位号映射（.epru COMPONENT ↔ ATTR(Designator) ↔ PickAndPlace）
  * X / Y / 旋转 / 层 逐条 delta（mil + mm）
  * “动过的元件”清单
"""
import zipfile, io, sys, os, re, json, collections
import openpyxl

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_diff.txt')
EPRO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
XLSX = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'
MIL = 0.0254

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


z = zipfile.ZipFile(EPRO)
name = [n for n in z.namelist() if n.endswith('.epru')][0]
lines = z.read(name).decode('utf-8', 'replace').split('\n')

# ---- .epru: COMPONENT（PCB 区段, 带 layerId） + ATTR(Designator) ----
comps = {}
for i, l in enumerate(lines):
    if not l.startswith('{"type":"COMPONENT"'):
        continue
    a = attrs_of(l)
    if not a or 'layerId' not in a or 'x' not in a:
        continue
    rec = re.match(r'\{"type":"COMPONENT","ticket":(\d+),"id":"([^"]+)"', l)
    comps[rec.group(2)] = {'x': a['x'], 'y': a['y'], 'angle': a.get('angle'),
                           'layerId': a['layerId'], 'attr': a.get('attrs') or {}}

des = {}
for l in lines:
    if not l.startswith('{"type":"ATTR"'):
        continue
    a = attrs_of(l)
    if not a or a.get('key') != 'Designator':
        continue
    des.setdefault(a.get('parentId'), a.get('value'))

for cid, c in comps.items():
    c['des'] = des.get(cid)

P('=' * 104)
P('一、.epru（定稿工程）里的 PCB 摆放：%d 条，其中带位号 %d 条'
  % (len(comps), sum(1 for c in comps.values() if c['des'])))
P('=' * 104)

# ---- PickAndPlace ----
wb = openpyxl.load_workbook(XLSX, data_only=True)
ws = wb.worksheets[0]
pnp = {}
for r in list(ws.iter_rows(values_only=True))[1:]:
    if not r or r[0] is None:
        continue
    mx = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(r[3]))
    my = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(r[4]))
    if mx and my:
        pnp[str(r[0])] = {'x': float(mx.group(1)), 'y': float(my.group(1)),
                          'layer': str(r[10]), 'rot': r[11], 'pins': r[9],
                          'fp': str(r[2]), 'dev': str(r[1]),
                          'milx': float(mx.group(1)) / MIL, 'mily': float(my.group(1)) / MIL}

P('')
P('=' * 104)
P('二、逐位号对照（.epru 工程摆放 ↔ PickAndPlace 最终贴片坐标）')
P('=' * 104)
P('  %-7s %-4s %-4s %10s %10s %8s | %10s %10s %8s | %9s %9s %-5s'
  % ('位号', 'epru', 'PnP', 'epruXmm', 'epruYmm', 'angle', 'PnP Xmm', 'PnP Ymm', 'PnProt',
     'dX(mm)', 'dY(mm)', '动过?'))
P('  ' + '-' * 132)

moved = []
bydes = {c['des']: c for c in comps.values() if c['des']}
for k in sorted(set(list(bydes) + list(pnp))):
    e = bydes.get(k)
    p = pnp.get(k)
    if e and p:
        ex, ey = e['x'] * MIL, e['y'] * MIL     # .epru 单位 mil → mm
        dx = ex - p['x']
        dy = ey - p['y']
        mv = abs(dx) > 0.01 or abs(dy) > 0.01
        if mv:
            moved.append((k, dx, dy))
        P('  %-7s %-4s %-4s %10.3f %10.3f %8s | %10.3f %10.3f %8s | %+9.3f %+9.3f %-5s'
          % (k, e['layerId'], p['layer'], ex, ey, e['angle'],
             p['x'], p['y'], p['rot'], dx, dy, '★动了' if mv else ''))
    elif e:
        P('  %-7s %-4s %-4s %10s %10s %8s | %10s %10s %8s | (PnP 中无)' % (k, e['layerId'], '-', e['x'], e['y'], e['angle'], '-', '-', '-'))
    else:
        P('  %-7s %-4s %-4s %10s %10s %8s | %10.3f %10.3f %8s | (epru 中无)'
          % (k, '-', p['layer'], '-', '-', '-', p['x'], p['y'], p['rot']))

P('')
P('  位号数: .epru=%d  PnP=%d  交集=%d' % (len(bydes), len(pnp), len(set(bydes) & set(pnp))))
P('  ▶ 坐标有变化的元件 %d 个:' % len(moved))
for k, dx, dy in moved:
    P('     %-7s  Δx=%+8.3f mm (%+7.1f mil)   Δy=%+8.3f mm (%+7.1f mil)   位移 %.3f mm'
      % (k, dx, dx / MIL, dy, dy / MIL, (dx * dx + dy * dy) ** 0.5))
if not moved:
    P('     （无）')

# ---- 层与旋转变化 ----
P('')
P('=' * 104)
P('三、层 / 旋转角对照')
P('=' * 104)
P('  %-7s %-8s %-8s   %-10s %-10s' % ('位号', '.epru层', 'PnP层', '.epru角度', 'PnP角度'))
P('  ' + '-' * 60)
for k in sorted(set(bydes) & set(pnp)):
    e, p = bydes[k], pnp[k]
    el = 'T' if e['layerId'] == 1 else ('B' if e['layerId'] == 2 else str(e['layerId']))
    ea = e['angle']
    pa = p['rot']
    same = (el == p['layer']) and ((ea is None) or (abs(((float(ea) - float(pa)) % 360)) in (0, 360)))
    if not same:
        P('  %-7s %-8s %-8s   %-10s %-10s  %s' % (k, el, p['layer'], ea, pa, '★不同'))
lay_e = collections.Counter('T' if c['layerId'] == 1 else 'B' for c in comps.values())
lay_p = collections.Counter(v['layer'] for v in pnp.values())
P('')
P('  层分布: .epru=%s   PnP=%s' % (dict(lay_e), dict(lay_p)))
P('  .epru 底层元件: %s' % ', '.join(sorted(c['des'] or '?' for c in comps.values() if c['layerId'] == 2)))
P('  PnP  底层元件: %s' % ', '.join(sorted(k for k, v in pnp.items() if v['layer'] == 'B')))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
