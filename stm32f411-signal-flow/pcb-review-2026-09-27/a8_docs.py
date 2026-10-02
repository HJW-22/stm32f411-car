# -*- coding: utf-8 -*-
"""Index .epru documents; dump a chosen footprint."""
import re, json, io, sys

P = r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\ep27\Altium_stm32f411校赛小车扩展板_2026-09-24.epru'
t = open(P, 'r', encoding='utf-8', errors='replace').read()
out = io.StringIO()
def W(*a):
    print(*a); print(*a, file=out)

lines = [l.rstrip('|') for l in t.split('\n')]
W("total lines", len(lines))

docs = []          # (start_line, end_line, docType, uuid, title)
cur = None
for idx, ln in enumerate(lines):
    if '"type":"DOCHEAD"' in ln and '||' in ln:
        if cur: cur['end'] = idx; docs.append(cur)
        try: b = json.loads(ln.split('||', 1)[1])
        except Exception: b = {}
        cur = dict(start=idx, end=len(lines), docType=b.get('docType'), uuid=b.get('uuid'), title='')
    elif cur is not None and '"type":"META"' in ln and '||' in ln:
        try: b = json.loads(ln.split('||', 1)[1])
        except Exception: b = {}
        if not cur['title']: cur['title'] = b.get('title', '')
if cur: cur['end'] = len(lines); docs.append(cur)

W("documents:", len(docs))
from collections import Counter
W(Counter(d['docType'] for d in docs))
W("\n--- FOOTPRINT documents ---")
for i, d in enumerate(docs):
    if d['docType'] == 'FOOTPRINT':
        W("  #%-4d lines %6d-%-6d  uuid=%-18s title=%s" % (i, d['start'], d['end'], d['uuid'], d['title']))
W("\n--- non-footprint docs (first 40) ---")
for i, d in enumerate(docs):
    if d['docType'] != 'FOOTPRINT':
        W("  #%-4d lines %6d-%-6d  %-14s title=%s" % (i, d['start'], d['end'], d['docType'], d['title']))

def dump_doc(i, want=('PAD', 'POLY', 'LINE', 'RECT', 'CIRCLE', 'ARC', 'FILL', 'REGION', 'TEXT', 'ATTR')):
    d = docs[i]
    objs = []
    for ln in lines[d['start']:d['end']]:
        if '||' not in ln: continue
        try:
            h = json.loads(ln.split('||', 1)[0]); b = json.loads(ln.split('||', 1)[1])
        except Exception: continue
        objs.append((h.get('type'), b))
    lay = {}
    for ty, b in objs:
        if ty == 'LAYER': lay[b.get('layerId')] = b.get('layerName')
    W("\n#### DOC #%d %s uuid=%s  (%d lines)" % (i, d['title'], d['uuid'], d['end'] - d['start']))
    W("  unit=%s" % next((b.get('unit') for ty, b in objs if ty == 'CANVAS'), '?'))
    W("  layer map: %s" % lay)
    W("  counts: %s" % Counter(ty for ty, b in objs if ty in want))
    for ty, b in objs:
        if ty not in want: continue
        if ty == 'PAD':
            W("   PAD  num=%-5s x=%-10s y=%-10s w=%-9s h=%-9s hole=%-8s shape=%-6s layer=%s"
              % (b.get('number'), b.get('x'), b.get('y'), b.get('width'), b.get('height'),
                 b.get('hole'), b.get('shape'), lay.get(b.get('layerId'), b.get('layerId'))))
        else:
            W("   %-6s layer=%-20s w=%-5s path=%s" % (ty, lay.get(b.get('layerId'), b.get('layerId')),
              b.get('width'), json.dumps(b.get('path'))[:400]))

# locate docs of interest
for i, d in enumerate(docs):
    if d['docType'] == 'FOOTPRINT' and ('esp8266' in d['title'] or 'BMI270' in d['title'] or 'WeAct' in d['title'] or 'HDR-TH_4P' in d['title'] or 'XH2.54' in d['title']):
        dump_doc(i)
    if d['docType'] == 'PCB':
        dump_doc(i, want=('ATTR',))

with open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\a8_docs.txt', 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("\n[saved a8_docs.txt]  lines:", len(out.getvalue().split(chr(10))))
