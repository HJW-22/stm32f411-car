# -*- coding: utf-8 -*-
"""放大 U2.3（TPS62933 VIN）周围 1.6mm，看那根细脖子。"""
import sys, os, json
import numpy as np
from PIL import Image, ImageDraw
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
CX, CY = 68.063, 29.477      # U2.3
HALF = 0.8
RES = 0.002
X0, Y0, X1, Y1 = CX - HALF, CY - HALF, CX + HALF, CY + HALF
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]

def build_top():
    G = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
    m = np.zeros((NY, NX), dtype=bool)
    for poly in G.regions:
        if len(poly) < 3: continue
        v = np.asarray(poly, float); xa, ya = v[:, 0], v[:, 1]
        xb, yb = np.roll(xa, -1), np.roll(ya, -1)
        r0 = max(0, int((min(ya.min(), yb.min()) - Y0) / RES)); r1 = min(NY - 1, int((max(ya.max(), yb.max()) - Y0) / RES) + 1)
        for r in range(r0, r1 + 1):
            yy = Y0 + (r + .5) * RES
            sel = ((ya <= yy) & (yb > yy)) | ((yb <= yy) & (ya > yy))
            if not sel.any(): continue
            p1, q1, p2, q2 = xa[sel], ya[sel], xb[sel], yb[sel]
            t = (yy - q1) / (q2 - q1); xs = p1 + t * (p2 - p1)
            dd = np.where(q2 > q1, 1, -1); o = np.argsort(xs, kind='stable'); xs = xs[o]; dd = dd[o]
            w = np.cumsum(dd); ep = ((xs - X0) / RES).astype(int); s = None; pv = 0
            for i in range(len(xs)):
                if pv == 0 and w[i] != 0: s = ep[i]
                elif pv != 0 and w[i] == 0:
                    a = max(0, s); b = min(NX, ep[i])
                    if b > a: m[r, a:b] = True
                pv = w[i]
    for (a, b, c, d, w) in G.draws:
        if w <= 0: continue
        rr = w / 2 + RES
        if max(a, c) < X0 - rr or min(a, c) > X1 + rr or max(b, d) < Y0 - rr or min(b, d) > Y1 + rr: continue
        i0 = max(0, int((min(a, c) - rr - X0) / RES)); i1 = min(NX - 1, int((max(a, c) + rr - X0) / RES) + 1)
        j0 = max(0, int((min(b, d) - rr - Y0) / RES)); j1 = min(NY - 1, int((max(b, d) + rr - Y0) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        xs = X0 + (np.arange(i0, i1 + 1) + .5) * RES; ys = Y0 + (np.arange(j0, j1 + 1) + .5) * RES
        dx = xs[None, :] - a; dy = ys[:, None] - b
        L2 = (c - a) ** 2 + (d - b) ** 2
        t = np.clip((dx * (c - a) + dy * (d - b)) / L2, 0, 1) if L2 > 1e-12 else np.zeros_like(dx)
        m[j0:j1 + 1, i0:i1 + 1] |= ((xs[None, :] - (a + t * (c - a))) ** 2 + (ys[:, None] - (b + t * (d - b))) ** 2) <= (w / 2 + .5 * RES) ** 2
    for (fx, fy, ac) in G.flashes:
        ap = G.apertures.get(ac)
        if not ap: continue
        rr = max(ap.w, ap.h) / 2 + RES
        if not (X0 - rr <= fx <= X1 + rr and Y0 - rr <= fy <= Y1 + rr): continue
        i0 = max(0, int((fx - rr - X0) / RES)); i1 = min(NX - 1, int((fx + rr - X0) / RES) + 1)
        j0 = max(0, int((fy - rr - Y0) / RES)); j1 = min(NY - 1, int((fy + rr - Y0) / RES) + 1)
        if i1 < i0 or j1 < j0: continue
        xs = X0 + (np.arange(i0, i1 + 1) + .5) * RES; ys = Y0 + (np.arange(j0, j1 + 1) + .5) * RES
        m[j0:j1 + 1, i0:i1 + 1] |= (np.abs(xs[None, :] - fx) <= ap.w / 2 + .5 * RES) & (np.abs(ys[:, None] - fy) <= ap.h / 2 + .5 * RES)
    return m

MT = build_top()
img = np.zeros((NY, NX, 3), dtype=np.uint8)
img[..., 2] = 25
img[MT] = [210, 70, 70]
im = Image.fromarray(img).transpose(Image.FLIP_TOP_BOTTOM)
d = ImageDraw.Draw(im)
S = 1 / RES
for gx in [CX - 0.5, CX - 0.25, CX, CX + 0.25, CX + 0.5]:
    i = int((gx - X0) / RES)
    d.line([(i, 0), (i, NY)], fill=(60, 60, 60))
for gy in [CY - 0.5, CY - 0.25, CY, CY + 0.25, CY + 0.5]:
    j = int((gy - Y0) / RES)
    d.line([(0, NY - j), (NX, NY - j)], fill=(60, 60, 60))
for p in pins:
    if p['PIN_NAME'] not in ('U2_3', 'U2_4', 'U2_2', 'U2_5'): continue
    x, y = p['PIN_X'] * MIL, p['PIN_Y'] * MIL
    if not (X0 <= x <= X1 and Y0 <= y <= Y1): continue
    i, j = int((x - X0) / RES), int((y - Y0) / RES)
    d.ellipse([i - 3, NY - j - 3, i + 3, NY - j + 3], outline=(0, 255, 0), width=2)
    d.text((i + 5, NY - j), "%s %s" % (p['PIN_NAME'], p['NET_NAME'][:9]), fill=(0, 255, 0))
d.text((6, 6), "0.25mm grid, red = TOP copper only, centre = U2.3 (TPS62933 VIN)", fill=(255, 255, 255))
out = os.path.join(R, "u2_vin_zoom.png")
im.resize((NX * 1, NY * 1)).save(out)
print("saved", out, im.size)
