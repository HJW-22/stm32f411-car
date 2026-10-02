# -*- coding: utf-8 -*-
"""v3 FINAL: per-net trace widths, minimum clearance, thermal/pour, antenna keep-out,
plus 09-26 vs 09-27 netlist diff (from FlyingProbeTesting.json)."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27, G26 = os.path.join(R, 'g27'), os.path.join(R, 'g26')
RES = 0.04
MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)

MT = np.load(os.path.join(R, '_MT.npy'))
MB = np.load(os.path.join(R, '_MB.npy'))
labT = np.load(os.path.join(R, '_labT.npy'))
labB = np.load(os.path.join(R, '_labB.npy'))
XMIN, YMIN, XMAX, YMAX = -7.0, -1.0, 86.0, 59.0
NX, NY = MT.shape[1], MT.shape[0]

def px(x, y):
    return int((x - XMIN) / RES), int((y - YMIN) / RES)

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]

# ---------------- 1. NETLIST DIFF 09-26 vs 09-27 ----------------
P("=" * 100); P("1. NETLIST DIFF  09-26  ->  09-27   (source: FlyingProbeTesting.json of each Gerber zip)"); P("=" * 100)
fp26 = json.load(open(os.path.join(G26, 'FlyingProbeTesting.json'), encoding='utf-8'))
p26 = [dict(zip(fp26['pins']['fields'], r)) for r in fp26['pins']['rows']]
def m(p): return (p['PIN_NAME'], p['NET_NAME'])
d26 = {}
for p in p26: d26[p['PIN_NAME']] = p['NET_NAME']
d27 = {p['PIN_NAME']: p['NET_NAME'] for p in pins}
P("  pins 09-26 = %d   09-27 = %d" % (len(p26), len(pins)))
n26 = set(v for v in d26.values()); n27 = set(v for v in d27.values())
P("  nets 09-26 = %d   09-27 = %d" % (len(n26), len(n27)))
P("  nets only in 09-26 : %s" % sorted(n26 - n27))
P("  nets only in 09-27 : %s" % sorted(n27 - n26))
chg = [(k, d26[k], d27[k]) for k in sorted(set(d26) & set(d27)) if d26[k] != d27[k]]
P("  PINS WHOSE NET CHANGED: %d" % len(chg))
for k, a, b in chg:
    P("      %-16s %-16s -> %s" % (k, a, b))
add = sorted(set(d27) - set(d26)); rem = sorted(set(d26) - set(d27))
P("  pins only in 09-27 (%d): %s" % (len(add), add))
P("  pins only in 09-26 (%d): %s" % (len(rem), rem))
# component-level diff
def comps(f):
    return {r[1] for r in f['components']['rows']}
c26, c27 = comps(fp26), comps(fp)
P("  components 09-26 = %d  09-27 = %d ; added=%s removed=%s"
  % (len(c26), len(c27), sorted(c27 - c26), sorted(c26 - c27)))

# ---------------- 2. PER-NET TRACE WIDTH ----------------
P("\n" + "=" * 100); P("2. PER-NET TRACE WIDTH / LENGTH  (traces assigned to nets via copper raster labels)"); P("=" * 100)
gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))

# component->net map for label lookup
root_of = {}
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL
    lab = labT if p['LAYER'] == 'T' else labB
    i, j = px(x, y)
    if 0 <= i < NX and 0 <= j < NY and lab[j, i] > 0:
        root_of[(p['LAYER'], int(lab[j, i]))] = p['NET_NAME']

netw = {}
for tag, G, lab in (('T', gtl, labT), ('B', gbl, labB)):
    for (x1, y1, x2, y2, w) in G.draws:
        mx, my = (x1 + x2) / 2, (y1 + y2) / 2
        i, j = px(mx, my)
        net = '?'
        if 0 <= i < NX and 0 <= j < NY and lab[j, i] > 0:
            net = root_of.get((tag, int(lab[j, i])), '?')
        L = math.hypot(x2 - x1, y2 - y1)
        k = (net, round(w, 4), tag)
        c, t = netw.get(k, (0, 0.0))
        netw[k] = (c + 1, t + L)

focus = ['VIN_12V', 'VCC_+5V', 'VCC_+3.3V', 'PWM_OUT_L1', 'PWM_OUT_L2', 'PWM_OUT_R1', 'PWM_OUT_R2',
         'GND', 'PA0', 'PA1', 'PA2', 'PA3', 'BAT_ADC', 'ADC_KEY', 'ESP_TX', 'ESP_RX', 'BT_TX', 'BT_RX',
         'I2C1_SCL', 'I2C1_SDA', 'ENC_L_A', 'ENC_L_B', 'ENC_R_A', 'ENC_R_B', 'TFT_BLK', 'PB3']
for net in focus:
    rows = [(w, c, t, L) for (n, w, t), (c, L) in netw.items() if n == net]
    if not rows: continue
    P("\n  --- %s" % net)
    for w, c, t, L in sorted(rows, key=lambda r: -r[3]):
        P("      %s  width %7.4f mm (%6.2f mil)  segs=%-4d  len=%8.2f mm" % (t, w, w / MIL, c, L))

P("\n  === GLOBAL WIDTH HISTOGRAM (all nets) ===")
glob = {}
for (n, w, t), (c, L) in netw.items():
    a, b = glob.get(w, (0, 0.0))
    glob[w] = (a + c, b + L)
for w in sorted(glob):
    c, L = glob[w]
    P("      %7.4f mm (%6.2f mil)  segs=%-5d len=%9.2f mm" % (w, w / MIL, c, L))

P("\n  === NETS CARRIED BY THE WIDEST CLASSES ===")
for target in (0.889, 0.8, 0.635):
    s = {}
    for (n, w, t), (c, L) in netw.items():
        if abs(w - target) < 0.002:
            s[n] = s.get(n, 0.0) + L
    P("      width %.3f mm -> %s" % (target, {k: round(v, 1) for k, v in sorted(s.items(), key=lambda kv: -kv[1])}))

# ---------------- 3. MINIMUM CLEARANCE ----------------
P("\n" + "=" * 100); P("3. MINIMUM COPPER-CLEARANCE BETWEEN DIFFERENT NETS  (progressive dilation on the raster)"); P("=" * 100)
# label net per connected copper island; find the smallest dilation k at which two different nets touch
allc = [labT, labB]
netlab = {}
for tag, lab, n in (('T', labT, labT.max()), ('B', labB, labB.max())):
    for i in range(1, int(n) + 1):
        netlab[(tag, i)] = None
# assign nets from pins
for p in pins:
    x = p['PIN_X'] * MIL; y = p['PIN_Y'] * MIL
    lab = labT if p['LAYER'] == 'T' else labB
    i, j = px(x, y)
    if 0 <= i < NX and 0 <= j < NY and lab[j, i] > 0:
        k = ('T', int(lab[j, i])) if p['LAYER'] == 'T' else ('B', int(lab[j, i]))
        if netlab.get(k) is None: netlab[k] = p['NET_NAME']

def merged_check():
    """build a net-index map and report conflicts when dilated by k"""
    res = []
    for k in range(1, 9):
        st = np.ones((2 * k + 1, 2 * k + 1), dtype=bool)
        dt = ndimage.grey_dilation(labT, footprint=st)
        db = ndimage.grey_dilation(labB, footprint=st)
        res.append((k, dt, db))
    return res

# simpler + exact: for each empty pixel find its 2 nearest distinct labels using distance transform indices
P("  (using exact nearest-label distance transform on each layer)")
struct = np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=bool)
for tag, M, lab in (('TOP   ', MT, labT), ('BOTTOM', MB, labB)):
    empty = ~M
    dist, (iy, ix) = ndimage.distance_transform_edt(empty, return_indices=True)
    # nearest label for each empty pixel
    near = lab[iy, ix]
    # find, for pixels where the nearest label is L, the min distance at which ANOTHER label appears
    pairs = {}
    H, W = lab.shape
    for k in range(1, 7):
        st = np.ones((2 * k + 1, 2 * k + 1), dtype=bool)
        dz = ndimage.grey_dilation(lab, footprint=st)
        dm = ndimage.grey_erosion(np.where(lab > 0, lab, 10 ** 6), footprint=st)
        # conflicts: pixel whose dilated neighbourhood contains >=2 different non-zero labels
        diff = (dz != near) & (dz > 0) & (near > 0) & (dist >= k - 1) & (dist <= k)
        ys, xs = np.where(diff)
        for yx in range(0, len(ys), max(1, len(ys) // 4000)):
            y, x = ys[yx], xs[yx]
            a = netlab.get((tag.strip(), int(near[y, x])))
            b = netlab.get((tag.strip(), int(dz[y, x])))
            if a and b and a != b:
                key = tuple(sorted((a, b)))
                d = (2 * k) * RES
                if key not in pairs or d < pairs[key][0]:
                    pairs[key] = (d, XMIN + x * RES, YMIN + y * RES)
    P("\n  %s : %d net-pairs closer than 0.48 mm" % (tag, len(pairs)))
    for key in sorted(pairs, key=lambda k2: pairs[k2][0])[:28]:
        d, xx, yy = pairs[key]
        P("      %-14s <-> %-14s  gap ~%.3f mm   near (%7.2f, %7.2f)" % (key[0], key[1], d, xx, yy))

# ---------------- 4. ANTENNA KEEP-OUT ----------------
P("\n" + "=" * 100); P("4. U9 ESP8266 ANTENNA KEEP-OUT"); P("=" * 100)
P("  module body (from PCB silk rect)  x[-1.331 .. 18.669]  y[-14.252 .. 15.748]  = 20.00 x 30.00 mm")
P("  antenna meander (silk)            x[ 7.203 .. 16.129]  y[-12.065 .. -4.445]")
P("  board bottom edge = y 0.000  ->  the antenna is ENTIRELY OFF-BOARD")
for tag, M in (('TOP', MT), ('BOTTOM', MB)):
    ys, xs = np.where(M)
    P("  %-7s copper bbox: x[%.4f .. %.4f]  y[%.4f .. %.4f]" % (tag, XMIN + xs.min() * RES, XMIN + xs.max() * RES,
                                                              YMIN + ys.min() * RES, YMIN + ys.max() * RES))
def zone(M, x0, y0, x1, y1):
    i0, j0 = px(x0, y0); i1, j1 = px(x1, y1)
    i0 = max(0, i0); j0 = max(0, j0); i1 = min(NX, i1); j1 = min(NY, j1)
    if i1 <= i0 or j1 <= j0: return 0.0
    return M[j0:j1, i0:i1].sum() * RES * RES
for name, (a, b, c, d) in {
        'antenna meander + 15mm front  y[-27.1 .. -4.4]': (2.0, -27.1, 16.2, -4.4),
        'antenna meander itself         y[-12.1 .. -4.4]': (2.0, -12.1, 16.2, -4.4),
        'module body region             y[ -4.4 .. 15.7]': (2.0, -4.4, 16.2, 15.7),
        'board strip just above edge    y[  0.0 ..  6.0]': (2.0, 0.0, 16.2, 6.0),
}.items():
    P("  copper area  %-46s  TOP=%8.3f mm^2   BOTTOM=%8.3f mm^2" % (name, zone(MT, a, b, c, d), zone(MB, a, b, c, d)))

# ---------------- 5. THERMAL / LDO ----------------
P("\n" + "=" * 100); P("5. TLV75733 (U3) LOCAL COPPER AREA  (datasheet asks >=250 mm^2 for low thetaJA)"); P("=" * 100)
u3 = [p for p in pins if p['PIN_NAME'].startswith('U3_')]
if u3:
    cx = sum(p['PIN_X'] * MIL for p in u3) / len(u3)
    cy = sum(p['PIN_Y'] * MIL for p in u3) / len(u3)
    P("  U3 centre = (%.3f, %.3f)" % (cx, cy))
    for r in (10, 15, 20, 25):
        a = zone(MT, cx - r, cy - r, cx + r, cy + r)
        b = zone(MB, cx - r, cy + r - 2 * r, cx + r, cy + r)
        b = zone(MB, cx - r, cy - r, cx + r, cy + r)
        P("    %2d x %2d mm window (=%4d mm^2 area)  TOP copper %7.2f mm^2   BOTTOM %7.2f mm^2" % (r, r, 4 * r * r, a, b))

# ---------------- 6. SOLDER MASK / VIA TENTING / TESTPOINTS ----------------
P("\n" + "=" * 100); P("6. SOLDER MASK + DRILL SUMMARY"); P("=" * 100)
gts = Gerber(os.path.join(G27, 'Gerber_TopSolderMaskLayer.GTS'))
gbs = Gerber(os.path.join(G27, 'Gerber_BottomSolderMaskLayer.GBS'))
P("  GTS apertures=%s" % {k: v.params for k, v in sorted(gts.apertures.items())})
P("  GBS apertures=%s" % {k: v.params for k, v in sorted(gbs.apertures.items())})
dv = Drill(os.path.join(G27, 'Drill_PTH_Through_Via.DRL'))
P("  vias = %d ; openings on GTS/GBS at via coords:" % len(dv.holes))
def has_flash(G, x, y, tol=0.02):
    return any(abs(fx - x) <= tol and abs(fy - y) <= tol for (fx, fy, ac) in G.flashes)
n_t = sum(1 for (x, y, d, t) in dv.holes if has_flash(gts, x, y))
n_b = sum(1 for (x, y, d, t) in dv.holes if has_flash(gbs, x, y))
P("     via openings found on top mask: %d / %d    bottom mask: %d / %d" % (n_t, len(dv.holes), n_b, len(dv.holes)))
P("     -> %s" % ("VIAS ARE TENTED (mask covered) on both sides" if n_t == 0 and n_b == 0 else "SOME VIAS ARE EXPOSED"))

with open(os.path.join(R, 'a11_final.txt'), 'w', encoding='utf-8') as f:
    f.write(out.getvalue())
P("\n[saved a11_final.txt]")
