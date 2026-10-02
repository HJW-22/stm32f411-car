# -*- coding: utf-8 -*-
"""Decode the esp8266 footprint: pads + silkscreen (incl. antenna meander), map to board coords,
then inspect copper in the antenna keep-out."""
import re, json, io, math
import numpy as np

EP = r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\ep27\Altium_stm32f411校赛小车扩展板_2026-09-24.epru'
t = open(EP, 'r', encoding='utf-8', errors='replace').read()
lines = [l.rstrip('|') for l in t.split('\n')]

docs = []
cur = None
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
def W(*a):
    print(*a); print(*a, file=out)

# TARGET = esp8266 footprint = DOC #22
d = docs[22]
W("DOC #22 docType=%s title=%r lines %d-%d" % (d['docType'], d['title'], d['start'], d['end']))
objs = []
for ln in lines[d['start']:d['end']]:
    if '||' not in ln: continue
    try:
        h = json.loads(ln.split('||', 1)[0]); b = json.loads(ln.split('||', 1)[1])
    except Exception: continue
    objs.append((h.get('type'), b))

W("\n===== PADS (full JSON) =====")
pads = []
for ty, b in objs:
    if ty == 'PAD':
        pads.append(b)
        W("  " + json.dumps(b, ensure_ascii=False))
W("\n===== POLY (full JSON) =====")
polys = []
for ty, b in objs:
    if ty == 'POLY':
        polys.append(b)
        W("  " + json.dumps(b, ensure_ascii=False))

# ---------- transform: footprint (mil) -> board (mm)
# board pad coords from FlyingProbe (mm):
board_pads = [(15.240, 12.573), (12.700, 12.573), (10.160, 12.573),
              (7.620, 12.573), (5.080, 12.573), (2.540, 12.573)]
MIL = 0.0254

padxy = []
for b in pads:
    x = b.get('x'); y = b.get('y')
    padxy.append((x, y))
W("\nfootprint pad coords (raw): %s" % padxy)

# The component is rotated 270 deg; try the 4 axis-aligned transforms and pick the one
# that reproduces the board pad coordinates.
def apply(rot, fx, fy, oscale, tx, ty):
    X = fx * oscale; Y = fy * oscale
    if rot == 0:   u, v = X, Y
    elif rot == 90:  u, v = -Y, X
    elif rot == 180: u, v = -X, -Y
    else:            u, v = Y, -X
    return u + tx, v + ty

best = None
for rot in (0, 90, 180, 270):
    # estimate translation from the mean of pad vectors
    us = []; vs = []
    for (fx, fy), (bx, by) in zip(padxy, board_pads):
        X = fx * MIL; Y = fy * MIL
        if rot == 0:   u, v = X, Y
        elif rot == 90:  u, v = -Y, X
        elif rot == 180: u, v = -X, -Y
        else:            u, v = Y, -X
        us.append(bx - u); vs.append(by - v)
    tx = sum(us) / len(us); ty = sum(vs) / len(vs)
    err = max(math.hypot(u + tx - bx, v + ty - by)
              for (fx, fy), (bx, by) in zip(padxy, board_pads)
              for u, v in [( (fx*MIL) if rot == 0 else (-(fy*MIL) if rot == 90 else (-(fx*MIL) if rot == 180 else (fy*MIL))),
                             (fy*MIL) if rot == 0 else ((fx*MIL) if rot == 90 else (-(fy*MIL) if rot == 180 else (-(fx*MIL)))) )])
    W("  rot=%3d  tx=%.4f ty=%.4f  max_err=%.4f mm" % (rot, tx, ty, err))
    if best is None or err < best[3]:
        best = (rot, tx, ty, err)
rot, tx, ty, err = best
W("\n*** best transform: rot=%d  offset=(%.4f, %.4f)  max_err=%.4f mm ***" % best)

def f2b(fx, fy):
    X = fx * MIL; Y = fy * MIL
    if rot == 0:   u, v = X, Y
    elif rot == 90:  u, v = -Y, X
    elif rot == 180: u, v = -X, -Y
    else:            u, v = Y, -X
    return u + tx, v + ty

W("\n--- pad check (footprint -> board) ---")
for (fx, fy), (bx, by) in zip(padxy, board_pads):
    X, Y = f2b(fx, fy)
    W("   fp(%8.3f,%8.3f) mil -> board(%8.3f,%8.3f)   expected(%8.3f,%8.3f)  d=%.4f"
      % (fx, fy, X, Y, bx, by, math.hypot(X - bx, Y - by)))

# ---------- silkscreen paths -> board polygons
def parse_path(p):
    pts = []
    if isinstance(p, list) and p and p[0] == 'R':
        _, x, y, w, h, a, b = p
        pts = [(x, y), (x + w, y), (x + w, y + h), (x, y + h), (x, y)]
    else:
        i = 0
        cur = None
        while i < len(p):
            v = p[i]
            if isinstance(v, str):
                if v == 'L':
                    i += 1
                    while i + 1 < len(p) + 1 and i < len(p) and isinstance(p[i], (int, float)) and i + 1 < len(p):
                        pts.append((p[i], p[i + 1])); i += 2
                    continue
                elif v == 'R':
                    i += 1; continue
                i += 1; continue
            else:
                pts.append((p[i], p[i + 1])); i += 2
    return pts

W("\n===== SILKSCREEN SHAPES mapped to BOARD coordinates (mm) =====")
allpts = []
for k, b in enumerate(polys):
    pts = parse_path(b['path'])
    bp = [f2b(x, y) for (x, y) in pts]
    allpts += bp
    xs = [p[0] for p in bp]; ys = [p[1] for p in bp]
    W("  poly#%d  n=%d  board bbox x[%.3f .. %.3f] y[%.3f .. %.3f]  (%.2f x %.2f mm)"
      % (k, len(bp), min(xs), max(xs), min(ys), max(ys), max(xs) - min(xs), max(ys) - min(ys)))
    W("      pts: %s" % ", ".join("(%.2f,%.2f)" % p for p in bp))
if allpts:
    xs = [p[0] for p in allpts]; ys = [p[1] for p in allpts]
    W("\n  *** TOTAL module silk extent: x[%.3f .. %.3f]  y[%.3f .. %.3f]  => %.2f x %.2f mm ***"
      % (min(xs), max(xs), min(ys), max(ys), max(xs) - min(xs), max(ys) - min(ys)))

with open(r'C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\a9_u9fp.txt', 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
print("[saved a9_u9fp.txt]")
