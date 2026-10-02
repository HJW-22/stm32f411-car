import json, zipfile, io, sys, collections, os
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ZIP = r'C:\Users\16117\Documents\LCEDA-Pro\online-projects-backup\Altium_stm32f411校赛小车扩展板_2026-09-24\Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-24-21-15-39.zip'
OUT = r'C:\Users\16117\Desktop\stm32f411-signal-flow'
z = zipfile.ZipFile(ZIP)
epru = [n for n in z.namelist() if n.endswith('.epru')][0]
raw = z.read(epru).decode('utf-8', 'replace')

stream = []
for line in raw.split('\n'):
    line = line.strip()
    if not line:
        continue
    if line.endswith('|'):
        line = line[:-1]
    a, _, b = line.partition('||')
    try:
        to = json.loads(a); d = json.loads(b) if b else None
    except Exception:
        continue
    stream.append((to.get('type'), d))

docmap, cur = {}, None
for t, d in stream:
    if t == 'DOCHEAD':
        cur = {'head': d, 'recs': []}
        docmap[(d or {}).get('uuid')] = cur
        continue
    if cur is not None:
        cur['recs'].append((t, d))

MIL = 0.0254

# ---- U5 封装焊盘孔径 ----
fp = docmap['aa24fef79e35c557']
print('=== U5 封装焊盘尺寸 ===')
holes = collections.Counter()
pads = []
for t, d in fp['recs']:
    if t == 'PAD' and isinstance(d, dict):
        h = d.get('hole') or {}
        dp = d.get('defaultPad') or {}
        holes[(h.get('width'), h.get('height'), dp.get('width'), dp.get('height'), dp.get('padType'))] += 1
        pads.append((str(d.get('num')), float(d.get('centerX')), float(d.get('centerY'))))
for k, v in holes.items():
    hw, hh, pw, ph, pt = k
    print('  孔 %.3f x %.3f mil = %.3f x %.3f mm | 焊盘 %s %.3f x %.3f mil = %.3f x %.3f mm | x%d'
          % (hw or 0, hh or 0, (hw or 0) * MIL, (hh or 0) * MIL, pt, pw or 0, ph or 0,
             (pw or 0) * MIL, (ph or 0) * MIL, v))

hole_mm = max((k[0] or 0) for k in holes) * MIL
print('\n孔径 = %.3f mm' % hole_mm)
print('标准 2.54mm 排针针脚：0.64 x 0.64 mm 方针，对角线 0.905 mm')
print('单孔径向净间隙 = (%.3f - 0.905) / 2 = %.4f mm' % (hole_mm, (hole_mm - 0.905) / 2))
print('累计偏差 0.380 mm -> 中心对齐时两端各偏 %.3f mm' % (0.380 / 2))
print('结论: %s' % ('勉强可插但很紧' if (hole_mm - 0.905) / 2 > 0.19 else '插不进去'))

# ---- 生成对插校验表 ----
SYM = '9f45b1f0af9017ea'
sym = docmap[SYM]
groups = collections.OrderedDict()
for t, d in sym['recs']:
    if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
        groups.setdefault(d['parentId'], {})[d.get('key')] = d.get('value')
pins = [d for t, d in sym['recs'] if t == 'PIN' and isinstance(d, dict)]
name_by_num = {}
for g, p in zip(groups.values(), pins):
    name_by_num[str(g.get('Pin Number'))] = g.get('Pin Name')

# 网络
pcb = docmap[[u for u, dd in docmap.items() if dd['head'].get('docType') == 'PCB'][0]]
U5NET = {}
curg = None
for t, d in pcb['recs']:
    if t == 'COMPONENT':
        curg = {'pads': [], 'attrs': {}}
    elif curg is not None:
        if t == 'PAD_NET':
            curg['pads'].append(d.get('padNet') if isinstance(d, dict) else None)
        elif t == 'ATTR' and isinstance(d, dict) and d.get('key'):
            curg['attrs'][d['key']] = d.get('value')
            if curg['attrs'].get('Designator') == 'U5':
                U5NET = dict(zip(
                    [str(x.get('num')) for tt, x in fp['recs'] if tt == 'PAD'],
                    curg['pads']))

# 物理位置
colx = sorted(set(round(p[1], 4) for p in pads))
pos = {}
for ci, cx in enumerate(colx):
    col = sorted([p for p in pads if round(p[1], 4) == cx], key=lambda p: -p[2])
    for ri, (num, x, y) in enumerate(col):
        pos[num] = ('左列' if ci == 0 else '右列', ri + 1, y)

USED = {
    'PA0': '左电机 IN1 · TIM2_CH1', 'PA1': '左电机 IN2 · TIM2_CH2',
    'PA2': '右电机 IN1 · TIM2_CH3', 'PA3': '右电机 IN2 · TIM2_CH4',
    'PA4': '循迹 OUT ← ADC1_IN4', 'PA5': '循迹 AD0 → 输出',
    'PA6': '循迹 AD1 → 输出', 'PA7': '循迹 AD2 → 输出',
    'PB0': 'ADC_KEY · ADC1_IN8', 'PB1': 'BAT_ADC · ADC1_IN9',
    'PB2': 'WS2812B DIN', 'PB10': '蜂鸣器',
    'PB4': '左编码器 A · TIM3_CH1', 'PB5': '左编码器 B · TIM3_CH2',
    'PB6': '右编码器 A · TIM4_CH1', 'PB7': '右编码器 B · TIM4_CH2',
    'PB8': 'I2C1_SCL', 'PB9': 'I2C1_SDA',
    'PB12': 'LCD CS', 'PB13': 'LCD SCK · SPI2', 'PB14': 'LCD DC',
    'PB15': 'LCD MOSI · SPI2', 'PA8': 'LCD RES',
    'PA9': '蓝牙 USART1_TX', 'PA10': '蓝牙 USART1_RX',
    'PA11': 'ESP USART6_TX', 'PA12': 'ESP USART6_RX', 'PA15': 'ESP_RST',
    'PB3': 'CN4.6 备用', 'PC13': 'H3.3（板载 LED）',
    'PC14': 'H3.1（LSE 晶振）', 'PC15': 'H3.2（LSE 晶振）',
    'R': '复位 SW2', 'VBAT': '后备电源', '3V3': '电源 3.3V',
    'GND': '地', '5V': '电源 5V',
}

lines = []
lines.append('# U5 对插校验表 —— 封装物理位置 ↔ 引脚')
lines.append('')
lines.append('拿这张表对着 WeAct 开发板丝印逐个核一遍即可。')
lines.append('')
lines.append('**物理位置**：把开发板 USB-C 朝上、元件面朝自己，左列从最上面数起 / 右列从最上面数起。')
lines.append('')
lines.append('| 物理位置 | 焊盘号 | 丝印名 | WeAct 脚号 | 本板网络 | 本板用途 |')
lines.append('|---|---:|---|---:|---|---|')

rows = []
for num in sorted(name_by_num, key=lambda n: int(n)):
    nm = name_by_num[num]
    side, idx, y = pos.get(num, ('?', 0, 0))
    w = num
    net = U5NET.get(num) or ''
    use = USED.get(nm, '')
    rows.append((0 if side == '左列' else 1, idx, side, num, nm, w, net, use))

for side_i, idx, side, num, nm, w, net, use in sorted(rows):
    lines.append('| %s 第 %d 个 | %s | **%s** | %s | `%s` | %s |'
                 % (side, idx, num, nm, w, net, use))

open(os.path.join(OUT, 'U5对插校验表.md'), 'w', encoding='utf-8').write('\n'.join(lines))
print('\n已生成 U5对插校验表.md（%d 行）' % len(lines))
print('\n=== 关键引脚抽查（拿去核开发板丝印）===')
for num in ['1', '21', '40', '20', '18', '19', '38', '39', '6', '26', '14', '34', '36', '16']:
    side, idx, y = pos.get(num, ('?', 0, 0))
    print('   焊盘 %-3s = %s第%-2d个  丝印 %-5s  WeAct脚 %-3s  网络 %s'
          % (num, side, idx, name_by_num.get(num), num, U5NET.get(num) or '—'))
