# -*- coding: utf-8 -*-
"""r02_parse.py —— 解析 .epro2（复用 tools/build_netlist.py 的 DOCHEAD/docmap 逻辑），
把 OLD/NEW 两版工程的关键结构导出成 JSON 供后续 diff：

  components : 位号 / device / footprint(uuid+名) / x / y / angle / layerId / attrs / PAD_NET 序列
  padnets    : 由 PAD_NET.id = ["PAD_NET", compId, padNum, elemId] 直接得到的 (compId, padNum) -> net
  nets       : NET 记录声明的网络名
  vias       : VIA 记录（netName / centerX / centerY / holeDiameter / viaDiameter）
  pours      : POUR 记录（netName / layerId / name）
  footprints : 封装文档 uuid -> 名称 + 焊盘顺序
  pnp        : PickAndPlace 表（Mid/Ref/Pad 坐标、旋转、层）
"""
import zipfile, io, sys, os, json, re, collections, hashlib
import openpyxl

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))

OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'
XLSX_OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_26.xlsx'
XLSX_NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\PickAndPlace_PCB1_2026_09_27.xlsx'
MIL = 0.0254

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def stream_of(path):
    z = zipfile.ZipFile(path)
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
        b = b.rstrip('|')
        try:
            to = json.loads(a)
            d = json.loads(b) if b else None
        except Exception:
            continue
        stream.append((to.get('type'), to.get('id'), to.get('ticket'), d))
    docmap = collections.OrderedDict()
    cur = None
    for t, i, tk, d in stream:
        if t == 'DOCHEAD':
            cur = {'head': d, 'recs': []}
            docmap[(d or {}).get('uuid')] = cur
            continue
        if cur is not None:
            cur['recs'].append((t, i, tk, d))
    return epru, docmap, stream


def parse(path, tag):
    epru, docmap, stream = stream_of(path)
    P('=' * 100)
    P('[%s] epru=%s  DOCHEAD=%d' % (tag, epru, len(docmap)))
    P('=' * 100)

    # ---------------- FOOTPRINT 文档 ----------------
    footprints = {}
    for uuid, doc in docmap.items():
        if doc['head'].get('docType') != 'FOOTPRINT':
            continue
        name, pads = None, []
        for t, i, tk, d in doc['recs']:
            if t == 'META' and isinstance(d, dict):
                name = d.get('title')
            if t == 'PAD' and isinstance(d, dict):
                pads.append({'num': str(d.get('num')), 'z': d.get('zIndex') if d.get('zIndex') is not None else 0,
                             'x': d.get('centerX'), 'y': d.get('centerY'),
                             'id': i, 'layer': d.get('layerId'), 'hole': d.get('holeDiameter'),
                             'shape': d.get('padType')})
        footprints[uuid] = {'uuid': uuid, 'name': name, 'npads': len(pads), 'pads': pads}

    # ---------------- DEVICE 文档 ----------------
    devices = {}
    for uuid, doc in docmap.items():
        if doc['head'].get('docType') != 'DEVICE':
            continue
        for t, i, tk, d in doc['recs']:
            if t == 'META' and isinstance(d, dict):
                at = d.get('attributes', {}) or {}
                devices[uuid] = {'uuid': uuid, 'title': d.get('title'),
                                 'symbol': (at.get('Symbol') or ''),
                                 'footprint': (at.get('Footprint') or ''),
                                 'manufacturer': at.get('Manufacturer Part'),
                                 'lcsc': at.get('Supplier Part')}

    # ---------------- 找 PCB 文档 ----------------
    pcbs = [(u, d) for u, d in docmap.items() if d['head'].get('docType') == 'PCB']
    assert len(pcbs) == 1, len(pcbs)
    pcb_uuid, pcb = pcbs[0]
    P('[%s] PCB doc uuid=%s  记录数=%d' % (tag, pcb_uuid, len(pcb['recs'])))

    # ---------------- PCB 内 ATTR(Designator) 等 ----------------
    attrs_by_parent = collections.defaultdict(dict)
    for t, i, tk, d in pcb['recs']:
        if t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            attrs_by_parent[d['parentId']][d.get('key')] = d.get('value')

    # ---------------- COMPONENT 摆放 ----------------
    comps = collections.OrderedDict()
    curc = None
    for t, i, tk, d in pcb['recs']:
        if t == 'COMPONENT':
            curc = {'id': i, 'ticket': tk, 'attrs': (d or {}).get('attrs') or {},
                    'x': (d or {}).get('x'), 'y': (d or {}).get('y'),
                    'angle': (d or {}).get('angle'), 'layerId': (d or {}).get('layerId'),
                    'isMirror': (d or {}).get('isMirror'), 'groupId': (d or {}).get('groupId'),
                    'zIndex': (d or {}).get('zIndex'), 'locked': (d or {}).get('locked'),
                    'pid': None, 'seq_nets': [], 'raw': json.dumps(d, ensure_ascii=False)}
            comps[i] = curc
            continue
        if curc is None:
            continue
        if t == 'PAD_NET':
            if curc['pid'] is None:
                curc['seq_nets'].append(d.get('padNet') if isinstance(d, dict) else None)
        elif t == 'ATTR' and isinstance(d, dict) and d.get('parentId'):
            if curc['pid'] is None:
                curc['pid'] = d['parentId']
            if d['parentId'] == curc['pid']:
                curc.setdefault('own_attrs', {})[d.get('key')] = d.get('value')

    # ---------------- PAD_NET（按 id 里的 compId/padNum 精确配对） ----------------
    padnets = {}      # (compId, padNum) -> net
    padnets_all = []  # 原始全部
    for t, i, tk, d in pcb['recs']:
        if t != 'PAD_NET':
            continue
        try:
            key = json.loads(i)
        except Exception:
            key = None
        net = (d or {}).get('padNet') if isinstance(d, dict) else None
        padnets_all.append({'id': i, 'key': key, 'net': net, 'ticket': tk})
        if isinstance(key, list) and len(key) >= 3:
            padnets[(key[1], str(key[2]))] = {'net': net, 'elem': key[3] if len(key) > 3 else None}

    # ---------------- NET 声明 ----------------
    nets = []
    for t, i, tk, d in pcb['recs']:
        if t != 'NET':
            continue
        try:
            key = json.loads(i)
        except Exception:
            key = None
        nets.append(key[1] if isinstance(key, list) and len(key) > 1 else str(i))
    # PCB 文档里 NET 的 names 也可能散在别处，兜底用全局 stream
    if not nets:
        for t, i, tk, d in stream:
            if t == 'NET':
                try:
                    key = json.loads(i)
                except Exception:
                    continue
                if isinstance(key, list) and len(key) > 1:
                    nets.append(key[1])

    # ---------------- VIA ----------------
    vias = []
    for t, i, tk, d in pcb['recs']:
        if t != 'VIA' or not isinstance(d, dict):
            continue
        vias.append({'id': i, 'netName': d.get('netName'), 'x': d.get('centerX'), 'y': d.get('centerY'),
                     'hole': d.get('holeDiameter'), 'dia': d.get('viaDiameter'),
                     'type': d.get('viaType')})

    # ---------------- POUR ----------------
    pours = []
    for t, i, tk, d in pcb['recs']:
        if t != 'POUR' or not isinstance(d, dict):
            continue
        pours.append({'id': i, 'netName': d.get('netName'), 'layerId': d.get('layerId'),
                      'name': d.get('name'), 'order': d.get('order'), 'width': d.get('width')})
    poured = [i for t, i, tk, d in pcb['recs'] if t == 'POURED']

    # ---------------- 其它板级图元统计 ----------------
    prim = collections.Counter()
    for t, i, tk, d in pcb['recs']:
        prim[t] += 1

    P('[%s] PCB 内记录类型: %s' % (tag, dict(sorted(prim.items(), key=lambda t: -t[1]))))
    P('[%s] COMPONENT=%d  PAD_NET=%d  VIA=%d  POUR=%d  POURED=%d  NET=%d  FOOTPRINT文档=%d'
      % (tag, len(comps), len(padnets_all), len(vias), len(pours), len(poured), len(nets), len(footprints)))

    # 位号
    bydes = collections.defaultdict(list)
    for cid, c in comps.items():
        des = attrs_by_parent.get(cid, {}).get('Designator')
        c['des'] = des
        bydes[des].append(cid)
    dup = {k: v for k, v in bydes.items() if len(v) > 1}
    P('[%s] 有 Designator 的 COMPONENT %d 个；重复位号: %s'
      % (tag, sum(1 for c in comps.values() if c['des']), dup or '无'))
    nodes = sorted(k for k in bydes if not k)
    P('[%s] 无位号的 COMPONENT %d 个: %s' % (tag, len(bydes.get(None, [])), bydes.get(None, [])))
    P('[%s] 位号总数=%d 列表=%s' % (tag, len([k for k in bydes if k]), ', '.join(sorted(k for k in bydes if k))))

    # ---------------- PickAndPlace ----------------
    wb = openpyxl.load_workbook(XLSX_OLD if tag == 'OLD' else XLSX_NEW, data_only=True)
    ws = wb.worksheets[0]
    rows = list(ws.iter_rows(values_only=True))
    hdr = [str(c).strip() if c is not None else '' for c in rows[0]]
    idx = {h: n for n, h in enumerate(hdr)}
    pnp = {}
    for r in rows[1:]:
        if not r or r[0] is None:
            continue
        def g(k):
            return r[idx[k]] if k in idx else None
        pnp[str(r[0])] = {'Designator': str(r[0]), 'Device': g('Device'), 'Footprint': g('Footprint'),
                          'MidX': g('Mid X'), 'MidY': g('Mid Y'), 'RefX': g('Ref X'), 'RefY': g('Ref Y'),
                          'PadX': g('Pad X'), 'PadY': g('Pad Y'), 'Pins': g('Pins'), 'Layer': g('Layer'),
                          'Rotation': g('Rotation'), 'SMD': g('SMD'), 'Comment': g('Comment'), 'Name': g('Name')}
    P('[%s] PnP 位号 %d 个' % (tag, len(pnp)))

    return {
        'tag': tag, 'epru': epru, 'pcb_uuid': pcb_uuid,
        'components': {cid: c for cid, c in comps.items()},
        'attrs_by_parent': {k: v for k, v in attrs_by_parent.items()},
        'padnets': [{'compId': k[0], 'padNum': k[1], 'net': v['net'], 'elem': v['elem']} for k, v in padnets.items()],
        'padnets_raw': padnets_all,
        'nets': nets,
        'vias': vias,
        'pours': pours,
        'poured': poured,
        'footprints': footprints,
        'devices': devices,
        'pnp': pnp,
        'prim': dict(prim),
    }


old = parse(OLD, 'OLD')
new = parse(NEW, 'NEW')

for d, fn in ((old, 'old.json'), (new, 'new.json')):
    with open(os.path.join(HERE, fn), 'w', encoding='utf-8') as f:
        json.dump(d, f, ensure_ascii=False, indent=1)
    P('[写出] %s  %d bytes' % (fn, os.path.getsize(os.path.join(HERE, fn))))

with open(os.path.join(HERE, 'r02_parse.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r02_parse.txt')
