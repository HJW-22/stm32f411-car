# -*- coding: utf-8 -*-
"""v5: strict PTH bridging + per-net trace width + exact minimum clearance."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill
from collections import defaultdict

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
RES = 0.02; MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

MT = np.load(os.path.join(R, '_MT2.npy')); MB = np.load(os.path.join(R, '_MB2.npy'))
labT = np.load(os.path.join(R, '_labT2.npy')); labB = np.load(os.path.join(R, '_labB2.npy'))
NY, NX = MT.shape
XMIN, YMIN = -7.0, -1.0
gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]

def pxi(x, y):
    i = int((x - XMIN) / RES); j = int((y - YMIN) / RES)
    return (i, j) if 0 <= i < NX and 0 <= j < NY else None

parent = {}
def find(a):
    r = a
    while parent.get(r, r) != r: r = parent[r]
    while parent.get(a, a) != a: parent[a], a = r, parent[a]
    return r
def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb: parent[rb] = ra
for i in range(1, int(labT.max()) + 1): parent[('T', i)] = ('T', i)
for i in range(1, int(labB.max()) + 1): parent[('B', i)] = ('B', i)

# STRICT bridging: only the two labels sitting exactly under the hole centre
for (x, y, dia, t) in dpth.holes:
    q = pxi(x, y)
    if not q: continue
    i, j = q
    a, b = int(labT[j, i]), int(labB[j, i])
    if a > 0 and b > 0: union(('T', a), ('B', b))

pad_recs = []
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL; lay = p['LAYER']
    lab = labT if lay == 'T' else labB
    q = pxi(x, y); comp = 0
    if q:
        i, j = q
        if lab[j, i] > 0: comp = int(lab[j, i])
        else:
            for rad in (1, 2, 3, 5, 8, 12):
                sub = lab[max(0, j - rad):j + rad + 1, max(0, i - rad):i + rad + 1]
                if sub.any(): comp = int(sub.max()); break
    pad_recs.append(dict(pin=p['PIN_NAME'], net=p['NET_NAME'], x=x, y=y, layer=lay,
                         key=(('T', comp) if lay == 'T' else ('B', comp))))
for r in pad_recs: r['root'] = find(r['key'])

root_nets = defaultdict(set)
for r in pad_recs:
    if r['net']: root_nets[r['root']].add(r['net'])
P("=" * 100); P("A) SHORT CHECK (strict bridging)"); P("=" * 100)
shorts = {k: v for k, v in root_nets.items() if len(v) > 1}
if not shorts: P("   *** NO SHORTS ***")
for k, v in sorted(shorts.items(), key=lambda kv: -len(kv[1])):
    P("   !! island %s touches %d nets: %s" % (k, len(v), sorted(v)))
    for r in [r for r in pad_recs if r['root'] == k][:20]:
        P("        %-14s %-14s (%8.3f,%8.3f) %s" % (r['pin'], r['net'], r['x'], r['y'], r['layer']))

net_roots = defaultdict(set)
for r in pad_recs:
    if r['net']: net_roots[r['net']].add(r['root'])
split = {k: v for k, v in net_roots.items() if len(v) > 1}
P("\n" + "=" * 100); P("B) NET CONTINUITY: %d nets, %d split" % (len(net_roots), len(split))); P("=" * 100)
for k in sorted(split, key=lambda x: -len(split[x])):
    pads = [r for r in pad_recs if r['net'] == k]
    P("    %-14s %d islands  pads=%s" % (k, len(split[k]),
      "; ".join("%s@(%.1f,%.1f)%s" % (r['pin'], r['x'], r['y'], r['layer']) for r in pads)[:190]))

# label -> net
lab2net = {}
for r in pad_recs:
    if r['net']:
        for (tag, lab, n) in (('T', labT, int(labT.max())), ('B', labB, int(labB.max()))):
            pass
for r in pad_recs:
    lab2net.setdefault(r['root'], r['net'])

P("\n" + "=" * 100); P("C) PER-NET TRACE WIDTH / LENGTH"); P("=" * 100)
netw = {}
unassigned = 0
for tag, G, lab in (('T', gtl, labT), ('B', gbl, labB)):
    for (x1, y1, x2, y2, w) in G.draws:
        mx, my = (x1 + x2) / 2, (y1 + y2) / 2
        net = '?'
        q = pxi(mx, my)
        if q:
            i, j = q
            c = int(lab[j, i])
            if c > 0: net = lab2net.get(find((tag, c)), '?')
        if net == '?': unassigned += 1
        L = math.hypot(x2 - x1, y2 - y1)
        k = (net, round(w, 4))
        a, b = netw.get(k, (0, 0.0)); netw[k] = (a + 1, b + L)
P("  traces with unassigned net: %d" % unassigned)
for net in ('VIN_12V', 'VCC_+5V', 'VCC_+3.3V', 'PWM_OUT_L1', 'PWM_OUT_L2', 'PWM_OUT_R1', 'PWM_OUT_R2', 'GND'):
    rows = [(w, c, L) for (n, w), (c, L) in netw.items() if n == net]
    if not rows: continue
    P("\n  --- %s   total %.1f mm" % (net, sum(r[2] for r in rows)))
    for w, c, L in sorted(rows, key=lambda r: -r[2]):
        P("      width %7.4f mm (%6.2f mil)  segs=%-5d len=%9.2f mm" % (w, w / MIL, c, L))

P("\n  === GLOBAL WIDTH HISTOGRAM ===")
glob = {}
for (n, w), (c, L) in netw.items():
    a, b = glob.get(w, (0, 0.0)); glob[w] = (a + c, b + L)
for w in sorted(glob):
    c, L = glob[w]
    P("      %7.4f mm (%6.2f mil)  segs=%-5d len=%9.2f mm" % (w, w / MIL, c, L))

P("\n" + "=" * 100); P("D) MINIMUM COPPER CLEARANCE BETWEEN DIFFERENT NETS"); P("=" * 100)
struct = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
for tag, M, lab in (('TOP   ', MT, labT), ('BOTTOM', MB, labB)):
    # net-index map (0 = no net)
    netidx = np.zeros_like(lab)
    idx2net = {}
    nxt = 1
    for i in np.unique(lab):
        if i == 0: continue
        n = lab2net.get(find((tag.strip(), int(i))))
        if n is None: continue
        if n not in idx2net: idx2net[n] = nxt; nxt += 1
        netidx[lab == i] = idx2net[n]
    P("\n  %s : %d nets present on this layer" % (tag, nxt - 1))
    found = {}
    for k in range(3, 16):          # 3 px = 0.06 mm ... 15 px = 0.30 mm
        st = np.ones((2 * k + 1, 2 * k + 1), dtype=bool)
        mx = ndimage.grey_dilation(netidx, footprint=st)
        mn = ndimage.grey_erosion(np.where(netidx > 0, netidx, 10 ** 6), footprint=st)
        conf = (mx != mn) & (mn > 0) & (mx > 0) & (mx < 10 ** 6)
        ys, xs = np.where(conf)
        for t in range(0, len(ys), max(1, len(ys) // 3000)):
            y, x = ys[t], xs[t]
            a = [kk for kk, vv in idx2net.items() if vv == int(mn[y, x])]
            b = [kk for kk, vv in idx2net.items() if vv == int(mx[y, x])]
            if not a or not b: continue
            key = tuple(sorted((a[0], b[0])))
            d = 2 * k * RES
            if key not in found or d < found[key][0]:
                found[key] = (d, XMIN + x * RES, YMIN + y * RES)
    real = {k: v for k, v in found.items() if v[0] > 0.06}
    P("      %d net pairs separated by < 0.30 mm" % len(real))
    for key in sorted(real, key=lambda k: real[k][0])[:30]:
        d, xx, yy = real[key]
        P("        %-14s <-> %-14s  gap ~%.3f mm   at (%7.2f, %7.2f)" % (key[0], key[1], d, xx, yy))
    if real:
        P("      >>> MINIMUM: %.3f mm" % min(v[0] for v in real.values()))
    else:
        P("      >>> MINIMUM: >= 0.30 mm")

with open(os.path.join(R, 'a13_widths.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a13_widths.txt]")
