# -*- coding: utf-8 -*-
"""v6: FIXED min-clearance + minimum current-path width (erosion test) per power net."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Drill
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
for (x, y, dia, t) in dpth.holes:
    q = pxi(x, y)
    if not q: continue
    i, j = q
    a, b = int(labT[j, i]), int(labB[j, i])
    if a > 0 and b > 0: union(('T', a), ('B', b))

lab2net = {}
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL
    lab = labT if p['LAYER'] == 'T' else labB
    q = pxi(x, y)
    if not q: continue
    i, j = q
    c = int(lab[j, i])
    if c > 0 and p['NET_NAME']:
        lab2net.setdefault(find((p['LAYER'], c)), p['NET_NAME'])

def netmask(netname, tag=None):
    m = np.zeros_like(MT)
    for tagx, lab, M, n in (('T', labT, MT, int(labT.max())), ('B', labB, MB, int(labB.max()))):
        if tag and tagx != tag: continue
        sel = np.zeros(n + 1, dtype=bool)
        for i in range(1, n + 1):
            if lab2net.get(find((tagx, i))) == netname: sel[i] = True
        if sel.any(): m |= sel[lab]
    return m

# ---------------- MIN CLEARANCE ----------------
P("=" * 100); P("A) MINIMUM COPPER CLEARANCE BETWEEN DIFFERENT NETS"); P("=" * 100)
for tagx, M, lab in (('T', MT, labT), ('B', MB, labB)):
    netidx = np.zeros_like(lab)
    idx2net = {}; nxt = 1
    for i in np.unique(lab):
        if i == 0: continue
        nm = lab2net.get(find((tagx, int(i))))
        if nm is None: continue
        if nm not in idx2net: idx2net[nm] = nxt; nxt += 1
        netidx[lab == i] = idx2net[nm]
    rev = {v: k for k, v in idx2net.items()}
    P("\n  --- layer %s : %d nets" % (tagx, nxt - 1))
    found = {}
    for k in range(4, 20):
        st = np.ones((2 * k + 1, 2 * k + 1), dtype=bool)
        mx = ndimage.grey_dilation(netidx, footprint=st)
        mnv = np.where(netidx > 0, netidx, 10 ** 6)
        mn = ndimage.grey_erosion(mnv, footprint=st)
        conf = (mx != mn) & (mn > 0) & (mn < 10 ** 6) & (mx < 10 ** 6)
        ys, xs = np.where(conf)
        if len(ys) == 0: continue
        for t in range(0, len(ys), max(1, len(ys) // 2000)):
            y, x = int(ys[t]), int(xs[t])
            a = rev.get(int(mn[y, x])); b = rev.get(int(mx[y, x]))
            if not a or not b: continue
            key = tuple(sorted((a, b)))
            d = 2 * k * RES
            if key not in found or d < found[key][0]:
                found[key] = (d, XMIN + x * RES, YMIN + y * RES)
    real = {k: v for k, v in found.items() if v[0] > 0.055}
    P("      %d net-pairs closer than 0.40 mm" % len(real))
    for key in sorted(real, key=lambda k: real[k][0])[:24]:
        d, xx, yy = real[key]
        P("        %-14s <-> %-14s  ~%.3f mm  at (%7.2f, %7.2f)" % (key[0], key[1], d, xx, yy))
    if real:
        P("      >>> MINIMUM CLEARANCE on %s = %.3f mm" % (tagx, min(v[0] for v in real.values())))

# ---------------- MIN CURRENT-PATH WIDTH ----------------
P("\n" + "=" * 100)
P("B) MINIMUM CONDUCTOR WIDTH ALONG THE CURRENT PATH (morphological erosion test)")
P("=" * 100)
targets = {
    'VIN_12V':  ('U1_2', ['U6_5', 'U7_5']),
    'VCC_+5V':  ('U2_5', ['U9_6', 'CN1_6', 'U3_1']),
    'VCC_+3.3V': ('U3_5', ['U5_20', 'U5_38', 'CN3_2', 'CN4_2', 'CN2_1']),
    'PWM_OUT_L1': ('U6_6', ['CN3_1']),
    'PWM_OUT_L2': ('U6_8', ['CN3_6']),
    'PWM_OUT_R1': ('U7_6', ['CN4_1']),
    'PWM_OUT_R2': ('U7_8', ['CN4_6']),
}
padpos = {}
for p in pins:
    padpos.setdefault(p['PIN_NAME'], (p['PIN_X'] * MIL, p['PIN_Y'] * MIL))

for net, (src, dsts) in targets.items():
    m = netmask(net)
    # seed point
    if src not in padpos: 
        P("  %-12s source %s not found" % (net, src)); continue
    sx, sy = padpos[src]
    q = pxi(sx, sy)
    if not q or not m[q[1], q[0]]:
        # find nearest copper pixel of this net
        ys, xs = np.where(m)
        if len(ys) == 0: P("  %-12s no copper" % net); continue
        d2 = (xs - q[0]) ** 2 + (ys - q[1]) ** 2
        t = int(np.argmin(d2)); q = (int(xs[t]), int(ys[t]))
    st = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
    best = 0
    for k in range(1, 60):
        er = ndimage.binary_erosion(m, structure=st, iterations=k)
        if not er[q[1], q[0]]: break
        lab2, _ = ndimage.label(er, structure=st)
        seed = lab2[q[1], q[0]]
        ok = False
        for dname in dsts:
            if dname not in padpos: continue
            dx, dy = padpos[dname]
            # search a small window around the destination pad for the same component
            di, dj = pxi(dx, dy)
            win = 40
            sub = lab2[max(0, dj - win):dj + win + 1, max(0, di - win):di + win + 1]
            if (sub == seed).any(): ok = True; break
        if ok: best = k
        else: break
    width = 2 * best * RES
    # total net copper length estimate & minimum-area
    P("  %-12s  min continuous width along %s -> %s : %6.3f mm (%5.1f mil)"
      % (net, src, ",".join(dsts), width, width / MIL))

# ---------------- IPC-2221 CURRENT CAPACITY TABLE ----------------
P("\n" + "=" * 100)
P("C) IPC-2221 CURRENT CAPACITY (external layer, 1 oz = 35 um) FOR THE ACTUAL WIDTHS")
P("=" * 100)
def ipc(w_mm, dT, oz=1.0, internal=False):
    k = 0.024 if internal else 0.048
    A = w_mm / 0.0254 * (1.378 * oz)          # mil^2
    return k * (dT ** 0.44) * (A ** 0.725)
for w in (0.2032, 0.254, 0.3, 0.508, 0.6, 0.635, 0.8, 0.889):
    P("    width %6.3f mm (%5.2f mil) 1oz ext :  I@10C=%5.2f A   I@20C=%5.2f A   I@30C=%5.2f A"
      % (w, w / MIL, ipc(w, 10), ipc(w, 20), ipc(w, 30)))
P("\n    required for 3.2 A @10C rise : %.3f mm    @20C : %.3f mm    @30C : %.3f mm"
  % tuple((3.2 / (0.048 * (dT ** 0.44))) ** (1 / 0.725) / 1.378 * 0.0254 for dT in (10, 20, 30)))
P("    required for 6.65 A @10C rise: %.3f mm    @20C : %.3f mm    @30C : %.3f mm"
  % tuple((6.65 / (0.048 * (dT ** 0.44))) ** (1 / 0.725) / 1.378 * 0.0254 for dT in (10, 20, 30)))
P("\n    copper thickness options: 1oz=35um, 2oz=70um (JLC 2-layer 2oz is a paid option)")
for w in (0.889, 3.0, 5.0):
    P("    pour/track %5.3f mm 2oz ext: I@20C=%5.2f A  I@30C=%5.2f A" % (w, ipc(w, 20, 2), ipc(w, 30, 2)))

with open(os.path.join(R, 'a14_clear.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a14_clear.txt]")
