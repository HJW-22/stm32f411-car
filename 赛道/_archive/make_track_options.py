# -*- coding: utf-8 -*-
"""
赛道方案对比图：大字"2"（三车道蛇形） vs 两条大直道（回形针闭环）

坐标系（俯视）：区域 250（左右）× 300（纵深）cm，左下角为原点。
现有 3 m 直线：竖直、偏左，x = 35。
"""
import math
from PIL import Image, ImageDraw, ImageFont

OUT = r"C:\Users\16117\Desktop\Harness\赛道"
S = 5.4
W_CM, H_CM = 250.0, 300.0
EX_X = 35.0                    # 现有 3 m 直线的 x 位置

FT = r"C:\Windows\Fonts\msyh.ttc"
FTB = r"C:\Windows\Fonts\msyhbd.ttc"
F_TITLE = ImageFont.truetype(FTB, 44)
F_SUB = ImageFont.truetype(FT, 23)
F_H = ImageFont.truetype(FTB, 28)
F_L = ImageFont.truetype(FT, 22)
F_M = ImageFont.truetype(FT, 20)
F_S = ImageFont.truetype(FT, 17)

C_AREA = (250, 250, 245)
C_GRID = (233, 233, 226)
C_GRID2 = (219, 219, 210)
C_EDGE = (140, 140, 140)
C_EXIST = (120, 120, 120)
C_NEW = (28, 100, 200)
C_RED = (214, 45, 32)
C_TXT = (32, 32, 32)
C_TXT2 = (95, 95, 95)


class Panel:
    def __init__(self, img, ox, oy, title, tag, color):
        self.img, self.d = img, ImageDraw.Draw(img)
        self.OX, self.OY = ox, oy
        self.title, self.tag, self.color = title, tag, color
        self.W = W_CM * S
        self.H = H_CM * S

    def P(self, x, y):
        return (self.OX + x * S, self.OY - y * S)

    def line(self, p1, p2, w, fill):
        self.d.line([self.P(*p1), self.P(*p2)], fill=fill, width=int(round(w)))

    def poly(self, pts, w, fill):
        for i in range(len(pts) - 1):
            self.line(pts[i], pts[i + 1], w, fill)

    def circ(self, p, r, fill, outline=None, ow=2):
        cx, cy = self.P(*p)
        self.d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fill, outline=outline, width=ow)

    def txt(self, p, s, font, fill=C_TXT, anchor="ma", bg=None):
        x, y = self.P(*p)
        if bg:
            bb = self.d.textbbox((x, y), s, font=font, anchor=anchor)
            self.d.rectangle([bb[0] - 4, bb[1] - 2, bb[2] + 4, bb[3] + 2], fill=bg)
        self.d.text((x, y), s, font=font, fill=fill, anchor=anchor)

    def px(self, p, s, font, fill=C_TXT, anchor="la"):
        self.d.text(p, s, font=font, fill=fill, anchor=anchor)

    def arrow(self, x, y, ang, color=C_TXT, size=15):
        cx, cy = self.P(x, y)
        a = math.radians(ang)
        pts = []
        for dd, off in ((0, 0), (size, 152), (size, 208)):
            r = math.radians(off)
            pts.append((cx + dd * math.cos(a + r), cy - dd * math.sin(a + r)))
        self.d.polygon(pts, fill=color)

    def base(self):
        x0, y0 = self.P(0, H_CM)
        x1, y1 = self.P(W_CM, 0)
        self.d.rectangle([x0, y0, x1, y1], fill=C_AREA)
        for g in range(0, int(W_CM) + 1, 50):
            self.line((g, 0), (g, H_CM), 1, C_GRID2 if g % 100 == 0 else C_GRID)
        for g in range(0, int(H_CM) + 1, 50):
            self.line((0, g), (W_CM, g), 1, C_GRID2 if g % 100 == 0 else C_GRID)
        self.d.rectangle([x0, y0, x1, y1], outline=C_EDGE, width=3)
        for g in range(0, int(W_CM) + 1, 50):
            px, py = self.P(g, 0)
            self.d.line([px, py, px, py + 12], fill=C_EDGE, width=2)
            self.px((px, py + 17), str(g), F_S, C_TXT2, "ma")
        for g in range(0, int(H_CM) + 1, 50):
            px, py = self.P(0, g)
            self.d.line([px - 12, py, px, py], fill=C_EDGE, width=2)
            self.px((px - 17, py), str(g), F_S, C_TXT2, "rm")
        # 标题
        self.px((x0, self.OY - self.H - 92), self.tag, F_H, self.color)
        self.px((x0, self.OY - self.H - 54), self.title, F_L, C_TXT)


def draw():
    pw, ph = W_CM * S, H_CM * S
    LM, TM = 130, 250
    GAP, CAP = 150, 470
    CW = int(LM * 2 + pw * 2 + GAP)
    CH = int(TM + ph + CAP)
    img = Image.new("RGB", (CW, CH), (255, 255, 255))
    d = ImageDraw.Draw(img)

    d.text((60, 40), "赛道方案对比 · 区域 2.5 m（左右）× 3.0 m（纵深）", font=F_TITLE, fill=C_TXT)
    d.text((62, 100), "灰色 = 你现有的 3 m 直线（偏左，x=35）｜蓝色 = 要新贴的胶带｜红色 = 十字 / 起终点线",
           font=F_SUB, fill=C_TXT2)

    TW = 1.8 * S

    # ============================================================ 甲 · 大字"2"
    a = Panel(img, LM, TM + ph, "大字“2”（三车道蛇形 · 开环）", "甲", (28, 100, 200))
    a.base()
    a.line((EX_X, 0), (EX_X, H_CM), TW, C_EXIST)
    L1, L2, L3 = 35.0, 130.0, 225.0
    y1, y2 = 20.0, 280.0
    a.line((L1, y2), (L2, y2), TW, C_NEW)          # 顶部连接：车道 1 → 车道 2
    a.line((L2, y2), (L2, y1), TW, C_NEW)          # 车道 2（向下）
    a.line((L2, y1), (L3, y1), TW, C_NEW)          # 底部连接：车道 2 → 车道 3
    a.line((L3, y1), (L3, y2), TW, C_NEW)          # 车道 3（向上）
    for x, y, ang in ((L1, 120, 90), (L1, 240, 90), (L2, 220, 270), (L2, 60, 270),
                      (L3, 60, 90), (L3, 220, 90)):
        a.arrow(x + 14, y, ang, C_NEW)
    # 起终点 + 两个十字
    a.line((L1 - 12, 60), (L1 + 12, 60), TW, C_RED)
    a.line((L3 - 12, 260), (L3 + 12, 260), TW, C_RED)
    a.line((L1 - 40, 190), (L1 + 40, 190), TW, C_RED)
    a.line((L2 - 40, 90), (L2 + 40, 90), TW, C_RED)
    for (mx, my, s) in ((L1, 60, "起"), (L1, 190, "十"), (L2, 90, "十"), (L3, 260, "终")):
        a.circ((mx, my + 26), 17, (255, 255, 255), C_RED, 3)
        a.d.text(a.P(mx, my + 26), s, font=F_S, fill=C_RED, anchor="mm")
    a.txt((L1, y2 + 16), "现有 3 m 直线（车道 1，白用）", F_S, C_EXIST, "ma", C_AREA)

    # ============================================================ 乙 · 回形针闭环
    b = Panel(img, LM + pw + GAP, TM + ph, "两条大直道（回形针 · 闭环）", "乙", (24, 150, 80))
    b.base()
    b.line((EX_X, 0), (EX_X, H_CM), TW, C_EXIST)
    R1, R2 = 35.0, 225.0
    yy1, yy2 = 20.0, 280.0
    b.line((R1, yy2), (R2, yy2), TW, C_NEW)        # 顶
    b.line((R2, yy2), (R2, yy1), TW, C_NEW)        # 车道 2
    b.line((R2, yy1), (R1, yy1), TW, C_NEW)        # 底
    for x, y, ang in ((R1, 120, 90), (R1, 240, 90), (R2, 240, 270), (R2, 120, 270)):
        b.arrow(x + 14, y, ang, (24, 150, 80))
    b.line((R1 - 12, 60), (R1 + 12, 60), TW, C_RED)
    b.line((R1 - 40, 190), (R1 + 40, 190), TW, C_RED)
    b.line((R2 - 40, 90), (R2 + 40, 90), TW, C_RED)
    for (mx, my, s) in ((R1, 60, "起终"), (R1, 190, "十"), (R2, 90, "十")):
        b.circ((mx, my + 26), 17, (255, 255, 255), C_RED, 3)
        b.d.text(b.P(mx, my + 26), s, font=F_S, fill=C_RED, anchor="mm")
    b.txt((R1, yy2 + 16), "现有 3 m 直线（车道 1，白用）", F_S, C_EXIST, "ma", C_AREA)

    # ============================================================ 说明
    caps = [
        (LM, "甲", (28, 100, 200), [
            "一趟 9.7 m ｜ 4 个直角弯 ｜ 3 条车道（各 2.6 m，间距 95）｜ 开环",
            "车道 1 = 你现有的 3 m 直线（一行都不用重贴）",
            "十字 2 个（车道 1 一个、车道 2 一个）→ 一趟遇到 2 次",
            "起点、终点各在一条横线上 —— 和竞赛「起点≠终点」一致",
            "√ 长直道最多（调参、扫参最好用）；新胶带最少",
            "! 跑完要人走过去把车拿回起点（约 2.0 m 路）",
            "胶带：约 9.2 m（车道 1 白用）"]),
        (LM + pw + GAP, "乙", (24, 150, 80), [
            "一圈 9.0 m ｜ 4 个直角弯 ｜ 2 条车道（各 2.6 m，间距 190）｜ 闭环",
            "车道 1 = 你现有的 3 m 直线（一行都不用重贴）",
            "十字 2 个（每条车道各 1 个）→ 一圈遇到 2 次",
            "起点线 = 终点线（同一条横线），跑够圈数自动停",
            "√ 闭环：调参不用搬车，扫参效率最高",
            "√ 可以一直跑，黑匣子按「圈」对齐比较，消掉位置偏见",
            "! 比甲少一条长直道；两条道之间 190 cm，拐的是直角不是发夹",
            "胶带：约 8.5 m（车道 1 白用）"]),
    ]
    for (cx, tag, col, lines) in caps:
        y = TM + ph + 76
        for i, s in enumerate(lines):
            d.text((cx, y), s, font=F_M, fill=C_TXT)
            y += 32

    img.save(OUT + r"\赛道平面图-方案对比.png", dpi=(200, 200))
    return img


if __name__ == "__main__":
    im = draw()
    print(im.size)
