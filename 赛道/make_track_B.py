# -*- coding: utf-8 -*-
"""
乙方案施工图（回形针闭环）—— 按用户实测尺寸

实测输入：
  房间可用      宽 274 × 深 349
  现有黑线      长 274，离左墙 43，离下墙 35，离上墙 40
  右侧空地      35
输出：赛道施工图-乙-闭环.png
"""
import math
from PIL import Image, ImageDraw, ImageFont

OUT = r"C:\Users\16117\Desktop\Harness\赛道"
S = 6.0
RW, RH = 274.0, 349.0          # 房间可用区
L1 = 43.0                      # 车道 1（现有黑线）x
L2 = 239.0                     # 车道 2（新贴）x = 274 - 35
YB, YT = 35.0, 309.0           # 下横线 / 上横线 y（35 / 349-40）
START_Y = 95.0                 # 起终线
CROSS_A_Y = 215.0              # 十字 A（车道 1）
CROSS_B_Y = 249.0              # 十字 B（车道 2，离上横线 60）
ARM = 20.0                     # 十字横臂半长
BAR = 12.0                     # 起终线半长

FT = r"C:\Windows\Fonts\msyh.ttc"
FTB = r"C:\Windows\Fonts\msyhbd.ttc"
F_TITLE = ImageFont.truetype(FTB, 46)
F_SUB = ImageFont.truetype(FT, 24)
F_H = ImageFont.truetype(FTB, 28)
F_L = ImageFont.truetype(FT, 23)
F_M = ImageFont.truetype(FT, 21)
F_S = ImageFont.truetype(FT, 18)

C_AREA = (250, 250, 245)
C_GRID = (234, 234, 227)
C_GRID2 = (219, 219, 210)
C_EDGE = (150, 150, 150)
C_EXIST = (115, 115, 115)
C_NEW = (28, 100, 200)
C_RED = (214, 45, 32)
C_GREEN = (24, 150, 80)
C_TXT = (32, 32, 32)
C_TXT2 = (95, 95, 95)

LM, TM, RM, BM = 235, 400, 940, 150
PW, PH = RW * S, RH * S
CW, CH = int(LM + PW + RM), int(TM + PH + BM)

img = Image.new("RGB", (CW, CH), (255, 255, 255))
d = ImageDraw.Draw(img)
OX, OY = LM, TM + PH


def P(x, y):
    return (OX + x * S, OY - y * S)


def line(p1, p2, w, fill):
    d.line([P(*p1), P(*p2)], fill=fill, width=int(round(w)))


def arc(c, r, a1, a2, w, fill):
    """数学角（度，逆时针，y 向上）a1→a2 的圆弧"""
    cx, cy = c
    x0, y0 = P(cx - r, cy + r)
    x1, y1 = P(cx + r, cy - r)
    d.arc([x0, y0, x1, y1], start=-a2, end=-a1, fill=fill, width=int(round(w)))


def txt(p, s, font, fill=C_TXT, anchor="ma", bg=None):
    x, y = P(*p) if isinstance(p, tuple) and len(p) == 2 else p
    if bg:
        bb = d.textbbox((x, y), s, font=font, anchor=anchor)
        d.rectangle([bb[0] - 4, bb[1] - 2, bb[2] + 4, bb[3] + 2], fill=bg)
    d.text((x, y), s, font=font, fill=fill, anchor=anchor)


def pxtxt(p, s, font, fill=C_TXT, anchor="la"):
    d.text(p, s, font=font, fill=fill, anchor=anchor)


def arrow(x, y, ang, color=C_TXT, size=17):
    cx, cy = P(x, y)
    a = math.radians(ang)
    pts = []
    for dd, off in ((0, 0), (size, 152), (size, 208)):
        r = math.radians(off)
        pts.append((cx + dd * math.cos(a + r), cy - dd * math.sin(a + r)))
    d.polygon(pts, fill=color)


def dim_h(x1, x2, y, label, color=(90, 90, 90), dy=-18):
    p1, p2 = P(x1, y), P(x2, y)
    d.line([p1, p2], fill=color, width=2)
    for (px, py), sg in ((p1, 1), (p2, -1)):
        d.polygon([(px, py), (px + 13 * sg, py - 5), (px + 13 * sg, py + 5)], fill=color)
    d.text(((p1[0] + p2[0]) / 2, p1[1] + dy), label, font=F_M, fill=color, anchor="md",
           stroke_width=3, stroke_fill=(255, 255, 255))


def dim_v(y1, y2, x, label, color=(90, 90, 90), dx=-14):
    p1, p2 = P(x, y1), P(x, y2)
    d.line([p1, p2], fill=color, width=2)
    for (px, py), sg in ((p1, 1), (p2, -1)):
        d.polygon([(px, py), (px - 5, py + 13 * sg), (px + 5, py + 13 * sg)], fill=color)
    d.text((p1[0] + dx, (p1[1] + p2[1]) / 2), label, font=F_M, fill=color, anchor="lm",
           stroke_width=3, stroke_fill=(255, 255, 255))


# ------------------------------------------------------------------ 底图
x0, y0 = P(0, RH)
x1, y1 = P(RW, 0)
d.rectangle([x0, y0, x1, y1], fill=C_AREA)
for g in range(0, int(RW) + 1, 25):
    line((g, 0), (g, RH), 1, C_EDGE if g % 100 == 0 else (C_GRID2 if g % 50 == 0 else C_GRID))
for g in range(0, int(RH) + 1, 25):
    line((0, g), (RW, g), 1, C_EDGE if g % 100 == 0 else (C_GRID2 if g % 50 == 0 else C_GRID))
d.rectangle([x0, y0, x1, y1], outline=(90, 90, 90), width=4)   # 墙
for g in range(0, int(RW) + 1, 50):
    px, py = P(g, 0)
    d.line([px, py, px, py + 13], fill=C_EDGE, width=2)
    d.text((px, py + 18), str(g), font=F_S, fill=C_TXT2, anchor="ma")
for g in range(0, int(RH) + 1, 50):
    px, py = P(0, g)
    d.line([px, py, px + 13, py], fill=C_EDGE, width=2)
    d.text((px + 18, py), str(g), font=F_S, fill=C_TXT2, anchor="lm")

TW = 1.8 * S

# ------------------------------------------------------------------ 赛道
line((L1, YB), (L1, YT), TW, C_EXIST)                       # 车道 1 = 现有黑线
line((L2, YB), (L2, YT), TW, C_NEW)                         # 车道 2
line((L1, YT), (L2, YT), TW, C_NEW)                         # 上横线
line((L2, YB), (L1, YB), TW, C_NEW)                         # 下横线
# 横线厚度：3.6 cm = 两片并排（TW*2）
line((L1 - BAR, START_Y), (L1 + BAR, START_Y), TW * 2, C_RED)      # 起终线 3.6
line((L1 - ARM, CROSS_A_Y), (L1 + ARM, CROSS_A_Y), TW * 2, C_RED)  # 十字 A 3.6
line((L2 - ARM, CROSS_B_Y), (L2 + ARM, CROSS_B_Y), TW * 2, C_RED)  # 十字 B 3.6

for x, y, a in ((L1, 150, 90), (L1, 265, 90), (L1 + 70, YT, 0), (L2, 265, 270),
                (L2, 60, 270), (L2 - 70, YB, 180)):
    arrow(x + 0, y, a, C_NEW if x != L1 else C_EXIST)

# ------------------------------------------------------------------ 椭圆练习段（选做，闭环）
# ⚠️ 这一段只画「示意」：长轴竖向、逆时针绕圈、放车点在右直道。
#    具体长短/位置按用户实际贴的为准，**不写死**。
OV_CX, OV_CY = 141.0, 172.0
OV_R = 16.5
OV_SEC = 85.5                                                  # 半长（示意值）
OV_XL, OV_XR = OV_CX - OV_R, OV_CX + OV_R
OV_YB, OV_YT = OV_CY - (OV_SEC - OV_R), OV_CY + (OV_SEC - OV_R)
line((OV_XR, OV_YB), (OV_XR, OV_YT), TW, C_GREEN)              # 右直道（向北）
arc((OV_CX, OV_YT), OV_R, 0, 180, TW, C_GREEN)                 # 上端（向北鼓）
line((OV_XL, OV_YT), (OV_XL, OV_YB), TW, C_GREEN)              # 左直道（向南）
arc((OV_CX, OV_YB), OV_R, 180, 360, TW, C_GREEN)               # 下端（向南鼓）
line((OV_XR - 12, 120), (OV_XR + 12, 120), TW, C_GREEN)        # 放车标记（右直道）
arrow(OV_XR + 13, 200, 90, C_GREEN)
arrow(OV_CX, OV_YT + OV_R + 13, 180, C_GREEN)
arrow(OV_XL - 13, 145, 270, C_GREEN)
arrow(OV_CX, OV_YB - OV_R - 13, 0, C_GREEN)
txt((OV_CX, OV_CY + 2), "椭圆练习段", F_M, C_GREEN, "ma", C_AREA)

# 起跑位（车轮廓 20.35 × 11）
pa = P(L1 - 10.2, 82.4)
pb = P(L1 + 10.2, 62.0)
d.rectangle([pa[0], pa[1], pb[0], pb[1]], outline=(40, 130, 60), width=3)
txt((L1, 55), "起跑位", F_S, (40, 130, 60), "ma", C_AREA)

# 特征编号
for (mx, my, s) in ((L1, START_Y + 26, "起终"), (L1, CROSS_A_Y + 26, "A"),
                    (L2, CROSS_B_Y + 26, "B")):
    px, py = P(mx, my)
    r = 21
    d.ellipse([px - r, py - r, px + r, py + r], fill=(255, 255, 255), outline=C_RED, width=3)
    d.text((px, py), s, font=F_S, fill=C_RED, anchor="mm")

# ------------------------------------------------------------------ 尺寸
# 左侧竖向尺寸链：35 / 274 / 40（= 349）
dim_v(0, YB, -26, "35", dx=-18)
dim_v(YB, YT, -26, "274", dx=-18)
dim_v(YT, RH, -26, "40", dx=-18)
# 顶部横向：43 / 196 / 35（= 274）
dim_h(0, L1, RH + 24, "43")
dim_h(L1, L2, RH + 24, "196")
dim_h(L2, RW, RH + 24, "35")
# 车道 1 上的特征间距（画在两条道之间的空地上）
dim_v(YB, START_Y, L1 + 34, "60", color=(150, 60, 60))
dim_v(START_Y, CROSS_A_Y, L1 + 34, "120", color=(150, 60, 60))
# 车道 2 上的特征间距
dim_v(YB, CROSS_B_Y, L2 - 34, "214", color=(150, 60, 60))
dim_v(CROSS_B_Y, YT, L2 - 34, "60", color=(150, 60, 60))

# ------------------------------------------------------------------ 标题
pxtxt((60, 46), "赛道施工图 · 乙（回形针闭环）", F_TITLE, C_TXT)
pxtxt((62, 106), "按实测：房间可用 274 × 349 ｜ 现有黑线 274（离左墙 43）｜ 跨距 196 ｜ 一圈 9.4 m",
      F_SUB, C_TXT2)
pxtxt((62, 142), "灰色 = 现有黑线（车道 1，不用贴）｜ 蓝色 = 新贴胶带 ｜ 红色 = 起终线 / 两个十字",
      F_SUB, C_TXT2)
pxtxt((62, 178), "※ 本赛道是「人手贴」的，不是机器打印 —— 有 ±2~3 cm 误差，椭圆尤其不规整；"
                 "参数按实测调，别硬套图上的数字", F_SUB, (185, 55, 35))

# ------------------------------------------------------------------ 右侧说明
px0 = int(LM + PW + 60)
py = TM - 10


def block(title, lines, color=C_TXT, gap=32):
    global py
    pxtxt((px0, py), title, F_H, color)
    py += 44
    for s in lines:
        pxtxt((px0, py), s, F_M, C_TXT2 if color == C_TXT else color)
        py += gap
    py += 22


block("尺寸", [
    "一圈 9.4 m（2 × 274 直道 + 2 × 196 横线）",
    "车道 1　x = 43（现有黑线，白用）",
    "车道 2　x = 239（离右墙 35）",
    "下横线　y = 35　　上横线　y = 309",
])

block("三处特征（已定稿）", [
    "起终线　车道 1 上 y = 95　横 24（±12）　厚 3.6（两片）",
    "十字 A　车道 1 上 y = 215　横 40（±20）　厚 3.6（两片）",
    "十字 B　车道 2 上 y = 249　横 40（±20）　厚 3.6（两片）",
], C_RED)

block("线厚 3.6 是怎么来的（灰度 100 Hz 采样）", [
    "「全黑」能持续几拍 = 线厚 ÷ 车速 ÷ 10 ms：",
    "　1.8 cm 一片 → 0.8 m/s 只有 2.2 拍，漏一拍就丢事件",
    "　3.6 cm 两片 → 0.8 m/s 有 4.5 拍，余量一倍",
    "所以三条都做 3.6（两片并排，紧贴别留缝）",
    "验收竞赛难度：走之前把十字 A 的上面那条撕掉",
    "→ 变成 1.8（竞赛是 2 cm），0.8 m/s 再跑一次",
], (150, 60, 60))

block("怎么量（从下横线往上量）", [
    "起终线　+60",
    "十字 A　+180（= 起终线 +120）",
    "十字 B　+214（= 上横线 −60，在车道 2 上）",
])

block("为什么摆在这里", [
    "起终线离下转角 60 → 车拐过弯有空间摆正",
    "十字 A 离上转角 94、离起终线 120 → 不打架",
    "十字 B 离上转角 60 → 车刚拐过弯就遇到，最考验",
    "两个十字里程差 3.5 m（1.2 / 4.7）→ 门控不会认错",
    "横臂 ±20：左侧离墙 23、右侧离墙 15 → 都不顶墙",
])

block("跑一圈遇到 4 次「全黑」", [
    "起点 0 m → 十字A 1.2 m → 十字B 4.7 m → 终点 9.4 m",
    "判据：里程 > 8 m 后再遇全黑 = 终点",
    "（和竞赛同构：起跑线 + 十字×2 + 终点线，",
    "　而且它们在全黑判据上完全一样）",
])

block("判据（P2/P3 用）", [
    "pressed >= 7（不是 ==8，留一路容错）",
    "连续 2 拍成立才算（单拍噪声不误触发）",
    "事件后锁存 200 ms（防同一处被重复计）",
    "再用里程门控分终点",
])

block("椭圆练习段（绿色，选做 · 已改成闭环）", [
    "长轴竖向、逆时针绕圈（图上只示意方向与放车点）",
    "具体长短/位置按你实际贴的 —— 图上不写死",
    "闭环 ⇒ 可以连续绕圈，不用每次搬车",
    "端部半径按 R≈16.5（落在竞赛区间 15–20）",
    "⇒ 测出的速度上限可以直接搬到赛场",
    "用途：P8 发夹限速 + 验证转向限幅改对了没有",
    "注意：椭圆离环线太近时，别在它上面做",
    "　　　「故意推离黑线」的测试（那是 P4，要空地）",
], C_GREEN)

block("注意", [
    "横臂 40 cm 就够：8 路灰度排宽约 10 cm，±20 是 4 倍余量",
    "（竞赛横臂 1.1 m 长，但那只影响观感，不影响检测）",
    "车道 2 的横臂只往外侧伸 20，离右墙还有 15",
    "跑完车停在起终线北侧约 30 cm → 下一趟往回推 30 就行",
])

img.save(OUT.replace("\\", "/") + "/赛道施工图-乙-闭环.png", dpi=(200, 200))
print(img.size)
