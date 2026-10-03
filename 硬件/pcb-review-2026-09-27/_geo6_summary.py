# -*- coding: utf-8 -*-
"""_geo6_summary.py —— 汇总最终报告要用的关键数字（做一次自查，防手抄错）。"""
import io, sys, os, json, math, re, zipfile

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_summary.txt')
buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)

MM2MIL = 1 / 0.0254
ZIP = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\Gerber_PCB1_2026-09-26.zip'
z = zipfile.ZipFile(ZIP)

P('=== A. 板框 ===')
gko = z.read('Gerber_BoardOutlineLayer.GKO').decode('utf-8', 'replace')
# 板框是"线宽 0.254 的折线"：D01(画)+D02(定位) 顶点都要算，否则右/下会少 0.127
pts = [(float(a) * 1e-5, float(b) * 1e-5) for a, b in re.findall(r'X(-?\d+)Y(-?\d+)D0?[12]', gko)]
xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
w, h = max(xs) - min(xs), max(ys) - min(ys)
P('  顶点 %d 个（含 D02 定位点，与 _drill.py / _geo6_board.py 口径一致）' % len(pts))
P('  bbox x[%.5f,%.5f] y[%.5f,%.5f]' % (min(xs), max(xs), min(ys), max(ys)))
P('  宽 %.5f mm = %.2f mil ; 高 %.5f mm = %.2f mil' % (w, w * MM2MIL, h, h * MM2MIL))
P('  面积 %.1f mm²' % (w * h))
P('  右侧/上下圆角: 右下角 R2.5 圆弧，四角外扩 0.127（板框线宽 0.254）')

P('')
P('=== B. 安装孔 / 孔距 ===')
pth = z.read('Drill_PTH_Through.DRL').decode('utf-8', 'replace')
body = pth.split('\n%\n', 1)[1]
cur, holes = None, {}
for l in body.split('\n'):
    l = l.strip()
    m = re.fullmatch(r'T0*(\d+)', l)
    if m:
        cur = int(m.group(1)); holes.setdefault(cur, []); continue
    m = re.fullmatch(r'X(-?[\d.]+)Y(-?[\d.]+)', l)
    if m and cur:
        holes[cur].append((float(m.group(1)), float(m.group(2))))
mt = holes[14]
P('  ⌀3.2004 安装孔 %d 个: %s' % (len(mt), mt))
sx = sorted(set(round(p[0], 3) for p in mt)); sy = sorted(set(round(p[1], 3) for p in mt))
P('  X 间距 %.4f mm = %.2f mil' % (sx[-1] - sx[0], (sx[-1] - sx[0]) * MM2MIL))
P('  Y 间距 %.4f mm = %.2f mil' % (sy[-1] - sy[0], (sy[-1] - sy[0]) * MM2MIL))
P('  对角 %.4f mm = %.2f mil' % (math.hypot(sx[-1] - sx[0], sy[-1] - sy[0]),
                                 math.hypot(sx[-1] - sx[0], sy[-1] - sy[0]) * MM2MIL))
P('  孔心距板左边缘 %.3f mm / 右边缘 %.3f mm' % (sx[0] - min(xs), max(xs) - sx[-1]))
P('  孔心距板下边缘 %.3f mm / 上边缘 %.3f mm' % (sy[0] - min(ys), max(ys) - sy[-1]))
P('  孔总数: PTH=%d' % sum(len(v) for v in holes.values()))
via = z.read('Drill_PTH_Through_Via.DRL').decode('utf-8', 'replace')
vb = via.split('\n%\n', 1)[1]
P('  孔总数: VIA=%d' % len(re.findall(r'^X-?[\d.]+Y-?[\d.]+$', vb, re.M)))

npth = z.read('Drill_NPTH_Through.DRL').decode('utf-8', 'replace')
P('  NPTH %s' % re.findall(r'X(-?[\d.]+)Y(-?[\d.]+)', npth))
P('  NPTH 尺寸 %s' % re.findall(r'Hole size \d+ = ([\d.]+)', npth))

P('')
P('=== C. PickAndPlace 层分布 / 重点位号 ===')
import openpyxl
wb = openpyxl.load_workbook(r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx', data_only=True)
ws = wb.worksheets[0]
rows = list(ws.iter_rows(values_only=True))
P('  行数(含表头) %d' % len(rows))
data = rows[1:]
P('  层分布: T=%d B=%d' % (sum(1 for r in data if r[10] == 'T'), sum(1 for r in data if r[10] == 'B')))
P('  底层元件: %s' % [r[0] for r in data if r[10] == 'B'])
P('  %-7s %-28s %10s %10s %8s %-3s %-5s' % ('位号', '器件/值', 'X mm', 'Y mm', '旋转', '层', 'Pins'))
for r in data:
    if str(r[0]) in ('U5', 'U6', 'U7', 'U8', 'U9', 'U10', 'CN1', 'CN2', 'CN3', 'CN4', 'LCD1', 'H1',
                     'Q1', 'SW1', 'SW2', 'SW6', 'U1', 'H2', 'H3'):
        P('  %-7s %-28s %10s %10s %8s %-3s %-5s'
          % (r[0], str(r[13] or r[1])[:28], str(r[3]).replace('mm', ''), str(r[4]).replace('mm', ''),
             r[11], r[10], r[9]))

P('')
P('=== D. 元件数 / 网络数（来自 data/bom.csv, data/netlist.csv，只读不写）===')
import csv
b = list(csv.reader(open(r'C:\Users\16117\Desktop\Harness\硬件\data\bom.csv', encoding='utf-8')))
P('  bom.csv 元件 %d 个' % (len(b) - 1))
try:
    n = list(csv.reader(open(r'C:\Users\16117\Desktop\Harness\硬件\data\netlist.csv', encoding='utf-8')))
    P('  netlist.csv 行数 %d（含表头）' % len(n))
    nets = set(r[0] for r in n[1:] if r)
    P('  netlist.csv 不同网络名 %d 个' % len(nets))
except Exception as e:
    P('  netlist.csv 读取失败: %r' % e)

P('')
P('=== E. 铜层 / 铺铜 ===')
for lay, gn in ((1, 'Gerber_TopLayer.GTL'), (2, 'Gerber_BottomLayer.GBL')):
    t = z.read(gn).decode('utf-8', 'replace')
    nfill = len(re.findall(r'^G36\*', t, re.M))
    P('  %s: G36 填充区 %d 块' % (gn, nfill))
P('  板面 %.1f mm²' % (w * h))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
