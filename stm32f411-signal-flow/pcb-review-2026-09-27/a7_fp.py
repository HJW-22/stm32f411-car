# -*- coding: utf-8 -*-
"""Extract the esp8266 footprint + U8 footprint geometry from the .epru project source."""
import re, json, io, sys, os

P = r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\ep27\Altium_stm32f411校赛小车扩展板_2026-09-24.epru'
raw = open(P, 'rb').read()
for enc in ('utf-8', 'gbk', 'gb18030'):
    try:
        t = raw.decode(enc)
        print("decoded with", enc); break
    except Exception as e:
        print(enc, "fail", e)
out = io.StringIO()
def W(*a):
    print(*a); print(*a, file=out)

# documents are separated by lines containing DOCHEAD; just find the FOOTPRINT doc containing the title
i = t.find('"title":"esp8266_')
W("title idx", i)
# back up to the DOCHEAD of this document
j = t.rfind('DOCHEAD', 0, i)
k = t.find('DOCHEAD', i)
W("doc span", j, k)
# extend to next DOCHEAD after k
k2 = t.find('DOCHEAD', k + 10)
seg = t[j:k2 if k2 > 0 else len(t)]
W("doc length", len(seg))

objs = []
for line in seg.split('\n'):
    if '||' not in line:
        continue
    head, body = line.split('||', 1)
    try:
        h = json.loads(head)
        b = json.loads(body)
    except Exception:
        continue
    objs.append((h.get('type'), h.get('id'), b))
from collections import Counter
W("object types:", Counter(o[0] for o in objs))

layer_name = {}
for ty, i2, b in objs:
    if ty == 'LAYER':
        layer_name[b.get('layerType')] = b.get('layerName')

W("\n===== PADS =====")
pads = []
for ty, i2, b in objs:
    if ty != 'PAD':
        continue
    pads.append(b)
for b in sorted(pads, key=lambda x: (x.get('number') or '')):
    W("  num=%-4s x=%-10s y=%-10s shape=%-8s w=%-8s h=%-8s hole=%-8s layer=%s"
      % (b.get('number'), b.get('x'), b.get('y'), b.get('shape'),
         b.get('width'), b.get('height'), b.get('hole'), b.get('layerId')))

W("\n===== POLY / lines by layer =====")
for ty, i2, b in objs:
    if ty not in ('POLY', 'LINE', 'RECT', 'CIRCLE', 'ARC', 'FILL', 'REGION'):
        continue
    ln = layer_name.get(b.get('layerId'), b.get('layerId'))
    W("  %-8s layer=%-22s w=%-6s path=%s" % (ty, ln, b.get('width'), json.dumps(b.get('path'))[:300]))

W("\n===== other object dumps (first 40) =====")
n = 0
for ty, i2, b in objs:
    if ty in ('POLY', 'LINE', 'RECT', 'CIRCLE', 'ARC', 'FILL', 'REGION', 'PAD', 'LAYER', 'META', 'DOCHEAD', 'ATTR', 'CANVAS'):
        continue
    W("  %-14s %s" % (ty, json.dumps(b, ensure_ascii=False)[:260]))
    n += 1
    if n > 40: break

with open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\a7_fp.txt', 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("\n[saved a7_fp.txt]")
