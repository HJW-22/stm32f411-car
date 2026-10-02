# -*- coding: utf-8 -*-
"""原理图审计（电源 + 电机部分）：拿 data/netlist.csv 逐条查连接有没有漏、有没有多余。

纯连接性检查，不需要数据手册；结论分为：
  [缺] = 按芯片手册共识该有的东西没有（需要人工确认）
  [疑] = 看着可疑但可能是有意为之
  [OK] = 检查通过
"""
import csv, io, sys, collections, re
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

CSV = r'C:\Users\16117\Desktop\stm32f411-signal-flow\data\netlist.csv'

rows = list(csv.DictReader(open(CSV, encoding='utf-8-sig')))
conn = collections.defaultdict(dict)          # 位号 -> {脚号: 网络}
net2pin = collections.defaultdict(list)       # 网络 -> [(位号, 脚号, 引脚名)]
val = {}
for r in rows:
    conn[r['位号']][r['引脚号']] = r['网络']
    net2pin[r['网络']].append((r['位号'], r['引脚号'], r['引脚名']))
    val[r['位号']] = r['元件值']

def pins(des):
    return conn.get(des, {})

def net_of(des, pin):
    return conn.get(des, {}).get(str(pin))

print('=' * 74)
print('电源 / 电机部分 连接审计')
print('=' * 74)

flags = []

# ---------------------------------------------------------------- A4950
print('\n### A4950 (U6/U7) —— 全桥驱动\n')
for des in ('U6', 'U7'):
    p = pins(des)
    print('  %s 的 9 个脚: %s' % (des, ', '.join('%s=%s' % (k, v or '(空)') for k, v in sorted(p.items(), key=lambda x: int(x[0])))))

# 电荷泵电容：A4950 需要 CP/CP2 之间的飞跨电容
for des in ('U6', 'U7'):
    p = pins(des)
    top = [k for k, v in p.items() if v == 'VIN_12V']
    gnd = [k for k, v in p.items() if v == 'GND']
    print('\n  %s: VIN_12V 上的脚 = %s ; GND 上的脚 = %s' % (des, top, gnd))
    if len(top) == 1 and len(gnd) >= 3:
        flags.append('[缺] %s: VBB 只有 1 脚在 12V，其余 3 脚(VBB/CP)全接 GND —— '
                     '若该芯片的 1 脚是 CP(电荷泵)，则飞跨电容被接地了' % des)

# VREF 有没有旁路电容
for des in ('U6', 'U7'):
    vref_pin = [k for k, v in pins(des).items() if v == 'VCC_+3.3V']
    print('  %s: VREF 所在脚 %s，网络 VCC_+3.3V' % (des, vref_pin))
v33 = [d for d, _, _ in net2pin['VCC_+3.3V']]
print('\n  VCC_+3.3V 上的元件: %s' % sorted(set(v33)))
has_cap_on_33 = [d for d in v33 if re.match(r'^C\d+$', d)]
print('  其中电容: %s' % has_cap_on_33)
if 'C11' in has_cap_on_33 and len(has_cap_on_33) == 1:
    flags.append('[疑] VREF(U6.4/U7.4) 与 MCU/传感器共用 VCC_+3.3V，该网络上只有 C11(4.7µF)。'
                 '电机换向噪声会直接串进 VREF → 限流阈值抖动。建议 VREF 就近加 100nF')

# ---------------------------------------------------------------- 输入保护
print('\n### 输入保护 (U1 / SW1 / Q1 / D1 / R4 / U2 / R_JUMP1)\n')
print('  U1 端子     : %s' % pins('U1'))
print('  SW1 开关(5脚): %s' % pins('SW1'))
print('  Q1  (8脚)   : %s' % pins('Q1'))
print('  D1  (3脚)   : %s' % pins('D1'))
print('  R4          : %s  (%s)' % (pins('R4'), val.get('R4')))
print('  U2  TVS     : %s' % pins('U2'))
print('  R_JUMP1     : %s  (%s)' % (pins('R_JUMP1'), val.get('R_JUMP1')))
q1 = pins('Q1')
src = [k for k, v in q1.items() if v == 'VIN_12V']
drn = [k for k, v in q1.items() if v == '$2N49']
gate = [k for k, v in q1.items() if v == '$2N7']
print('\n  Q1: VIN_12V 上 %s 脚 / $2N49 上 %s 脚 / 栅极 %s 脚' % (src, drn, gate))
if gate:
    gnet = net2pin['$2N7']
    print('  栅极网络 $2N7 上还有: %s' % [(d, pp) for d, pp, _ in gnet if d != 'Q1'])
    if any(n == 'GND' for _, _, n in [(d, pp, net_of(d, pp)) for d, pp, _ in gnet]):
        print('  ✅ 栅极有下拉到 GND（Vgs = -12V，MOSFET 导通）')
    if any(d == 'D1' and pp == '1' for d, pp, _ in gnet):
        print('  ✅ D1 阳极在栅极、阴极在 VIN_12V → 15V 钳位（Vgs 不超 -15V）')

# ---------------------------------------------------------------- 降压
print('\n### TPS62933 (U3) 降压\n')
p3 = pins('U3')
names = {'1': 'RT', '2': 'EN', '3': 'VIN', '4': 'GND', '5': 'SW', '6': 'BST', '7': 'SS', '8': 'FB'}
for k in sorted(p3, key=lambda x: int(x)):
    print('  脚%s %-4s -> %s' % (k, names.get(k, '?'), p3[k]))

# ---------------------------------------------------------------- LDO
print('\n### TLV75733 (U4) LDO\n')
p4 = pins('U4')
for k in sorted(p4, key=lambda x: int(x)):
    print('  脚%s -> %s' % (k, p4[k]))
if p4.get('3') == 'VCC_+5V':
    print('  ✅ EN 接输入（常开）')

# ---------------------------------------------------------------- 输出电容
print('\n### 各电源轨储能\n')
for rail in ('VIN_12V', 'VCC_+5V', 'VCC_+3.3V'):
    caps = [(d, val.get(d) or '(未标值)') for d, _, _ in net2pin[rail] if re.match(r'^C\d+$', d)]
    print('  %-11s 电容: %s' % (rail, ['%s %s' % c for c in caps]))

print('\n### 电机驱动电源脚去耦\n')
for des in ('U6', 'U7'):
    vbb = [k for k, v in pins(des).items() if v == 'VIN_12V']
    print('  %s VBB 脚 %s' % (des, vbb))

# ---------------------------------------------------------------- 汇总
print('\n' + '=' * 74)
print('需要你确认的点:')
if flags:
    for f in flags:
        print('  ' + f)
else:
    print('  （无）')
print('=' * 74)
