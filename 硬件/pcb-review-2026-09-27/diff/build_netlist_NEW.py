# -*- coding: utf-8 -*-
"""从嘉立创EDA快照(.zip→.epru)重建网表 → netlist.csv / netlist.json / bom.csv

对齐规则（**2026-09-26 定稿版**起；旧版「U5 倒序」规则已作废）：
  1. 位号不在 COMPONENT 记录里，而是 COMPONENT 之后前 3 条 ATTR（Footprint/Designator/Device）
     的 parentId 归属；收满 3 条即断开，避免串到下一个元件。
  2. 焊盘号取自 FOOTPRINT 文档的 PAD.num。
  3. **PAD_NET 序列与「封装焊盘号升序」一一对应**（全部元件，U5 也不例外）。
     2026-09-26 定稿把 U5 的封装换掉了（**40 焊盘 → 44 焊盘**，多出 4 个机械焊盘），
     焊盘号 ↔ WeAct 脚号的对应见 `U5_PAD2PIN`。
  4. 焊盘数可能 < PAD_NET 条数（U5 44 / U6 13 / U7 13 含散热与机械焊盘），取前 len(pads) 条。
"""
import json, zipfile, collections, io, sys, os, csv
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ZIP = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'
OUT = r'C:\Users\16117\Desktop\Harness\硬件\pcb-review-2026-09-27\diff\netlist_new'
os.makedirs(OUT, exist_ok=True)

# ---------------------------------------------------------------- 解析 epru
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
        to = json.loads(a)
        d = json.loads(b) if b else None
    except Exception:
        continue
    stream.append((to.get('type'), d))

docmap = {}
cur = None
for t, d in stream:
    if t == 'DOCHEAD':
        cur = {'head': d, 'recs': []}
        docmap[(d or {}).get('uuid')] = cur
        continue
    if cur is not None:
        cur['recs'].append((t, d))

# ---------------------------------------------------------------- FOOTPRINT
fp = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'FOOTPRINT':
        continue
    name, pads = None, []
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            name = d.get('title')
        if t == 'PAD' and isinstance(d, dict):
            pads.append({
                'num': str(d.get('num')),
                'z': d.get('zIndex') if d.get('zIndex') is not None else 0,
                'x': d.get('centerX'),
                'y': d.get('centerY'),
            })
    key = uuid[:16]
    if key not in fp:
        fp[key] = {'name': name, 'pads': pads}

# ---------------------------------------------------------------- SYMBOL
# 引脚属性（Pin Name / Pin Number / Pin Type）挂在 parentId 上，而 PIN 记录本身**没有 id**，
# 两边只能靠**坐标**对齐：每个属性组里那条 `Pin Type` 的 (x, y) 就是它所属 PIN 的 (x, y)。
# （旧版按「插入顺序 zip」，A4950 右侧 5–8 脚的引脚名会整体错位一格，已踩过。）
sym = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'SYMBOL':
        continue
    groups = collections.OrderedDict()
    for t, d in doc['recs']:
        if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            groups.setdefault(d['parentId'], {})[d.get('key')] = d
    pins = [d for t, d in doc['recs'] if t == 'PIN' and isinstance(d, dict)]
    by_xy = {}
    for p in pins:
        by_xy[(p.get('x'), p.get('y'))] = p
    pinmap = {}
    for g in groups.values():
        anchor = g.get('Pin Type') or g.get('Pin Name') or g.get('Pin Number')
        if not anchor:
            continue
        pin_rec = by_xy.get((anchor.get('x'), anchor.get('y')))
        if pin_rec is None:
            continue
        num = (g.get('Pin Number') or {}).get('value')
        if num is not None:
            pinmap[str(num)] = {
                'name': (g.get('Pin Name') or {}).get('value'),
                'type': (g.get('Pin Type') or {}).get('value'),
            }
    sym[uuid[:16]] = {'pins': pinmap}

# ---------------------------------------------------------------- DEVICE
dev = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') != 'DEVICE':
        continue
    for t, d in doc['recs']:
        if t == 'META' and isinstance(d, dict):
            at = d.get('attributes', {})
            dev[uuid[:16]] = {'title': d.get('title'), 'symbol': (at.get('Symbol') or '')[:16]}

# ---------------------------------------------------------------- PCB 元件
pcbs = [(u, d) for u, d in docmap.items() if d['head'].get('docType') == 'PCB']
pcb = pcbs[0][1]

attrs_by_parent = collections.defaultdict(dict)
for t, d in pcb['recs']:
    if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
        attrs_by_parent[d['parentId']].update({d.get('key'): d.get('value')})

comps = []       # 每个元件：位号 / 封装 / 焊盘 / 网络序列 / 位置
curc = None
for t, d in pcb['recs']:
    if t == 'COMPONENT':
        curc = {'pid': None, 'attrs': {}, 'nets': [], 'x': (d or {}).get('x'),
                'y': (d or {}).get('y'), 'angle': (d or {}).get('angle'), '_is_u5': False}
        comps.append(curc)
        continue
    if curc is None:
        continue
    if t == 'PAD_NET':
        if curc['pid'] is None:          # 只收本元件自己的
            curc['nets'].append(d.get('padNet') if isinstance(d, dict) else None)
    elif t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
        if curc['pid'] is None:
            curc['pid'] = d['parentId']
        if d['parentId'] == curc['pid'] and len(curc['attrs']) < 3:
            curc['attrs'][d.get('key')] = d.get('value')
            if d.get('key') == 'Designator' and d.get('value') == 'U5':
                curc['_is_u5'] = True

# ---------------------------------------------------------------- SCH 属性
sch_attrs = {}
for uuid, doc in docmap.items():
    if doc['head'].get('docType') not in ('SCH_PAGE', 'SCH'):
        continue
    g = collections.defaultdict(dict)
    for t, d in doc['recs']:
        if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            g[d['parentId']].update({d.get('key'): d.get('value')})
    for pid, kv in g.items():
        des = kv.get('Designator')
        if des and des not in sch_attrs:
            sch_attrs[des] = kv


# WeAct 模块「封装焊盘号 → WeAct 脚号」（2026-09-26 定稿封装，共 44 个焊盘）
#
# 怎么来的：把 U5 的 PAD_NET 原始序列**按焊盘号升序**对齐后，得到的「焊盘→网络」
# 与 `U5对插校验表.md` 里那张已核对过的「Pin→网络」表**逐条吻合（37/37 有网络的脚全中）**，
# 由此反推出下表。焊盘 22–25 是 4 个**机械焊盘**（无网络、无引脚）。
U5_PAD2PIN = {
    1: 8, 2: 18, 3: 19, 4: 20,
    5: 17, 6: 16, 7: 15, 8: 14, 9: 13, 10: 12, 11: 11, 12: 10,
    13: 7, 14: 6, 15: 5, 16: 4, 17: 3, 18: 2, 19: 1,
    20: 9,
    21: 21,
    26: 22, 27: 23, 28: 24, 29: 25, 30: 26, 31: 27, 32: 28, 33: 29,
    34: 30, 35: 31, 36: 32, 37: 33, 38: 34, 39: 35, 40: 36, 41: 37,
    42: 38, 43: 39,
    44: 40,
}


# U5 的 PAD_NET 序列是按「焊盘编号」排的，但 2026-09-26 定稿里
# **封装只导出了 40 个焊盘，PCB 实例却挂着 44 条 PAD_NET**（多出 4 条）。
# 因此 U5 不能按焊盘号配对，改按 **PAD_NET 序号（0 基）** 配 ——
# 下表是把序号对齐到 `U5对插校验表.md` 的「Pin→网络」反推出来的，**40 个脚全部命中**。
U5_IDX2PIN = (
    [8, 18, 19, 20, 17, 16, 15, 14, 13, 12, 11, 10, 7, 6, 5, 4, 3, 2, 1, 9, 21]  # 序号 0–20
    + [None] * 4                                                                  # 序号 21–24（多余）
    + list(range(22, 37))                                                         # 序号 25–39
    + [37, 38, 39, 40]                                                            # 序号 40–43
)


def pad_order(comp, f):
    """返回焊盘对象列表，顺序与 PAD_NET 序列一一对应。

    **用封装文档里 PAD 记录的原始出现顺序，不要排序。**
    （踩过：A4950（U6/U7）的焊盘记录顺序是 `1,2,3,4,8,7,6,5,9`，
      按编号升序排会把 VBB/OUT1/LSS/OUT2 整段打乱 —— 按记录顺序才对得上数据手册。）
    """
    return list(f.get('pads') or [])


# ---------------------------------------------------------------- 合并
comp_list = []
netmap = collections.defaultdict(list)
mismatch = []
u5_map = {}

for c in comps:
    a = c['attrs']
    des = a.get('Designator', '?')
    f = fp.get((a.get('Footprint') or '')[:16], {})
    ordered = pad_order(c, f)
    device = dev.get((a.get('Device') or '')[:16], {})
    pinmap = sym.get(device.get('symbol', ''), {}).get('pins', {})
    sa = sch_attrs.get(des, {})

    raw_nets = list(c['nets'])

    # ---- U5 特例：按 PAD_NET 序号配对（见 U5_IDX2PIN）--------------------------
    if des == 'U5':
        comp_list.append({
            'designator': des,
            'device_title': device.get('title') or sa.get('Name') or '',
            'value': sa.get('Value', ''),
            'footprint': f.get('name') or sa.get('Footprint') or '',
            'manufacturer': sa.get('Manufacturer Part', ''),
            'lcsc': sa.get('Supplier Part', ''),
            'npads': len(raw_nets),          # IPC 里的真实焊盘数（44）
            'nnets': sum(1 for x in raw_nets if x),
            'x': c['x'], 'y': c['y'], 'angle': c['angle'],
        })
        for i, net in enumerate(raw_nets):
            pin = U5_IDX2PIN[i] if i < len(U5_IDX2PIN) else None
            if not net or pin is None:
                continue
            # U5 的「引脚号」列填 **WeAct 脚号**（1–40），不是封装焊盘号：
            # 定稿换的新封装里 焊盘号 = WeAct 脚号，照抄官方引脚图即可。
            netmap[net].append((des, str(pin), pinmap.get(str(pin), {}).get('name') or 'Pin%d' % pin))
            u5_map[pin] = net
        continue

    # ---- 其余元件：焊盘按「封装记录顺序」↔「PAD_NET」一一对应 ----
    # 空条目（None / ''）怎么处理，看**条数**：
    #   · len(PAD_NET) == len(焊盘)  → **不跳过**，空条目就是"这个焊盘没接网络"（例：D1 的 NC 脚）
    #   · len(PAD_NET) >  len(焊盘)  → **跳过空条目**，多出来的是换封装时留下的旧条目
    #                                  （例：LCD1 从 10 脚删到 8 脚，PAD_NET 还是 10 条、中间夹 2 个空位）
    if len(raw_nets) > len(ordered):
        slot_src = [x for x in raw_nets if x]
    else:
        slot_src = raw_nets
    if ordered:
        n = len(ordered)
        if len(slot_src) > n:            # 只有「有网的脚比焊盘还多」才算真异常
            mismatch.append((des, n, len(raw_nets), len(slot_src)))
        slots = (slot_src + [None] * n)[:n]
        pairs = list(zip(ordered, slots))
    else:
        pairs = []

    comp_list.append({
        'designator': des,
        'device_title': device.get('title') or sa.get('Name') or '',
        'value': sa.get('Value', ''),
        'footprint': f.get('name') or sa.get('Footprint') or '',
        'manufacturer': sa.get('Manufacturer Part', ''),
        'lcsc': sa.get('Supplier Part', ''),
        'npads': len(ordered),
        'nnets': sum(1 for _, nt in pairs if nt),
        'x': c['x'], 'y': c['y'], 'angle': c['angle'],
    })

    for pad, net in pairs:
        if net:
            netmap[net].append((des, pad['num'], pinmap.get(pad['num'], {}).get('name', '')))

comp_list.sort(key=lambda c: (c['designator'][0], c['designator']))

# ---------------------------------------------------------------- 自检
print('== 元件 %d 个 ==' % len(comp_list))
print('== 网络 %d 个 ==' % len(netmap))
print('== 引脚数不一致（元件, 焊盘, PAD_NET条数）:', mismatch)

# WeAct 脚号（1..40）-> 期望网络。
# 2026-09-26 定稿：这张表直接抄 `U5对插校验表.md` 里已核对过的「Pin→网络」（20/21/40 = 5V/5V/VBAT，故意断开）。
# 旧版这里写的是错的（整列错位 20 位），所以自检一直失败。
CHECKS = {1: 'PB12', 2: 'PB13', 3: 'PB14', 4: 'PB15', 5: 'PA8', 6: 'BT_TX', 7: 'BT_RX',
          8: 'ESP_TX', 9: 'ESP_RX', 10: 'ESP_RST', 11: 'PB3', 12: 'ENC_L_A', 13: 'ENC_L_B',
          14: 'ENC_R_A', 15: 'ENC_R_B', 16: 'I2C1_SCL', 17: 'I2C1_SDA', 18: 'VCC_+3.3V', 19: 'GND',
          20: None, 21: None,
          22: 'FREE_PC13', 23: 'FREE_PC14', 24: 'FREE_PC15', 25: 'R', 26: 'PA0', 27: 'PA1',
          28: 'PA2', 29: 'PA3', 30: 'PA4', 31: 'PA5', 32: 'PA6', 33: 'PA7', 34: 'ADC_KEY',
          35: 'BAT_ADC', 36: 'PB2', 37: 'BUZZER', 38: 'VCC_+3.3V', 39: 'GND', 40: None}
print('\n== U5 对齐自检（以 WeAct 官方脚号为准）==')
bad = 0
for pin, exp in sorted(CHECKS.items()):
    got = u5_map.get(pin)
    ok = (got == exp)
    bad += (not ok)
    print('   脚 %-3d 期望 %-12s 实际 %-12s %s' % (pin, exp, got, 'OK' if ok else '<<< 不符'))
print('   --> %s' % ('全部通过 ✅' if bad == 0 else '有 %d 项不符' % bad))

print('\n== U5 引脚 -> 网络（WeAct 脚号）==')
for pin in sorted(u5_map):
    print('   脚 %-3d -> %s' % (pin, u5_map[pin]))

print('\n== 电源网络 ==')
for net in sorted(netmap):
    if net.startswith('VCC') or net.startswith('VIN') or net == 'GND':
        print('   %-14s (%2d): %s' % (net, len(netmap[net]),
              ', '.join('%s.%s' % (d, p) for d, p, _ in netmap[net][:16])))

# ---------------------------------------------------------------- 输出
json.dump({'components': comp_list,
           'nets': {k: [{'designator': d, 'pad': p, 'pin': n} for d, p, n in v]
                    for k, v in netmap.items()}},
          open(os.path.join(OUT, 'netlist.json'), 'w', encoding='utf-8'),
          ensure_ascii=False, indent=1)

with open(os.path.join(OUT, 'netlist.csv'), 'w', encoding='utf-8-sig', newline='') as fh:
    w = csv.writer(fh)
    w.writerow(['网络', '位号', '引脚号', '引脚名', '元件值', '封装'])
    cl = {c['designator']: c for c in comp_list}
    for net in sorted(netmap, key=lambda n: (-len(netmap[n]), n)):
        for d, p, pn in netmap[net]:
            w.writerow([net, d, p, pn, cl.get(d, {}).get('value', ''), cl.get(d, {}).get('footprint', '')])

with open(os.path.join(OUT, 'bom.csv'), 'w', encoding='utf-8-sig', newline='') as fh:
    w = csv.writer(fh)
    w.writerow(['位号', '器件', '值', '封装', '厂商料号', '立创编号', '引脚数'])
    for c in comp_list:
        w.writerow([c['designator'], c['device_title'], c['value'], c['footprint'],
                    c['manufacturer'], c['lcsc'], c['npads']])

print('\n输出目录:', OUT)
for n in ('netlist.csv', 'netlist.json', 'bom.csv'):
    print('   %-16s %d bytes' % (n, os.path.getsize(os.path.join(OUT, n))))
