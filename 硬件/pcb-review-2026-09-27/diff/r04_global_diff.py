# -*- coding: utf-8 -*-
"""r04_global_diff.py —— 逐记录全量 diff：把 .epru 的记录流按 (docUuid, type, id) 建索引，
规范化 payload 后比较，列出所有新增/删除/修改的记录，按 docType+type 汇总，
并对 PCB 文档内的变化逐条展开。同时查明新增 PAD_NET 的归属。"""
import zipfile, io, sys, os, json, re, collections, hashlib

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')
HERE = os.path.dirname(os.path.abspath(__file__))
OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def load(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    raw = z.read(name).decode('utf-8', 'replace')
    recs = []
    cur_uuid, cur_dt, cur_title = None, None, None
    for ln, line in enumerate(raw.split('\n'), 1):
        s = line.strip()
        if not s:
            continue
        if s.endswith('|'):
            s = s[:-1]
        a, _, b = s.partition('||')
        b = b.rstrip('|')
        try:
            to = json.loads(a)
        except Exception:
            continue
        try:
            d = json.loads(b) if b else None
        except Exception:
            d = b
        t = to.get('type')
        if t == 'DOCHEAD':
            cur_uuid = (d or {}).get('uuid')
            cur_dt = (d or {}).get('docType')
            cur_title = (d or {}).get('title')
            recs.append({'ln': ln, 'doc': cur_uuid, 'dt': cur_dt, 'type': t, 'id': to.get('id'),
                         'ticket': to.get('ticket'), 'pay': d, 'doc_title': cur_title})
            continue
        recs.append({'ln': ln, 'doc': cur_uuid, 'dt': cur_dt, 'type': t, 'id': to.get('id'),
                     'ticket': to.get('ticket'), 'pay': d, 'doc_title': cur_title})
    return recs


def canon(p):
    if isinstance(p, dict):
        return json.dumps({k: p[k] for k in sorted(p) if k not in ('ticket',)}, ensure_ascii=False, sort_keys=True, default=str)
    return json.dumps(p, ensure_ascii=False, sort_keys=True, default=str)


def index(recs):
    idx = collections.defaultdict(list)
    for r in recs:
        idx[(r['doc'], r['type'], str(r['id']))].append(r)
    return idx


ro, rn = load(OLD), load(NEW)
P('OLD 记录 %d 条   NEW 记录 %d 条' % (len(ro), len(rn)))
io_, in_ = index(ro), index(rn)

allk = set(io_) | set(in_)
added, removed, changed = [], [], []
for k in allk:
    a, b = io_.get(k), in_.get(k)
    if a and not b:
        removed.append((k, a))
    elif b and not a:
        added.append((k, b))
    else:
        ca = [canon(x['pay']) for x in a]
        cb = [canon(x['pay']) for x in b]
        if ca != cb:
            changed.append((k, a, b, ca, cb))

P('按 (doc,type,id) 唯一键：OLD %d  NEW %d' % (len(io_), len(in_)))
P('  新增记录键 %d   删除记录键 %d   修改记录键 %d' % (len(added), len(removed), len(changed)))

P('')
P('=' * 110)
P('A. 变更汇总（按 docType × type）')
P('=' * 110)
P('  %-14s %-20s %7s %7s %7s' % ('docType', 'type', '+', '-', '~'))
agg = collections.Counter()
for k, v in added:
    agg[(v[0]['dt'], k[1], '+')] += 1
for k, v in removed:
    agg[(v[0]['dt'], k[1], '-')] += 1
for k, a, b, ca, cb in changed:
    agg[(a[0]['dt'], k[1], '~')] += 1
for key in sorted(set((d, t) for d, t, _ in agg)):
    d, t = key
    P('  %-14s %-20s %7d %7d %7d' % (d, t, agg[(d, t, '+')], agg[(d, t, '-')], agg[(d, t, '~')]))

P('')
P('=' * 110)
P('B. 新增记录明细（含所属文档）')
P('=' * 110)
for k, v in sorted(added, key=lambda t: (str(t[1][0]['dt']), t[0][1])):
    P('  [+ %-12s %-16s] doc=%s(%s) id=%s pay=%s'
      % (v[0]['dt'], k[1], k[0], v[0]['doc_title'], k[2], canon(v[0]['pay'])[:340]))

P('')
P('=' * 110)
P('C. 删除记录明细')
P('=' * 110)
for k, v in sorted(removed, key=lambda t: (str(t[1][0]['dt']), t[0][1])):
    P('  [- %-12s %-16s] doc=%s(%s) id=%s pay=%s'
      % (v[0]['dt'], k[1], k[0], v[0]['doc_title'], k[2], canon(v[0]['pay'])[:340]))

P('')
P('=' * 110)
P('D. 修改记录明细')
P('=' * 110)
for k, a, b, ca, cb in sorted(changed, key=lambda t: (str(t[1][0]['dt']), t[0][1])):
    P('  [~ %-12s %-16s] doc=%s(%s) id=%s' % (a[0]['dt'], k[1], k[0], a[0]['doc_title'], k[2]))
    P('        OLD: %s' % ca[0][:420])
    P('        NEW: %s' % cb[0][:420])

with open(os.path.join(HERE, 'r04_global_diff.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r04_global_diff.txt')
