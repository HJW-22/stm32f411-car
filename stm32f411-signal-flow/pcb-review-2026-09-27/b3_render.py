# -*- coding: utf-8 -*-
"""把 U2 输入这一片的铜渲染成 PNG，好对齐"缝在哪"。"""
import sys, os, json, io
import numpy as np
from PIL import Image, ImageDraw
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Gerber, Drill

R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27')
RES = 0.01
X0, Y0, X1, Y1 = 63.0, 22.5, 72.0, 31.5
NX = int((X1 - X0) / RES) + 1
NY = int((Y1 - Y0) / RES) + 1
MIL = 0.0254

fp = json.load(open(os.path.join(G27, 'FlyingProbeTesting.json'), encoding='utf-8'))
pins = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]

def pxi(x, y): return int(round((x - X0) / RES)), int(round((y - Y0) / RES))

def build(G):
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

gtl = Gerber(os.path.join(G27, 'Gerber_TopLayer.GTL'))
gbl = Gerber(os.path.join(G27, 'Gerber_BottomLayer.GBL'))
MT = build(gtl); MB = build(gbl)

# 合成图：R=顶层铜  B=底层铜  G=背景
img = np.zeros((NY, NX, 3), dtype=np.uint8)
img[..., 2] = 40
img[MB] = [40, 90, 200]      # 底层 = 蓝
img[MT] = [200, 60, 60]      # 顶层 = 红
img[MT & MB] = [160, 60, 160]  # 都有 = 紫

im = Image.fromarray(img).transpose(Image.FLIP_TOP_BOTTOM)
d = ImageDraw.Draw(im)
# 1mm 网格
for gx in range(int(X0), int(X1) + 1):
    i = int((gx - X0) / RES)
    d.line([(i, 0), (i, NY)], fill=(70, 70, 70), width=1)
    d.text((i + 2, 2), str(gx), fill=(200, 200, 200))
for gy in range(int(Y0), int(Y1) + 1):
    j0 = int((gy - Y0) / RES)
    d.line([(0, NY - j0), (NX, NY - j0)], fill=(70, 70, 70), width=1)
    d.text((2, NY - j0 - 12), str(gy), fill=(200, 200, 200))

# 标焊盘
for name in ('U2_3', 'C4_2', 'C5_2', 'R2_1', 'Q1_1', 'Q1_2', 'Q1_3', 'U2_4', 'C4_1', 'C5_1'):
    hit = [p for p in pins if p['PIN_NAME'] == name]
    if not hit: continue
    x, y = hit[0]['PIN_X'] * MIL, hit[0]['PIN_Y'] * MIL
    if not (X0 <= x <= X1 and Y0 <= y <= Y1): continue
    i, j = pxi(x, y)
    d.ellipse([i - 6, NY - j - 6, i + 6, NY - j + 6], outline=(255, 255, 0), width=2)
    d.text((i + 8, NY - j - 6), "%s %s" % (name, hit[0]['NET_NAME'][:10]), fill=(255, 255, 0))

out = os.path.join(R, "u2_vin_copper.png")
im.save(out)
print("saved:", out, im.size)
print("红=顶层铜  蓝=底层铜  紫=双层都有  黄圈=焊盘")
