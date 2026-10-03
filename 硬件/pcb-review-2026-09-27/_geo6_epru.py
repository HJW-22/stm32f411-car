# -*- coding: utf-8 -*-
"""_geo6_epru.py —— 从定稿工程 .epro2 内的 .epru 明文工程抽取 **PCB 摆放表**
（位号 / 层 / X / Y / 旋转），与 PickAndPlace_PCB1_2026_09_26.xlsx 交叉核对。

PCB 区段识别：COMPONENT 记录里带 layerId/x/y/angle 且与 PickAndPlace 的 mil 坐标
能对上的那一批（.epru 里 PCB 区段位于 line 11480~12769）。

产出 tools/_geo6_epru.txt
"""
import zipfile, io, sys, os, re, json, collections

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_epru.txt')
EPRO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
XLSX = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)

z = zipfile.ZipFile(EPRO)
name = [n for n in z.namelist() if n.endswith('.epru')][0]
lines = z.read(name).decode('utf-8', 'replace').split('\n')


def attrs_of(l):
    i = l.find('||{')
    if i < 0:
        return None
    try:
        return json.loads(l[i + 2:].rstrip('|'))
    except Exception:
        return None


# ---- PCB 区段 ----
recs = []
for i, l in enumerate(lines):
    if not l.startswith('{"type":"COMPONENT"'):
        continue
    a = attrs_of(l)
    if not a or 'x' not in a or 'layerId' not in a:
        continue
    recs.append((i, a))

P('=' * 96)
P('一、工程里的 PCB 摆放记录（带 layerId 的 COMPONENT）')
P('=' * 96)
P('  记录数 = %d' % len(recs))
lay = collections.Counter(a['layerId'] for _, a in recs)
P('  layerId 分布: %s' % dict(lay))
P('  样例 attrs: %s' % json.dumps(recs[1][1], ensure_ascii=False)[:600])

# ---- 读 PickAndPlace ----
import openpyxl
wb = openpyxl.load_workbook(XLSX, data_only=True)
ws = wb.worksheets[0]
pnp = {}
for r in list(ws.iter_rows(values_only=True))[1:]:
    if not r or r[0] is None:
        continue
    mx = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(r[3]))
    my = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(r[4]))
    if mx and my:
        pnp[str(r[0])] = (float(mx.group(1)) / 0.0254, float(my.group(1)) / 0.0254,
                          str(r[10]), r[11], float(mx.group(1)), float(my.group(1)))

# ---- 坐标匹配 ----
P('')
P('=' * 96)
P('二、坐标交叉匹配（.epru 摆放 ↔ PickAndPlace，单位 mil，容差 2 mil）')
P('=' * 96)
pnp_pts = [(k, v) for k, v in pnp.items()]
P('  %-6s %10s %10s %-5s | %-6s %10s %10s %-5s | %s'
  % ('epru位号', 'x(mil)', 'y(mil)', 'layerId', 'PnP位号', 'X(mm)', 'Y(mm)', '层', 'Δmil'))
P('  ' + '-' * 120)
matched = {}
unmatched_pnp = dict(pnp)
for i, a in sorted(recs, key=lambda t: (t[1]['y'], t[1]['x'])):
    att = a.get('attrs') or {}
    des = att.get('Designator') or att.get('Name') or ''
    best = None
    for k, (px, py, pl, pr, mmx, mmy) in pnp_pts:
        d = ((a['x'] - px) ** 2 + (a['y'] - py) ** 2) ** 0.5
        if best is None or d < best[1]:
            best = (k, d, pl, pr, mmx, mmy)
    if best and best[1] <= 2.0:
        matched[best[0]] = (des, a['x'], a['y'], a['layerId'], a.get('angle'), a.get('isMirror'))
        unmatched_pnp.pop(best[0], None)
        P('  %-6s %10s %10s %-5s | %-6s %10.3f %10.3f %-5s | d=%.2f'
          % (des, a['x'], a['y'], a['layerId'], best[0], best[4], best[5], best[2], best[1]))
    else:
        P('  %-6s %10s %10s %-5s | %-6s %10s %10s %-5s | 未匹配(最近 %.1f mil)'
          % (des, a['x'], a['y'], a['layerId'], best[0] if best else '-', '', '', '', best[1] if best else -1))

P('')
P('  匹配成功 %d / PnP %d 个' % (len(matched), len(pnp)))
if unmatched_pnp:
    P('  ⚠ PnP 中未匹配到 .epru 的: %s' % ', '.join(sorted(unmatched_pnp)))

P('')
P('=' * 96)
P('三、按层分组（以 .epru layerId 为准；layerId 1=顶层, 2=底层）')
P('=' * 96)
for lid in sorted(lay):
    ks = sorted(k for k, v in matched.items() if v[3] == lid)
    P('  layerId=%s : %d 个 → %s' % (lid, len(ks), ', '.join(ks)))

P('')
P('=' * 96)
P('四、重点位号（.epru 定稿摆放 + PnP 对照）')
P('=' * 96)
KEY = ['U5', 'U6', 'U7', 'U8', 'U9', 'CN1', 'CN2', 'CN3', 'CN4', 'LCD1', 'H1', 'Q1', 'SCREW1', 'SCREW2', 'SCREW3', 'SCREW4']
P('  %-7s %-5s %10s %10s %8s | %10s %10s %-4s %8s' % ('位号', 'layer', 'x(mil)', 'y(mil)', 'angle', 'PnP Xmm', 'PnP Ymm', '层', 'PnP旋转'))
P('  ' + '-' * 110)
for k in KEY:
    if k in matched:
        des, x, y, lid, ang, mir = matched[k]
        px, py, pl, pr, mmx, mmy = pnp[k]
        P('  %-7s %-5s %10s %10s %8s | %10.3f %10.3f %-4s %8s'
          % (k, lid, x, y, ang, mmx, mmy, pl, pr))
    else:
        P('  %-7s (未匹配到 .epru 摆放记录)' % k)

P('')
P('=' * 96)
P('五、未匹配的 .epru 摆放记录（用 partId → PART 标题 反查器件名）')
P('=' * 96)
part_title = {}
for l in lines:
    if l.startswith('{"type":"PART"'):
        m = re.match(r'\{"type":"PART"[^}]*\}\|\|(\S*?)\|\|(\{.*\})\s*$', l)
        if m:
            try:
                a = json.loads(m.group(2))
                part_title[m.group(1)] = a.get('title')
            except Exception:
                pass
P('  PART 记录 %d 条' % len(part_title))
P('  %-22s %10s %10s %8s %-6s %s' % ('partId', 'x(mil)', 'y(mil)', 'angle', 'layer', '器件名(PART.title)'))
for i, a in sorted(recs, key=lambda t: (t[1]['y'], t[1]['x'])):
    best = None
    for k, (px, py, pl, pr, mmx, mmy) in pnp_pts:
        d = ((a['x'] - px) ** 2 + (a['y'] - py) ** 2) ** 0.5
        if best is None or d < best[1]:
            best = (k, d)
    if best is None or best[1] > 2.0:
        P('  %-22s %10s %10s %8s %-6s %s   ← 最近 PnP=%s 差 %.1f mil'
          % (a.get('partId'), a['x'], a['y'], a.get('angle'), a.get('layerId'),
             part_title.get(a.get('partId'), '?'), best[0] if best else '-', best[1] if best else -1))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
