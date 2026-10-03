# -*- coding: utf-8 -*-
"""r00_recon.py —— 侦察两个 .epro2 的内部结构差异（zip 条目 / 记录类型统计 / 样例记录）。"""
import zipfile, io, sys, os, json, collections, hashlib

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

OLD = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-26.epro2'
NEW = r'C:\Users\16117\Desktop\Harness\资料\pcb工程\ProPrj_Altium_stm32f411校赛小车扩展板_2026-09-24_2026-09-27.epro2'

buf = []
def P(*a):
    s = ' '.join(str(x) for x in a)
    buf.append(s)
    print(s)


def entries(path):
    z = zipfile.ZipFile(path)
    out = []
    for i in z.infolist():
        out.append((i.filename, i.file_size, i.compress_size, i.CRC))
    return z, out


for tag, path in (('OLD 09-26', OLD), ('NEW 09-27', NEW)):
    P('=' * 100)
    P('%s : %s' % (tag, path))
    P('=' * 100)
    z, ents = entries(path)
    P('  zip 条目 %d 个:' % len(ents))
    for fn, sz, cs, crc in ents:
        P('    %-46s size=%-9d crc=%08X' % (fn, sz, crc))
    name = [n for n in z.namelist() if n.endswith('.epru')][0]
    raw = z.read(name)
    P('  epru 条目名 = %s   bytes=%d  sha1=%s' % (name, len(raw), hashlib.sha1(raw).hexdigest()))
    txt = raw.decode('utf-8', 'replace')
    lines = txt.split('\n')
    P('  epru 行数 = %d' % len(lines))
    types = collections.Counter()
    for l in lines:
        if l.startswith('{"type":"'):
            types[l[9:l.find('"', 9)]] += 1
    P('  记录类型统计: %s' % dict(sorted(types.items(), key=lambda t: -t[1])))
    docheads = [l for l in lines if l.startswith('{"type":"DOCHEAD"')]
    P('  DOCHEAD 数 = %d' % len(docheads))
    dt = collections.Counter()
    for l in docheads:
        try:
            d = json.loads(l.split('||')[1].rstrip('|')) if '||' in l else json.loads(l)
        except Exception:
            continue
        if isinstance(d, dict):
            dt[d.get('docType')] += 1
    P('  docType 分布: %s' % dict(dt))
    P('')

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'r00_recon.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(buf) + '\n')
print('\n[写出] r00_recon.txt')
