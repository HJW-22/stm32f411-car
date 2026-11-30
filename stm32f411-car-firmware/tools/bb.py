#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
bb.py —— 黑匣子数据分析（100 Hz，每一个控制周期都在）

为什么要有它：
    控制环跑 100 Hz（10 ms），而调参模式 `M 1` 只能 50 Hz（20 ms）打、
    常规遥测 1 Hz。用 20 ms 采样去看 10 ms 的控制环 = **欠采样一半**：
    实测"上升时间 20~40 ms"只有 1~2 个样本点，那不叫测量，叫抽样；
    控制环真实的抖动/振荡如果周期只有几十毫秒，会被完全混叠掉。

    黑匣子（`O 1` / `O D`）在 RAM 里按**每一个控制周期**记满 20 秒，
    事后整批倒出 —— 这个脚本把它算成能判断好坏的数，并画出 ASCII 波形。

用法（在 stm32f411-car-firmware 目录下）：
    python tools/bb.py                    # 分析最近一次倾倒
    python tools/bb.py --log tools/web_debug.log --tail 4000
    python tools/bb.py --csv bb.csv       # 导出 CSV，方便自己画图
    python tools/bb.py <日志文件>          # 位置参数等价于 --log

它算什么（全部基于**逐周期**数据，不是抽样）：
    · 峰值 / 超调 / 稳态误差
    · 上升时间 tr（10%→90%）
    · 调节时间 ts（进入 ±5% 并保持）
    · **逐周期抖动**：稳态段相邻样本变化量的 RMS（这是"抖不抖"的直接指标）
    · **振荡检测**：稳态段实测值的峰峰值 + 是否出现过零交叉
    · 输出饱和占比（打满 1.0 的时间比例）
    · **里程两列**（odomL_cm / odomR_cm，单位 **cm**）：段内增量 + 末端累计值（P1 验收用）
    · **tag 分组**：一趟记录里跑了好几组参数时，按 tag 分组对比巡线指标

⚠️ 格式真相源 = src/blackbox.c 的 printf 格式串，见 tools/黑匣子格式.md。
   改固件列格式时，**必须同步三处解析器**：本文件的 BB_RE、
   tools/web/index.html 的 parseBB、以及 tools/linetest.py / turntest.py。
"""

import argparse
import builtins
import io
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

# ============================================================ 真实列格式
# 固件倾倒：src/blackbox.c:161 表头 / src/blackbox.c:173-178 printf 格式串
#   B,t_ms,tgt,act,out,err,actR,outR,hdg10,yaw10,turn,trkErr,trkSteer,trkBits,tag,odomL_cm,odomR_cm
#
# ⚠️ 数"列"的两种口径，别混（本仓库混过，写出过差一位的正则）：
#     · **17 列** = 逗号切出来的字段总数，含行首那个字母 'B'；
#     · **16 个数字** = 'B' 后面真正带值的字段数 = t_ms + 15 个 int16。
#    所以 `len(line.split(',')) == 17`，而解析出来的字段表是 16 项。
#    代码里一律用"16 个字段"（_FIELD_ALL 的长度），不数那个 'B'。
#
# 字段序（1-based，**不含 'B'**）/ 字段 / 定标：
#    1  t_ms        uint32   ms        bsp_millis()，绕回 49.7 天
#    2  tgt         int16    counts/s  左轮目标
#    3  act         int16    counts/s  左轮实测
#    4  out         int16    ×1000     左轮输出占空比（412 = 0.412）
#    5  err         int16    counts/s  目标 − 实测
#    6  actR        int16    counts/s  右轮实测
#    7  outR        int16    ×1000     右轮输出
#    8  hdg10       int16    ×10 度    ÷10 = 航向角（+873 = +87.3°）
#    9  yaw10       int16    ×10 度/s  ÷10 = 偏航率
#   10  turn        int16    0/1       1 = 转弯进行中
#   11  trkErr      int16    ×1000     ÷1000 = 滤波后偏差（+125 = +0.125）
#   12  trkSteer    int16    ×1000     ÷1000 = 转向量，单位 m/s（±180 = ±0.18 m/s）
#   13  trkBits     int16    位图      bit0=X1 … bit7=X8；0 = 全丢线
#   14  tag         int16    组号      tag = 组号×1000 + kp×100（见 track.c:245）
#   15  odomL_cm    int16    cm        左轮累计（从 O M 清零起），±32767 绕回
#   16  odomR_cm    int16    cm        右轮累计
#
# 🔴 顺序敏感正则的坑（本仓库踩过两次）：
#    旧正则写死 8 列，固件扩到 15 列时后面 7 列直接被丢掉；
#    后来改成写死 15 列，固件又扩到 17 列（加里程两列）—— 又丢。
#    所以这里**只写死前 7 个数字**（历史最老的数据也有），后面 9 个
#    整体做成**一个可选尾组**：
#      · 8 列的老文件   → 尾组缺席，扩展字段一律补 0，照样能解析、不报错；
#      · 15 列的中期文件 → tag 有值，里程两列补 0；
#      · 17 列的当前文件 → 全部有值。
#    以后固件再加列（odom 增量、电流…），**本正则不用动**：
#    多出来的列被 `(?:,[-0-9,]*)?` 吞掉，不会把里程挤错位；
#    想真正用上新列时，再往 `_FIELD_TAIL` 末尾加名字即可。
BB_RE = re.compile(
    r'(?:RX\s+)?B,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)'
    r'(?:,(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)'
    r'(?:,(-?\d+),(-?\d+))?'
    r'(?:,(\d+),(\d+),(\d+),(\d+),(\d+),(\d+),(\d+),(\d+))?'
    r'(?:,[-0-9,]*)?'          # 未来新增列（不解析，吞掉不炸）
    r')?'
    # ⚠️ 这里**故意不加 `$` 锚定行尾**：旧版正则是无锚的 `search`，
    #    末尾锚定会把带时间戳前缀/后缀的日志行（例如 tcp 调试日志里
    #    `[12:00:01] B,...` 或行尾挂了个 \r 残留）整行丢掉 ——
    #    兼容性上属于"能解析的变不能解析"，属于倒退。
    #    改列格式只需要管**列序**，不需要管行尾长什么样。
)

# 尾组字段名，按固件列序（少了就补 0）
_FIELD_TAIL = ('hdg10', 'yaw10', 'turn', 'trkErr', 'trkSteer', 'trkBits',
               'tag', 'odomL_cm', 'odomR_cm', 'x1', 'x2', 'x3', 'x4', 'x5', 'x6', 'x7', 'x8')
# 所有固件字段，用于 namedtuple 与 CSV 表头
_FIELD_ALL = ('t_ms', 'tgt', 'act', 'out', 'err', 'actR', 'outR') + _FIELD_TAIL

# 元组里额外那个 has_tail 标记在固件字段之后
_TAIL_FLAG_IDX = len(_FIELD_ALL)


class BBRow(tuple):
    """一条黑匣子记录：固件字段 + 1 个解析标记，字段名见 _FIELD_ALL。

    用命名元组而不是裸 tuple：列序一变，`r[11]` 这种下标错得很隐蔽
    （上次扩列就是这么错过去的）。这里写 `r.trkSteer` 就不会串位。

    最后那个 `has_tail` 不是固件字段，而是"这一行到底有没有扩展列"的
    标记 —— 老 8 列数据里 tag/odom 全是补出来的 0，如果不区分，tag 分组
    会把老数据当成"第 1 组 tag=0"混进去。
    """
    __slots__ = ()

    def __new__(cls, vals, has_tail=False):
        return tuple.__new__(cls, tuple(vals) + (bool(has_tail),))

    def __getattr__(self, name):
        try:
            return self[_FIELD_ALL.index(name)]
        except ValueError:
            raise AttributeError(name)

    @property
    def has_tail(self):
        """这一行是否带扩展列（至少到 tag）。老 8 列数据为 False。"""
        return self[_TAIL_FLAG_IDX]

    @property
    def fields(self):
        """固件字段（导出 CSV 用，不含 has_tail 标记）"""
        return tuple(self[:_TAIL_FLAG_IDX])

    # ---- 换算后的物理量（列表里存的是原始整数） ----
    @property
    def hdg(self):    return self[7] / 10.0        # 度
    @property
    def yaw(self):    return self[8] / 10.0        # 度/s
    @property
    def trk(self):    return self[10] / 1000.0     # 归一化偏差
    @property
    def steer(self):  return self[11] / 1000.0     # m/s
    @property
    def bits(self):   return self[12]              # 8 路压线位图
    @property
    def tag(self):    return self[13]
    @property
    def odomL(self):  return self[14]              # cm
    @property
    def odomR(self):  return self[15]              # cm

    @property
    def group(self):
        """tag 里的组号 = tag // 1000（1-based 显示用 group+1）"""
        return self.tag // 1000

    @property
    def kp100(self):
        """tag 里的 kp×100 = tag % 1000"""
        return self.tag % 1000


def parse_line(ln):
    """解析一行，失败返回 None。兼容 8 / 15 / 17 列的老数据和 25 列的八路 ADC 记录。

    ⚠️ 用"捕获组**个数**"判断有没有扩展列，不要用"值是不是 None / 0"：
       值可能是合法的 0（tag=0 就是第一组），拿值当结构判断迟早错。
       这里尾组是**一个整体可选组**，老数据缺席时对应捕获组为 None，
       按"非 None 的个数"区分记录格式。
    """
    m = BB_RE.search(ln)
    if not m:
        return None
    g = m.groups()
    core = [int(x) for x in g[:7]]          # 核心 7 个数字（最老的数据也有）
    tail_counts = sum(1 for v in g[7:] if v is not None)   # 实际抓到几个尾列
    tail = []
    for i in range(len(_FIELD_TAIL)):
        raw = g[7 + i] if (7 + i) < len(g) else None
        tail.append(int(raw) if raw is not None else 0)
    assert len(core) + len(tail) == len(_FIELD_ALL), \
        f"列数对不上：core={len(core)} tail={len(tail)} 期望 {len(_FIELD_ALL)}"
    # 有"至少一列尾组"才算带扩展列（老 8 列数据 tail_counts == 0）
    return BBRow(tuple(core) + tuple(tail), has_tail=(tail_counts > 0))


def read_log(path, tail=0):
    if not os.path.exists(path):
        print(f"✗ 找不到日志：{path}")
        sys.exit(1)
    lines = io.open(path, encoding='utf-8', errors='replace').read().splitlines()
    if tail > 0:
        lines = lines[-tail:]
    return lines


def parse_bb(lines):
    """返回 [BBRow, ...]（按时间顺序）"""
    rows = []
    for ln in lines:
        r = parse_line(ln)
        if r is not None:
            rows.append(r)
    return rows


def split_runs(rows, gap_ms=50):
    """按时间断层切段（黑匣子一次记录是一段，倾倒可能连着好几段）"""
    runs, cur = [], []
    for r in rows:
        if cur and (r[0] - cur[-1][0] > gap_ms or r[0] < cur[-1][0]):
            runs.append(cur)
            cur = []
        cur.append(r)
    if cur:
        runs.append(cur)
    return runs


def analyze(run):
    ts = [(r[0] - run[0][0]) for r in run]     # ms（相对段首）
    n = len(run)
    tgt_val = run[-1].tgt
    act = [r.act for r in run]
    out = [r.out for r in run]

    # 稳态取后 40%（跳过瞬态）
    tail = act[int(n * 0.6):] or act[-5:]
    ss = sum(tail) / len(tail)
    ss_err = ss - tgt_val
    ss_pct = (ss_err / tgt_val * 100.0) if abs(tgt_val) > 1e-6 else 0.0

    peak = max(act) if tgt_val > 0 else min(act)
    overshoot = (peak - tgt_val) / tgt_val * 100.0 if abs(tgt_val) > 1e-6 else 0.0

    # 上升时间 10%→90%
    tr = None
    t10 = t90 = None
    for t, a in builtins.zip(ts, act):
        if t10 is None and ((tgt_val > 0 and a >= tgt_val * 0.1) or (tgt_val < 0 and a <= tgt_val * 0.1)):
            t10 = t
        if t90 is None and ((tgt_val > 0 and a >= tgt_val * 0.9) or (tgt_val < 0 and a <= tgt_val * 0.9)):
            t90 = t
            break
    if t10 is not None and t90 is not None:
        tr = t90 - t10

    # 调节时间：最后一次离开 ±5% 之后
    ts_settle = None
    band = abs(tgt_val) * 0.05
    idx = None
    for i in range(n - 1, -1, -1):
        if abs(act[i] - tgt_val) > band:
            idx = i + 1
            break
    if idx is not None and idx < n:
        ts_settle = ts[idx]

    # 抖动：稳态段相邻样本的差分 RMS（逐周期！）
    seg = act[int(n * 0.6):] or act[-10:]
    if len(seg) >= 2:
        d = [seg[i] - seg[i - 1] for i in range(1, len(seg))]
        jitter = (sum(x * x for x in d) / len(d)) ** 0.5
    else:
        jitter = 0.0

    # 稳态峰峰值 + 过零交叉次数（看有没有振荡）
    pp = (max(seg) - min(seg)) if seg else 0
    crossings = 0
    if seg:
        for i in range(1, len(seg)):
            if (seg[i - 1] - ss) * (seg[i] - ss) < 0:
                crossings += 1

    # 输出饱和占比
    sat_hi = sum(1 for o in out if abs(o) >= 999)
    sat_pct = sat_hi / n * 100.0 if n else 0.0

    # 实际控制周期（逐周期看真实节奏）
    dts = [ts[i] - ts[i - 1] for i in range(1, len(ts))]
    dt_min = min(dts) if dts else 0
    dt_max = max(dts) if dts else 0
    dt_avg = sum(dts) / len(dts) if dts else 0

    # ---- 里程（列 15/16，mm）--------------------------------------------
    # 累计值，不是增量：段内增量 = 末 − 首；末值就是从 O M 清零起的总里程。
    # P1 验收"手推 1 m 误差 < 3%"看的就是这个。
    od = odom(run)

    # ---- 巡线/转弯段（tag 分组与巡线指标用）-----------------------------
    trk = track_metrics(run)

    return dict(n=n, dur=(ts[-1] / 1000.0 if ts else 0), tgt=tgt_val, ss=ss,
                ss_err=ss_err, ss_pct=ss_pct, peak=peak, overshoot=overshoot,
                tr=tr, ts=ts_settle, jitter=jitter, pp=pp, crossings=crossings,
                sat_pct=sat_pct, dt_min=dt_min, dt_max=dt_max, dt_avg=dt_avg,
                odom=od, trk=trk, tag=run[-1].tag,
                samples=list(builtins.zip(ts, act)))


def odom(run):
    """里程两列（mm）：段内增量 + 末端累计值。"""
    l0, r0 = run[0].odomL, run[0].odomR
    l1, r1 = run[-1].odomL, run[-1].odomR
    return dict(l0=l0, r0=r0, l1=l1, r1=r1, dl=l1 - l0, dr=r1 - r0)


def track_metrics(run):
    """巡线/转弯指标（给 tag 分组对比用）。

    ⚠️ 全部基于**真实存在的列**：trkErr/trkSteer/trkBits 在 8 列的老数据里
    恒为 0，这时 `valid=False`，报告里会标出来而不是假装算出了 0。
    """
    n = len(run)
    moving = [r for r in run if abs(r.act) > 50 or abs(r.actR) > 50] or run
    errs = [r.trk for r in moving]
    m = len(errs)
    rms = (sum(e * e for e in errs) / m) ** 0.5 if m else 0.0
    peakerr = max((abs(e) for e in errs), default=0.0)

    lost = lost_runs = 0
    in_run = False
    for r in moving:
        if r.bits == 0:
            lost += 1
            if not in_run:
                lost_runs += 1
                in_run = True
        else:
            in_run = False

    # 转向量饱和：固件 TRK_STEER_MAX = 0.18 m/s（track.c:71）
    sat = sum(1 for r in moving if abs(r.steer) >= 0.17)
    sat_pct = sat / m * 100.0 if m else 0.0

    cross = 0
    for i in range(1, m):
        if errs[i - 1] * errs[i] < 0:
            cross += 1
    dur = (moving[-1][0] - moving[0][0]) / 1000.0 if m else 0.0

    # 数据里到底有没有这些列？直接看解析时记录的 has_tail ——
    # 不要靠"值是不是全 0"猜（真的全 0 也是合法数据），这正是上次扩列
    # 踩坑的根源：用值猜列，猜错了不报错。
    has_tail = any(r.has_tail for r in run)
    # 有尾组就代表里程列在（tag 与里程是同一次扩展里的后 9 列）；
    # 全 0 只说明"没推车 / 刚清零"，单独标出来免得误判成"没有这列"。
    odom_all_zero = all(r.odomL == 0 and r.odomR == 0 for r in run)
    return dict(n=n, valid=has_tail, has_odom=has_tail, odom_all_zero=odom_all_zero,
                rms=rms, peak=peakerr,
                lost=lost, lost_runs=lost_runs, sat_pct=sat_pct,
                osc=(cross / dur if dur > 0 else 0.0), hdg=run[-1].hdg)


def report_tags(rows):
    """同一趟记录里跑了好几组参数 → 按 tag 分组对比（上车自动扫参）。

    ⚠️ 只统计**带扩展列**的行：老 8 列数据根本没有 tag 列，解析时补的 0
       会把它们全塞进"第 1 组 tag=0"，把扫参对比污染掉。这是"用值猜列"
       的经典事故，所以这里用 has_tail 明确判断。
    """
    ext = [r for r in rows if r.has_tail]
    if not ext:
        print("═══ tag 分组：跳过（这段数据是 8 列老格式，没有 tag 列）\n")
        return False

    tags = []
    for r in ext:
        if r.tag not in tags:
            tags.append(r.tag)
    if len(tags) <= 1:
        print(f"═══ tag 分组：只有 1 种 tag（{tags[0]}），不是扫参数据 —— 跳过对比\n")
        return False

    print("═══ tag 分组（上车自动扫参：tag = 组号×1000 + kp×100，见 track.c:245）")
    print("   组   tag    kp   条数   丢线  丢线段     RMS     峰值  转向饱和%  振荡/s"
          "    末端里程 L / R (cm)")
    print("  " + "─" * 100)
    for tg in sorted(tags):
        grp = [r for r in ext if r.tag == tg]
        a = track_metrics(grp)
        od = odom(grp)
        print(f"  {grp[0].group + 1:>3}  {tg:>5}  {grp[0].kp100 / 100.0:>5.2f}"
              f"  {a['n']:>5}  {a['lost']:>5}  {a['lost_runs']:>6}"
              f"  {a['rms']:>8.4f}  {a['peak']:>7.3f}  {a['sat_pct']:>8.1f}"
              f"  {a['osc']:>7.1f}"
              f"  {od['l1']:>7} / {od['r1']:<7}")
    print("  挑组看三列：丢线段（越少越好）、RMS（越小越稳）、振荡/s（越小越不画龙）")
    print("  ⚠️ 表里是**所有**见过的 tag（含单段记录自己的 tag）；"
          "只有扫参时 tag 才会依次变化（track.c:245）")
    if not any(r.tag != 0 for r in ext):
        print("  ⚠️ 全部 tag = 0：这趟不是扫参数据（单段记录 tag 一直是 0）")
    print()
    return True


def ascii_plot(samples, tgt, width=72, height=13):
    if not samples:
        return
    ys = [a for _, a in samples]
    y0, y1 = min(min(ys), 0), max(max(ys), tgt)
    if y1 - y0 < 1:
        y1 = y0 + 1
    n = len(samples)
    grid = [[' '] * width for _ in range(height)]
    tmax = samples[-1][0] or 1

    def put(x, y, ch):
        xx = int(x / tmax * (width - 1))
        yy = int((y - y0) / (y1 - y0) * (height - 1))
        yy = height - 1 - max(0, min(height - 1, yy))
        if 0 <= xx < width:
            grid[yy][xx] = ch

    tl = int((tgt - y0) / (y1 - y0) * (height - 1))
    tl = height - 1 - max(0, min(height - 1, tl))
    for x in range(width):
        if grid[tl][x] == ' ':
            grid[tl][x] = '-'

    for t, a in samples:
        put(t, a, '*')

    print(f"    {y1:8.0f} ┌" + "─" * (width - 2) + "┐")
    for row in grid:
        print(f"    {'':8s} │" + "".join(row) + "│")
    print(f"    {y0:8.0f} └" + "─" * (width - 2) + "┘")
    print(f"    {'':8s}  0{' ' * max(0, width - 14)}{tmax / 1000.0:.2f}s")
    print(f"    {'':8s}  虚线 = 目标 {tgt:+d}，★ = 实测（每个控制周期一个点）")


def report(runs):
    print(f"\n抓到 {len(runs)} 段记录\n")
    for i, run in enumerate(runs, 1):
        a = analyze(run)
        print(f"═══ 第 {i} 段：目标 {a['tgt']:+d}，{a['n']} 个控制周期 / {a['dur']:.2f} s"
              f"   tag {a['tag']}"
              + (f"（第 {a['tag'] // 1000 + 1} 组，kp={a['tag'] % 1000 / 100.0:.2f}）" if a['tag'] else ""))
        print(f"    控制周期      平均 {a['dt_avg']:.1f} ms  最小 {a['dt_min']}  最大 {a['dt_max']}"
              f"   ← 逐周期实测的节奏")
        print(f"    稳态           {a['ss']:+.1f}   稳态误差 {a['ss_err']:+.1f} ({a['ss_pct']:+.2f}%)")
        print(f"    峰值           {a['peak']:+d}   超调 {a['overshoot']:+.1f}%")
        print(f"    上升时间 tr    {('%.0f ms' % a['tr']) if a['tr'] is not None else '—'}"
              f"   调节时间 ts {('%.0f ms' % a['ts']) if a['ts'] is not None else '—'}")
        print(f"    🔴 逐周期抖动   {a['jitter']:.1f} counts/s RMS"
              f"   稳态峰峰值 {a['pp']}   过零 {a['crossings']} 次")
        print(f"    输出饱和占比   {a['sat_pct']:.1f}%")

        # ---- 里程（列 15/16）----
        od = a['odom']
        if a['trk']['has_odom']:
            note = "   ⚠️ 两列全 0（没推车 / 刚发过 O M 清零）" if a['trk']['odom_all_zero'] else ""
            print(f"    里程 odomL/R   段内 {od['dl']:+d} / {od['dr']:+d} cm"
                  f"   末端累计 {od['l1']} / {od['r1']} cm"
                  f"   （左右差 {od['l1'] - od['r1']:+d} cm）{note}")
            print(f"                   ⚠️ int16 上限 ±32767 cm ≈ ±327 m，超过才绕回（2026-10-04 起单位是 cm）")
        else:
            print(f"    里程 odomL/R（cm）   —（这段数据是 8 列老格式，没有 odom 列）")

        # ---- 巡线 / 转弯（列 8~13）----
        t = a['trk']
        if t['valid']:
            print(f"    航向/偏航率    末端 {t['hdg']:+.1f}°")
            print(f"    巡线偏差 RMS   {t['rms']:.4f}（峰值 {t['peak']:.3f}）"
                  f"   丢线 {t['lost']} 次 / {t['lost_runs']} 段"
                  f"   转向饱和 {t['sat_pct']:.1f}%   振荡 {t['osc']:.1f}/s")
        else:
            print(f"    巡线/转弯列    —（trkErr/trkSteer/trkBits 全 0：老格式没有这些列）")
        print()
        ascii_plot(a['samples'], a['tgt'])
        print()

    print("怎么判断（🔴 标记的是只有 100 Hz 数据才算得出来的）：")
    print("  · 稳态误差 ≈ 0        → 积分在工作")
    print("  · 超调 < 10% 可接受   → >30% 说明增益太大或采样滞后")
    print("  · 🔴 逐周期抖动        → 稳态时相邻周期差多少；" )
    print("                          这个是判断『抖不抖』的直接指标，20 ms 采样根本算不出来")
    print("  · 🔴 稳态峰峰值        → 稳态下最大最小差多少")
    print("  · 🔴 控制周期          → 应该稳定 10 ms；忽大忽小说明别的环在拖它")
    print("  · 输出饱和占比 >10%    → 起步阶段打满太久，容易积累超调")
    print("  · 里程 L/R 差          → 手推 1 m（1000 mm）看误差是否 < 3%；左右差大 = 轮径/打滑")
    print("                           末值超 ±32767 mm 就是 int16 绕回了，别再往上推")


def latest_event_dump(lines):
    """返回日志中最后一次完整倾倒的事件，跳过尚未倾倒完的记录。"""
    latest = []
    pending = None
    for line in lines:
        if re.search(r"\bBB: 共 \d+ 条", line):
            pending = []
        elif pending is not None:
            if "BB: 倾倒完毕" in line:
                latest, pending = pending, None
            else:
                match = re.search(
                    r"\b(?:BB: 事件 .*|BF,\d+,-?\d+,\d+|BR,\d+,[1-3],-?\d+,\d+|"
                    r"BA,\d+,\d+,-?\d+|B[SW],\d+,-?\d+|BSTOP,\d+,\d+,-?\d+,[A-Z-]+)\s*$",
                    line,
                )
                if match:
                    pending.append(match.group(0).strip())
    return latest


def main():
    ap = argparse.ArgumentParser(description="黑匣子数据分析（100 Hz 逐周期）")
    ap.add_argument("log_pos", nargs="?", default=None,
                    help="日志文件（等价于 --log；也支持 tools/web_debug.log）")
    ap.add_argument("--log", default=None)
    ap.add_argument("--tail", type=int, default=6000)
    ap.add_argument("--csv", default=None)
    ap.add_argument("--events", action="store_true", help="显示最近一次完整倾倒的测距、保护和停车事件")
    args = ap.parse_args()

    log = args.log or args.log_pos or os.path.join(os.path.dirname(__file__), "web_debug.log")

    lines = read_log(log, args.tail)
    if args.events:
        events = latest_event_dump(lines)
        if events:
            print("\n".join(events))
        else:
            print(f"✗ 最近一次完整倾倒没有事件记录：{log}")
        return

    rows = parse_bb(lines)
    if not rows:
        print(f"✗ 没找到黑匣子数据（B,... 行）于 {log}")
        print("\n在车上这样操作：")
        print("  1. 发 O 1     开始记录（可记 20 秒）")
        print("  2. 跑你的测试（例如 V 0.5 给个阶跃）")
        print("  3. 发 O 0     停止")
        print("  4. 发 O D     倾倒数据")
        print("  5. 重跑本脚本")
        return

    if args.csv:
        with io.open(args.csv, 'w', encoding='utf-8') as f:
            f.write(",".join(_FIELD_ALL) + "\n")       # 16 个字段全导出
            for r in rows:
                f.write(",".join(str(x) for x in r.fields) + "\n")
        print(f"✓ 已导出 {len(rows)} 行 × {len(_FIELD_ALL)} 列到 {args.csv}")

    report_tags(rows)
    report(split_runs(rows))


if __name__ == "__main__":
    main()
