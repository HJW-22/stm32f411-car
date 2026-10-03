# -*- coding: utf-8 -*-
"""_geo6_pnp.py —— 解析 PickAndPlace_PCB1_2026_09_26.xlsx（18:55 定稿贴片坐标）。

产出 tools/_geo6_pnp.txt：
  * 全元件表：位号 / Device / 封装 / Mid X / Mid Y / 旋转 / 层 / Pins / SMD / 值
  * 顶层 / 底层 分组汇总
  * 重点位号（U5/U6/U7/U8/CN1-CN4/LCD1/U9/H1/SW2-SW6/Q1 等）单独列出
  * 按 x 排序的"车头/车尾"朝向判断辅助表
"""
import os, io, sys, re
import openpyxl

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '_geo6_pnp.txt')
XLSX = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'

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
    m = re.match(r'^\s*(-?[\d.]+)\s*mm\s*$', str(v))
    return float(m.group(1)) if m else None


wb = openpyxl.load_workbook(XLSX, data_only=True)
ws = wb.worksheets[0]
rows = list(ws.iter_rows(values_only=True))
hdr = [str(c).strip() if c is not None else '' for c in rows[0]]
P('=' * 96)
P('一、PickAndPlace 原始表')
P('=' * 96)
P('  文件: %s' % XLSX)
P('  mtime: %s' % __import__('datetime').datetime.fromtimestamp(os.path.getmtime(XLSX)).strftime('%Y-%m-%d %H:%M:%S'))
P('  工作表: %s   行数(含表头): %d   列数: %d' % (ws.title, ws.max_row, ws.max_column))
P('  表头: %s' % ' | '.join(hdr))

idx = {h: i for i, h in enumerate(hdr)}
comp = []
for r in rows[1:]:
    if not r or r[0] is None:
        continue
    d = {h: r[i] for h, i in idx.items()}
    comp.append(d)

P('')
P('  解析到元件 %d 个' % len(comp))

lay = {}
for c in comp:
    lay[c['Layer']] = lay.get(c['Layer'], 0) + 1
P('  层分布: %s' % '  '.join('%s=%d' % (k, v) for k, v in sorted(lay.items())))

# ---------- 全表 ----------
P('')
P('=' * 96)
P('二、全元件表（按位号排序）')
P('=' * 96)
P('  %-6s %-26s %-9s %-9s %-6s %-4s %-4s %-5s %s'
  % ('位号', '器件/值', 'Mid X mm', 'Mid Y mm', '旋转°', '层', 'Pins', 'SMD', '封装'))
P('  ' + '-' * 150)


def srt(k):
    m = re.match(r'^([A-Za-z_]+)(\d+)', str(k))
    return (m.group(1), int(m.group(2))) if m else (str(k), 0)


for c in sorted(comp, key=lambda c: srt(c['Designator'])):
    P('  %-6s %-26s %9.3f %9.3f %6s %-4s %-4s %-5s %s'
      % (c['Designator'], str(c.get('Comment') or c.get('Name') or c.get('Device'))[:26],
         num(c['Mid X']) or 0, num(c['Mid Y']) or 0, c['Rotation'],
         c['Layer'], c['Pins'], c['SMD'], c['Footprint']))

# ---------- 分组 ----------
P('')
P('=' * 96)
P('三、按层分组')
P('=' * 96)
for L, tag in (('T', '顶层 Top'), ('B', '底层 Bottom')):
    sub = [c for c in comp if c['Layer'] == L]
    P('')
    P('  [%s] %d 个元件: %s' % (tag, len(sub), ', '.join(sorted((c['Designator'] for c in sub), key=srt))))

# ---------- 重点位号 ----------
P('')
P('=' * 96)
P('四、重点位号详情')
P('=' * 96)
KEY = ['U8', 'U9', 'U5', 'U6', 'U7', 'U1', 'U2', 'U3', 'U4',
       'CN1', 'CN2', 'CN3', 'CN4', 'LCD1', 'H1', 'Q1',
       'SW1', 'SW2', 'SW3', 'SW4', 'SW5', 'SW6', 'LED1', 'LED2', 'LED3']
P('  %-6s %-24s %9s %9s %6s %-4s %-4s %s' % ('位号', '器件/值', 'Mid X mm', 'Mid Y mm', '旋转°', '层', 'Pins', '封装'))
P('  ' + '-' * 130)
found = set()
for k in KEY:
    for c in comp:
        if str(c['Designator']).upper() == k:
            found.add(k)
            P('  %-6s %-24s %9.3f %9.3f %6s %-4s %-4s %s'
              % (c['Designator'], str(c.get('Comment') or c.get('Device'))[:24],
                 num(c['Mid X']) or 0, num(c['Mid Y']) or 0, c['Rotation'],
                 c['Layer'], c['Pins'], c['Footprint']))
miss = [k for k in KEY if k not in found]
if miss:
    P('  ⚠ 表中未找到: %s' % ', '.join(miss))

# ---------- 朝向辅助 ----------
P('')
P('=' * 96)
P('五、"车头/车尾"朝向辅助：全元件按 X 排序（左→右）')
P('=' * 96)
P('  板框 x 范围: -6.339 ~ 85.000 mm（左侧凸出块在最左）')
P('  %-6s %-22s %9s %9s %-4s %s' % ('位号', '器件/值', 'X mm', 'Y mm', '层', '相对板宽位置'))
P('  ' + '-' * 120)
for c in sorted(comp, key=lambda c: num(c['Mid X']) or 0):
    x = num(c['Mid X']) or 0
    pct = (x - (-6.339)) / (85.000 - (-6.339)) * 100
    P('  %-6s %-22s %9.3f %9.3f %-4s %5.1f%%  %s'
      % (c['Designator'], str(c.get('Comment') or c.get('Device'))[:22], x, num(c['Mid Y']) or 0,
         c['Layer'], pct, '#' * int(pct / 4)))

P('')
P('  连通模块分组（X 建议，仅坐标推断，不代表电气连接）:')
groups = {'CN1-CN4/LCD1/U5/U6/U7/U8/U9': ['CN1', 'CN2', 'CN3', 'CN4', 'LCD1', 'U5', 'U6', 'U7', 'U8', 'U9'],
          '电源链 U1-U4/Q1': ['U1', 'U2', 'U3', 'U4', 'Q1'],
          '按键 SW2-SW6/H1': ['SW2', 'SW3', 'SW4', 'SW5', 'SW6', 'H1']}
for g, ks in groups.items():
    xs = []
    for k in ks:
        for c in comp:
            if str(c['Designator']).upper() == k:
                xs.append((k, num(c['Mid X']) or 0, num(c['Mid Y']) or 0, c['Layer']))
    if xs:
        P('    %-34s %s' % (g, '  '.join('%s(%.1f,%.1f,%s)' % t for t in sorted(xs, key=lambda t: t[1]))))

with open(OUT, 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] %s' % OUT)
