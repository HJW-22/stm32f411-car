# -*- coding: utf-8 -*-
"""_geo6_ts.py —— 时间戳取证：确认 .epru / FlyingProbeTesting.json / PickAndPlace 各属哪一版。

产出 tools/_geo6_ts.txt
"""
import zipfile, io, sys, os, re, json, datetime

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_ts.txt')
EPRO = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
ZIPG = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
XLSX = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def ts(v):
    try:
        return datetime.datetime.fromtimestamp(int(v) / 1000).strftime('%Y-%m-%d %H:%M:%S')
    except Exception:
        return str(v)


P('=' * 92)
P('一、磁盘文件时间（本地时间）')
P('=' * 92)
for p in (ZIPG, XLSX, EPRO):
    st = os.stat(p)
    P('  %-62s mtime=%s  size=%d' % (os.path.basename(p),
      datetime.datetime.fromtimestamp(st.st_mtime).strftime('%Y-%m-%d %H:%M:%S'), st.st_size))

P('')
P('=' * 92)
P('二、.epru 内部各文档的 updateTime（取最大的若干条 = 最后保存时间）')
P('=' * 92)
z = zipfile.ZipFile(EPRO)
name = [n for n in z.namelist() if n.endswith('.epru')][0]
lines = z.read(name).decode('utf-8', 'replace').split('\n')
rows = []
for l in lines:
    if l.startswith('{"type":"DOCHEAD"'):
        i = l.find('||{')
        try:
            a = json.loads(l[i + 2:].rstrip('|'))
        except Exception:
            continue
        rows.append((a.get('updateTime') or 0, a.get('docType'), a.get('uuid'),
                     (a.get('user') or {}).get('nickname')))
rows.sort(reverse=True)
P('  DOCHEAD %d 条，updateTime 最新的 12 条:' % len(rows))
for u, dt, uu, nick in rows[:12]:
    P('     %s  %-12s uuid=%-24s user=%s' % (ts(u), dt, uu, nick))
P('  ▶ .epru 最后修改时间 = %s' % ts(rows[0][0]))

# 找 PCB 文档的 DOCHEAD
pcb = [r for r in rows if r[1] == 'PCB']
P('  ▶ docType=PCB 的 DOCHEAD %d 条:' % len(pcb))
for u, dt, uu, nick in pcb[:6]:
    P('     %s  uuid=%s' % (ts(u), uu))
other = sorted(set(r[1] for r in rows))
P('  ▶ 全部 docType: %s' % other)

P('')
P('=' * 92)
P('三、Gerber zip / FlyingProbeTesting.json 时间戳')
P('=' * 92)
zg = zipfile.ZipFile(ZIPG)
for i in sorted(zg.infolist(), key=lambda x: x.date_time):
    P('  %-40s %s' % (i.filename, datetime.datetime(*i.date_time).strftime('%Y-%m-%d %H:%M:%S')))
fp = json.loads(zg.read('FlyingProbeTesting.json').decode('utf-8', 'replace'))
P('')
P('  FlyingProbeTesting.json 顶层键: %s' % list(fp.keys()))
P('  lengthUnit=%s  remark=%s' % (fp.get('lengthUnit'), fp.get('remark')))

P('')
P('=' * 92)
P('四、逐位号三方坐标对照（FlyingProbe mil / .epru mil / PickAndPlace mm→mil）')
P('=' * 92)
comps = fp['components']
hdr = [str(v) for v in comps['fields']]
body = comps['rows']
FP = {}
for r in body:
    FP[str(r[1])] = (float(r[3]), float(r[4]), str(r[2]), r[5])

import openpyxl
wb = openpyxl.load_workbook(XLSX, data_only=True)
ws = wb.worksheets[0]
PN = {}
for r in list(ws.iter_rows(values_only=True))[1:]:
    if not r or r[0] is None:
        continue
    mx = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(r[3]))
    my = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(r[4]))
    if mx and my:
        PN[str(r[0])] = (float(mx.group(1)) / 0.0254, float(my.group(1)) / 0.0254, str(r[10]), r[11])

P('  %-7s | %9s %9s %-2s | %9s %9s %-6s | %9s %9s | %s'
  % ('位号', 'FP x', 'FP y', 'L', 'PnP x', 'PnP y', 'L', 'Δx mil', 'Δy mil', 'FP↔PnP 一致?'))
P('  ' + '-' * 104)
diff = []
for k in sorted(set(FP) & set(PN)):
    fx, fy, fl = FP[k][0], FP[k][1], FP[k][2]
    px, py, pl = PN[k][0], PN[k][1], PN[k][2]
    d = ((fx - px) ** 2 + (fy - py) ** 2) ** 0.5
    ok = '是' if d < 0.5 else '★否'
    if d >= 0.5:
        diff.append((k, fx - px, fy - py, d))
    P('  %-7s | %9.2f %9.2f %-2s | %9.2f %9.2f %-6s | %+9.2f %+9.2f | %s'
      % (k, fx, fy, fl, px, py, pl, fx - px, fy - py, ok))
P('')
P('  ▶ FlyingProbe 与 PickAndPlace 坐标不一致的位号 %d 个:' % len(diff))
for k, dx, dy, d in diff:
    P('     %-7s Δx=%+8.2f mil (%+7.3f mm)  Δy=%+8.2f mil (%+7.3f mm)  差 %.2f mil'
      % (k, dx, dx * 0.0254, dy, dy * 0.0254, d))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
