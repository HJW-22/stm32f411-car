# -*- coding: utf-8 -*-
"""LCD1 footprint geometry -> board coords ; plus U10 footprint outline."""
import json, io, math, os
R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
EP = os.path.join(R, 'ep27', 'Altium_stm32f411校赛小车扩展板_2026-09-24.epru')
lines = [l.rstrip('|') for l in open(EP, encoding='utf-8', errors='replace').read().split('\n')]
docs = []; cur = None
for idx, ln in enumerate(lines):
    if '"type":"DOCHEAD"' in ln and '||' in ln:
        if cur: cur['end'] = idx; docs.append(cur)
        b = json.loads(ln.split('||', 1)[1])
        cur = dict(start=idx, end=len(lines), docType=b.get('docType'), uuid=b.get('uuid'), title='')
    elif cur is not None and '"type":"META"' in ln and '||' in ln:
        b = json.loads(ln.split('||', 1)[1])
        if not cur['title']: cur['title'] = b.get('title', '')
if cur: cur['end'] = len(lines); docs.append(cur)

out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

def parse_path(p):
    pts = []
    if isinstance(p, list) and p and p[0] == 'R':
        _, x, y, w, h = p[0], p[1], p[2], p[3], p[4]
        pts = [(x, y), (x + w, y), (x + w, y + h), (x, y + h), (x, y)]
    else:
        i = 0
        while i < len(p):
            if isinstance(p[i], str):
                i += 1; continue
            if i + 1 < len(p): pts.append((p[i], p[i + 1]))
            i += 2
    return pts

def dump(uuid_or_title, rot, anchor, name):
    for d in docs:
        if d['docType'] == 'FOOTPRINT' and (uuid_or_title in (d['title'] or '')):
            objs = []
            for ln in lines[d['start']:d['end']]:
                if '||' not in ln: continue
                try:
                    h = json.loads(ln.split('||', 1)[0]); b = json.loads(ln.split('||', 1)[1])
                except Exception: continue
                objs.append((h.get('type'), b))
            P("\n" + "=" * 90)
            P("### %s   footprint=%r uuid=%s  anchor=%s rot=%d" % (name, d['title'], d['uuid'], anchor, rot))
            MIL = 0.0254
            def f2b(fx, fy):
                if rot == -90:  u, v = fy * MIL, -fx * MIL
                elif rot == 90: u, v = -fy * MIL, fx * MIL
                elif rot == 180: u, v = -fx * MIL, -fy * MIL
                else: u, v = fx * MIL, fy * MIL
                return u + anchor[0], v + anchor[1]
            allp = []
            for ty, b in objs:
                if ty == 'PAD':
                    x = b.get('centerX'); y = b.get('centerY')
                    if x is None: continue
                    X, Y = f2b(x, y)
                    P("   PAD %-4s fp=(%8.1f,%8.1f) -> board=(%8.3f,%8.3f)  hole=%s pad=%s"
                      % (b.get('num'), x, y, X, Y,
                         (b.get('hole') or {}).get('width'), (b.get('defaultPad') or {}).get('width')))
                elif ty == 'POLY':
                    pts = parse_path(b['path'])
                    bp = [f2b(x, y) for (x, y) in pts]
                    allp += bp
                    xs = [p[0] for p in bp]; ys = [p[1] for p in bp]
                    P("   POLY w=%-4s board x[%8.3f .. %8.3f] y[%8.3f .. %8.3f]  (%.2f x %.2f mm)"
                      % (b.get('width'), min(xs), max(xs), min(ys), max(ys), max(xs) - min(xs), max(ys) - min(ys)))
                    P("        %s" % ", ".join("(%.2f,%.2f)" % p for p in bp))
            if allp:
                xs = [p[0] for p in allp]; ys = [p[1] for p in allp]
                P("   *** %s TOTAL BOARD EXTENT x[%.3f .. %.3f] y[%.3f .. %.3f] => %.2f x %.2f mm"
                  % (name, min(xs), max(xs), min(ys), max(ys), max(xs) - min(xs), max(ys) - min(ys)))
            return
    P("!! footprint %r not found" % uuid_or_title)

dump('TFT 2.4', 90, (26.162, 21.209), 'LCD1')
dump('BMI270', -90, (65.151, 56.642), 'U10')
dump('HDR-TH_4P-P2.54-H-F-W10.2', 90, (8.636, 21.336), 'U8(JDY-31 socket)')

open(os.path.join(R, 'a19_lcd.txt'), 'w', encoding='utf-8').write(out.getvalue())
print("[saved a19_lcd.txt]")
