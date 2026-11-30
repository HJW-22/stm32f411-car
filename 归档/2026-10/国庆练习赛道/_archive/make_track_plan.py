# -*- coding: utf-8 -*-
"""
赛道平面图生成脚本（Pillow 绘制，1:1 比例，单位 cm）

输出：
  赛道平面图-总图.png      完整赛道（三阶段配色 + 尺寸 + 图例）
  赛道平面图-第一阶段.png   今天要贴的 4 笔（放大标注）

坐标约定：可清出区域左下角为原点，x 沿 3.0 m 方向，y 沿 2.5 m 方向。
"""
import math
from PIL import Image, ImageDraw, ImageFont

OUT = r"C:\Users\16117\Desktop\Harness\赛道"

S = 8.0                       # 每 cm 的像素数
W_CM, H_CM = 300.0, 250.0     # 可清出区域

# ------------------------------------------------------------------ 字体
FT = r"C:\Windows\Fonts\msyh.ttc"
FTB = r"C:\Windows\Fonts\msyhbd.ttc"
F_TITLE = ImageFont.truetype(FTB, 46)
F_SUB = ImageFont.truetype(FT, 24)
F_H = ImageFont.truetype(FTB, 27)
F_L = ImageFont.truetype(FT, 23)
F_M = ImageFont.truetype(FT, 20)
F_S = ImageFont.truetype(FT, 17)

# ------------------------------------------------------------------ 配色
C_AREA = (250, 250, 245)
C_GRID = (233, 233, 226)
C_GRID2 = (219, 219, 210)
C_EDGE = (140, 140, 140)
C_EXIST = (120, 120, 120)
C_P1 = (214, 45, 32)
C_P2 = (28, 100, 200)
C_P3 = (24, 150, 80)
C_OBST = (245, 158, 20)
C_TXT = (32, 32, 32)
C_TXT2 = (95, 95, 95)


class Plan:
    def __init__(self, lw, tw, rw, bh, title, subtitle, y0=0.0, y1=None):
        self.LM, self.TM, self.RM, self.BM = lw, tw, rw, bh
        self.Y0 = y0
        self.Y1 = H_CM if y1 is None else y1
        self.PW = W_CM * S
        self.PH = (self.Y1 - self.Y0) * S
        self.W = int(self.LM + self.PW + self.RM)
        self.H = int(self.TM + self.PH + self.BM)
        self.OX, self.OY = self.LM, self.TM + self.PH
        self.img = Image.new("RGB", (self.W, self.H), (255, 255, 255))
        self.d = ImageDraw.Draw(self.img)
        self.title = title
        self.subtitle = subtitle

    # cm -> px
    def P(self, x, y):
        return (self.OX + x * S, self.OY - (y - self.Y0) * S)

    def line(self, p1, p2, w, fill):
        self.d.line([self.P(*p1), self.P(*p2)], fill=fill, width=int(round(w)))

    def arc(self, c, r, a1, a2, w, fill):
        """数学角（度，逆时针，y 向上）画圆弧"""
        cx, cy = c
        x0, y0 = self.P(cx - r, cy + r)
        x1, y1 = self.P(cx + r, cy - r)
        self.d.arc([x0, y0, x1, y1], start=-a2, end=-a1, fill=fill, width=int(round(w)))

    def circ(self, p, r, fill, outline=None, ow=2):
        cx, cy = self.P(*p)
        self.d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fill, outline=outline, width=ow)

    def txt(self, p, s, font, fill=C_TXT, anchor="la", bg=None):
        x, y = self.P(*p) if isinstance(p, tuple) and len(p) == 2 else p
        if bg:
            bb = self.d.textbbox((x, y), s, font=font, anchor=anchor)
            self.d.rectangle([bb[0] - 4, bb[1] - 2, bb[2] + 4, bb[3] + 2], fill=bg)
        self.d.text((x, y), s, font=font, fill=fill, anchor=anchor)

    def pxtxt(self, p, s, font, fill=C_TXT, anchor="la", bg=None):
        x, y = p
        if bg:
            bb = self.d.textbbox((x, y), s, font=font, anchor=anchor)
            self.d.rectangle([bb[0] - 4, bb[1] - 2, bb[2] + 4, bb[3] + 2], fill=bg)
        self.d.text((x, y), s, font=font, fill=fill, anchor=anchor)

    # ---------------------------------------------------------- 底板
    def base(self):
        # 区域
        x0, y0 = self.P(0, self.Y1)
        x1, y1 = self.P(W_CM, self.Y0)
        self.d.rectangle([x0, y0, x1, y1], fill=C_AREA)
        # 网格
        for gx in range(0, int(W_CM) + 1, 10):
            c = C_GRID2 if gx % 50 == 0 else C_GRID
            self.line((gx, self.Y0), (gx, self.Y1), 1, c)
        gy = int(math.ceil(self.Y0 / 10.0)) * 10
        while gy <= self.Y1:
            c = C_GRID2 if gy % 50 == 0 else C_GRID
            self.line((0, gy), (W_CM, gy), 1, c)
            gy += 10
        self.d.rectangle([x0, y0, x1, y1], outline=C_EDGE, width=3)
        # 刻度（贴在图框内侧）
        for gx in range(0, int(W_CM) + 1, 50):
            px, py = self.P(gx, self.Y0)
            self.d.line([px, py, px, py + 14], fill=C_EDGE, width=2)
            self.pxtxt((px, py + 20), str(gx), F_S, C_TXT2, "ma")
        gy = int(math.ceil(self.Y0 / 50.0)) * 50
        while gy <= self.Y1:
            px, py = self.P(0, gy)
            self.d.line([px - 14, py, px, py], fill=C_EDGE, width=2)
            self.pxtxt((px - 20, py), str(gy), F_S, C_TXT2, "rm")
            gy += 50
        self.pxtxt((x1 + 26, y1 + 22), "x (cm)", F_M, C_TXT2, "lm")
        # 标题
        self.pxtxt((self.LM - 40, 40), self.title, F_TITLE, C_TXT)
        self.pxtxt((self.LM - 40, 104), self.subtitle, F_SUB, C_TXT2)

    # ---------------------------------------------------------- 尺寸标注
    def dim_h(self, x1, x2, y, label, dy_text=-16, color=(90, 90, 90)):
        """水平尺寸线（在 cm 坐标 y 处），带箭头和文字"""
        p1, p2 = self.P(x1, y), self.P(x2, y)
        self.d.line([p1, p2], fill=color, width=2)
        for (px, py), sgn in ((p1, 1), (p2, -1)):
            self.d.polygon([(px, py), (px + 13 * sgn, py - 5), (px + 13 * sgn, py + 5)], fill=color)
        mx = (p1[0] + p2[0]) / 2
        self.pxtxt((mx, p1[1] + dy_text), label, F_M, color, "md", bg=(255, 255, 255))

    def dim_v(self, y1, y2, x, label, dx_text=-14, color=(90, 90, 90)):
        p1, p2 = self.P(x, y1), self.P(x, y2)
        self.d.line([p1, p2], fill=color, width=2)
        for (px, py), sgn in ((p1, 1), (p2, -1)):
            self.d.polygon([(px, py), (px - 5, py + 13 * sgn), (px + 5, py + 13 * sgn)], fill=color)
        my = (p1[1] + p2[1]) / 2
        self.pxtxt((p1[0] + dx_text, my), label, F_M, color, "lm", bg=(255, 255, 255))

    # ---------------------------------------------------------- 箭头（行车方向）
    def arrow(self, x, y, ang_deg, color=(70, 70, 70), size=17):
        cx, cy = self.P(x, y)
        a = math.radians(ang_deg)          # 数学角，y 向上
        pts = []
        for d, off in ((0, 0), (size, 152), (size, 208)):
            r = math.radians(off)
            pts.append((cx + d * math.cos(a + r), cy - d * math.sin(a + r)))
        self.d.polygon(pts, fill=color)


# ==================================================================== 图 1 · 总图
def draw_overview():
    pl = Plan(200, 250, 1290, 200,
              "赛道平面图 · 3.0 × 2.5 m（1:1，单位 cm）",
              "线宽 1.8 cm（= 竞赛 2 cm）｜环线 900 cm / 圈｜十字 1 个（每圈过 2 次）｜直角弯 6 个｜"
              "绿色为选做")
    d = pl.d
    pl.base()

    TW = 1.8 * S              # 胶带宽度
    # ---------------- 现有 3 m 直线（灰）
    pl.line((0, 125), (300, 125), TW, C_EXIST)

    # ---------------- 第二阶段（蓝）：补成闭环
    blue = [((275, 137), (275, 225)),          # B
            ((275, 225), (150, 225)),          # C
            ((150, 225), (150, 165)),          # D 上段
            ((150, 85), (150, 25)),            # D 下段
            ((150, 25), (25, 25)),             # E
            ((25, 25), (25, 113))]             # F
    for p1, p2 in blue:
        pl.line(p1, p2, TW, C_P2)

    # ---------------- 第一阶段（红）
    pl.line((25, 113), (25, 137), TW, C_P1)    # 左端线（临时）
    pl.line((275, 113), (275, 137), TW, C_P1)  # 右端线（临时）
    pl.line((150, 85), (150, 165), TW, C_P1)   # 十字横臂
    pl.line((90, 113), (90, 137), TW, C_P1)    # 起跑/终点线

    # ---------------- 第三阶段（绿）：练习段
    # 发夹弯段（左下空腔）
    pl.line((65, 45), (65, 80), TW * 0.85, C_P3)
    pl.arc((81, 80), 16, 180, 360, TW * 0.85, C_P3)
    pl.line((97, 80), (97, 45), TW * 0.85, C_P3)
    # S 弯段（右上空腔）：进 → 右弧 → 直道 → 左弧 → 出
    pl.line((170, 145), (170, 155), TW * 0.85, C_P3)
    pl.arc((190, 155), 20, 90, 180, TW * 0.85, C_P3)
    pl.line((190, 175), (210, 175), TW * 0.85, C_P3)
    pl.arc((210, 195), 20, 270, 360, TW * 0.85, C_P3)
    pl.line((230, 195), (230, 205), TW * 0.85, C_P3)

    # ---------------- 障碍区（建议摆放范围 + 箱子本身）
    ox0, oy0 = pl.P(180, 139)
    ox1, oy1 = pl.P(240, 111)
    d.rectangle([ox0, oy0, ox1, oy1], fill=(255, 249, 238), outline=(240, 205, 150), width=2)
    bx0, by0 = pl.P(202.5, 132.5)
    bx1, by1 = pl.P(217.5, 117.5)
    d.rectangle([bx0, by0, bx1, by1], fill=(255, 219, 160), outline=C_OBST, width=3)

    # ---------------- 行车方向箭头
    for (x, y, a) in [(60, 125, 0), (275, 180, 90), (215, 225, 180),
                      (150, 190, 270), (85, 25, 180), (25, 70, 90)]:
        pl.arrow(x, y, a)

    # ---------------- 编号标记
    marks = [(150, 168, "1"), (90, 141, "2"), (277, 141, "3"),
             (81, 101, "4"), (253, 215, "5"), (228, 106, "6")]
    for (mx, my, s) in marks:
        pl.circ((mx, my), 19, fill=(255, 255, 255), outline=C_TXT, ow=3)
        px, py = pl.P(mx, my)
        d.text((px, py), s, font=F_M, fill=C_TXT, anchor="mm")

    # ---------------- 尺寸线
    pl.dim_h(0, 300, -34, "300")
    pl.dim_v(0, 250, -34, "250")
    pl.dim_h(25, 275, 218, "250")
    pl.dim_h(90, 150, 110, "60", color=(150, 60, 60))
    pl.dim_h(150, 275, 110, "125", color=(150, 60, 60))
    pl.dim_v(25, 225, 162, "200")
    pl.dim_v(125, 225, 292, "100")
    pl.dim_h(65, 97, 32, "32", color=(40, 120, 70))
    pl.dim_v(145, 205, 240, "60", color=(40, 120, 70))

    # ---------------- 右侧图例
    x0 = pl.LM + pl.PW + 60
    y = pl.TM - 10
    pl.pxtxt((x0, y), "施工图例", F_H, C_TXT)
    y += 46

    def legend(color, w, title, lines):
        nonlocal y
        d.rectangle([x0, y + 8, x0 + 60, y + 8 + w], fill=color)
        pl.pxtxt((x0 + 76, y), title, F_L, C_TXT)
        y += 34
        for s in lines:
            pl.pxtxt((x0 + 76, y), s, F_M, C_TXT2)
            y += 27
        y += 12

    legend(C_EXIST, 12, "现有 3 m 直线", ["第二阶段直接沿用它当中段（两端各让出 25）"])
    legend(C_P1, 16, "第一阶段 · 今天（约 30 分钟 / 1 卷胶带）",
           ["① 十字横臂 80 cm  ② 起跑/终点线 24 cm", "③ 两端临时端线 ×2（第二阶段改成干净直角）",
            "解锁：P1 里程 · P2 十字直行 · P3 终点识别", "        P4 脱线找回 · F1 自动往返"])
    legend(C_P2, 16, "第二阶段 · 本周（约 1 小时 / 2 卷胶带）",
           ["补成 9.0 m 闭环 + 6 个直角弯（3 左 3 右）",
            "解锁：P5 全程一键跑 + 状态机", "好处：不用再搬车，扫参位置偏见变成周期量"])
    legend(C_P3, 16, "第三阶段 · 需要时再补",
           ["④ 发夹弯 R=16，双腿间距 32（≈竞赛 30–40）",
            "⑤ S 弯 R=20，横移 60", "解锁：P8 速度调度（直道加速 / 发夹限速）"])
    legend(C_OBST, 16, "⑥ 障碍位（选做）",
           ["箱子摆 A 段 x=180–240，离十字 ≥40、离转角 ≥60", "解锁：P6 全白判障 + 固定左绕 · P7 ROI 左右扫"])

    y += 6
    d.line([x0, y, pl.W - 70, y], fill=(200, 200, 200), width=2)
    y += 20
    pl.pxtxt((x0, y), "传感器在每个位置看到什么", F_H, C_TXT)
    y += 44
    rows = [("十字 ①", "全黑（宽黑带），两侧还继续", "→ 直行"),
            ("起跑/终点线 ②", "全黑，和十字一模一样", "→ 靠里程门控区分"),
            ("直角弯 ③", "新线只出现在一侧", "→ 该转"),
            ("长直道", "只有中间 1~2 路压线", "→ PID 正常跟线")]
    for a, b, c in rows:
        pl.pxtxt((x0, y), a, F_L, C_TXT)
        pl.pxtxt((x0 + 210, y), b, F_M, C_TXT2)
        pl.pxtxt((x0 + 560, y + 0), c, F_M, (150, 60, 60))
        y += 32

    y += 16
    pl.pxtxt((x0, y), "※ 本图关键：② 和 ① 在传感器上无法区分 —— 这就是 P3 的全部难点",
             F_L, (170, 40, 30))
    y += 40
    pl.pxtxt((x0, y), "赛车参考：203.5 × 110 mm（下图按同比例）", F_M, C_TXT2)
    y += 30
    cx, cy = x0 + 40, y
    d.rectangle([cx, cy, cx + 20.35 * S, cy + 11 * S], outline=(60, 60, 60), width=3)
    pl.pxtxt((cx + 20.35 * S + 20, cy + 4.2 * S), "车长 20.35 cm / 车宽 11 cm", F_S, C_TXT2)

    pl.img.save(OUT + r"\赛道平面图-总图.png", dpi=(200, 200))
    return pl


# ==================================================================== 图 2 · 第一阶段
def draw_phase1():
    pl = Plan(200, 250, 1120, 140,
              "第一阶段施工图 · 今天贴这 4 笔（在现有 3 m 直线上）",
              "先量点 → 做记号 → 再贴胶带；全部横线都垂直于行车方向。"
              "（纵轴只画出 y=38~206 这一段，其余为空地）",
              y0=38, y1=206)
    d = pl.d
    pl.base()
    TW = 1.8 * S

    pl.line((0, 125), (300, 125), TW, C_EXIST)

    steps = [((150, 85), (150, 165), "1", 150, "十字横臂 · 80 cm", "过中心点向两侧各 40", 104, 154, 85, 165),
             ((90, 113), (90, 137), "2", 90, "起跑/终点线 · 24 cm", "向两侧各 12", 119, 94, 113, 137),
             ((25, 113), (25, 137), "3", 25, "左端线 · 24 cm", "向两侧各 12（临时）", 119, 29, 113, 137),
             ((275, 113), (275, 137), "4", 275, "右端线 · 24 cm", "向两侧各 12（临时）", 119, 279, 113, 137)]
    for p1, p2, n, lx, t1, t2, cyc, ddx, dy1, dy2 in steps:
        pl.line(p1, p2, TW, C_P1)
        pl.circ((lx, cyc), 19, fill=(255, 255, 255), outline=C_P1, ow=4)
        px, py = pl.P(lx, cyc)
        d.text((px, py), n, font=F_M, fill=C_P1, anchor="mm")
        pl.txt((lx, 178), t1, F_L, C_P1, "ma", bg=C_AREA)
        pl.txt((lx, 150), t2, F_S, C_TXT2, "ma", bg=C_AREA)
        pl.dim_v(dy1, dy2, ddx, str(int(dy2 - dy1)), dx_text=12, color=(150, 60, 60))

    # 尺寸链 + 绝对位置
    pl.dim_h(0, 25, 62, "25")
    pl.dim_h(25, 90, 62, "65")
    pl.dim_h(90, 150, 62, "60")
    pl.dim_h(150, 275, 62, "125")
    pl.dim_h(275, 300, 62, "25")
    for gx, lb in ((25, "x=25"), (90, "x=90"), (150, "x=150"), (275, "x=275")):
        pl.txt((gx, 48), lb, F_M, C_TXT, "ma")

    # 右侧说明
    x0 = pl.LM + pl.PW + 50
    y = pl.TM - 10
    pl.pxtxt((x0, y), "施工顺序", F_H, C_TXT)
    y += 46
    for i, s in enumerate([
            "1. 用卷尺沿长边量出 25 / 90 / 150 / 275 四个点位，",
            "   用铅笔或美纹纸做记号（先别贴）。",
            "2. 在 150 处贴十字横臂：垂直于直线，两边各 40 cm。",
            "3. 在 90 处贴起跑/终点线：两边各 12 cm。",
            "4. 在 25 / 275 处各贴一条临时端线：两边各 12 cm。",
            "5. 用手掌把每条胶带压实（尤其交叉处）。"]):
        pl.pxtxt((x0, y), s, F_M, C_TXT)
        y += 30
    y += 20
    pl.pxtxt((x0, y), "贴之前先确认", F_H, C_TXT)
    y += 44
    for s in ["· 地面扫干净、干燥；胶带一次贴平，别来回撕。",
              "· 线宽 1.8 cm ≈ 竞赛 2 cm（几何一致，参数能直接搬到赛场）",
              "· 横线要与直线成 90°：贴完从两头瞄一眼。",
              "· 如果你的 3 m 直线不在区域正中，整张图沿 y 方向平移即可，",
              "  四条横线的 x 坐标不变。"]:
        pl.pxtxt((x0, y), s, F_M, C_TXT2)
        y += 30
    y += 24
    d.rectangle([x0 - 16, y - 14, pl.W - 60, y + 200], fill=(255, 246, 232), outline=C_OBST, width=3)
    pl.pxtxt((x0, y), "贴完就能做的 5 件事（按顺序）", F_H, (150, 90, 10))
    y += 44
    for s in ["P1  手推 1 m → 串口 DIST 误差 < 3%",
              "P2  G 1 巡线 → 直着穿过十字，不拐出去",
              "P3  里程门控 → 到端线自动停车",
              "P4  手把车推离黑线 → 1 秒内自己回来",
              "F1  自动往返 → 到头掉头跑回来（不用搬车）"]:
        pl.pxtxt((x0, y), s, F_M, (120, 70, 10))
        y += 30

    pl.img.save(OUT + r"\赛道平面图-第一阶段.png", dpi=(200, 200))
    return pl


if __name__ == "__main__":
    import os
    os.makedirs(OUT, exist_ok=True)
    a = draw_overview()
    b = draw_phase1()
    print("总图   :", a.W, "x", a.H)
    print("第一阶段:", b.W, "x", b.H)
    print("OK")
