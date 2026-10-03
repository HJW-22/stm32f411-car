# -*- coding: utf-8 -*-
"""TPS62933 输入去耦 (C4 10uF / C5 100nF) 与电机电流路径的几何关系。"""
import sys, os, json, math

HERE = os.path.dirname(os.path.abspath(__file__))
_LOGF = open(os.path.join(HERE, 'c4_tps.txt'), 'w', encoding='utf-8')


class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()


sys.stdout = _T()


def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()


MIL = 0.0254
fp = json.load(open(os.path.join(HERE, 'g27', 'FlyingProbeTesting.json'), encoding='utf-8'))
rows = [dict(zip(fp['pins']['fields'], r)) for r in fp['pins']['rows']]
comps = {c['COMPONENT_NAME']: c for c in
         (dict(zip(fp['components']['fields'], r)) for r in fp['components']['rows'])}

byref = {}
for p in rows:
    ref = p['PIN_NAME'].rsplit('_', 1)[0]
    byref.setdefault(ref, []).append(p)

for ref in ['C4', 'C5', 'U2', 'C13', 'C16', 'C14', 'C17', 'U6', 'U7', 'Q1', 'L1', 'C2', 'C3', 'C1']:
    if ref not in byref: continue
    c = comps.get(ref, {})
    P("\n=== %s  (%s)  中心 (%.3f, %.3f) mm ===" % (
        ref, c.get('COMPONENT_NAME', ''), c.get('X_COORDINATE', 0) * MIL, c.get('Y_COORDINATE', 0) * MIL))
    for p in sorted(byref[ref], key=lambda q: q['PIN_NO']):
        P("   脚%-4s %-10s %-12s (%7.3f, %7.3f)  盘 %.2fx%.2f mm"
          % (p['PIN_NO'], p['PIN_NAME'], p['NET_NAME'],
             p['PIN_X'] * MIL, p['PIN_Y'] * MIL,
             p['PAD_SIZEX'] * MIL, p['PAD_SIZEY'] * MIL))


def pad(ref, pin):
    """注意：PIN_NO 是全板焊盘序号，不是元件的 1/2 脚号；必须按 PIN_NAME 匹配。"""
    nm = "%s_%s" % (ref, pin)
    for p in byref.get(ref, []):
        if p['PIN_NAME'] == nm:
            return (p['PIN_X'] * MIL, p['PIN_Y'] * MIL, p['NET_NAME'])
    return None


def dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


P("\n\n" + "=" * 78)
P("关键距离（焊盘中心到焊盘中心）")
P("=" * 78)

pairs = [
    ("TPS62933 输入去耦", 'C5', 2, 'U2', 3, "100nF -> VIN 脚"),
    ("TPS62933 输入去耦", 'C4', 2, 'U2', 3, "10uF  -> VIN 脚"),
    ("TPS62933 输入去耦", 'C5', 1, 'C4', 1, "两电容 GND 端互距"),
    ("A4950 左 高频去耦", 'C13', 2, 'U6', 5, "0.22uF -> U6 VBB"),
    ("A4950 右 高频去耦", 'C16', 2, 'U7', 5, "0.22uF -> U7 VBB"),
    ("12V 储能", 'C17', 1, 'U6', 5, "100uF -> U6 VBB"),
    ("12V 储能", 'C14', 1, 'U7', 5, "100uF -> U7 VBB"),
    ("电池入口", 'Q1', 1, 'U2', 3, "Q1 源极 -> U2 VIN"),
    ("电池入口", 'Q1', 1, 'C4', 2, "Q1 源极 -> 10uF"),
]
for (grp, r1, p1, r2, p2, note) in pairs:
    a = pad(r1, p1); b = pad(r2, p2)
    if not a or not b:
        P("  %-16s %s.%s -> %s.%s   取不到" % (grp, r1, p1, r2, p2)); continue
    P("  %-16s %-6s.%-2s [%-11s] -> %-6s.%-2s [%-11s]  %6.3f mm   %s"
      % (grp, r1, p1, a[2], r2, p2, b[2], dist(a, b), note))

P("\n\n" + "=" * 78)
P("12V 网上各电容的容值与位置（谁负责哪个频段）")
P("=" * 78)
caps = {'C1': '100nF', 'C4': '10uF', 'C5': '100nF', 'C13': '0.22uF', 'C16': '0.22uF',
        'C14': '100uF', 'C17': '100uF'}
P("  %-6s %-8s %-24s %s" % ("位号", "容值", "位置 (mm)", "作用"))
role = {'C1': 'U2 附近高频（离 U2 最近的一颗）', 'C4': 'TPS62933 输入储能+中频',
        'C5': 'TPS62933 输入高频', 'C13': 'U6(A4950) VBB 就地高频',
        'C16': 'U7(A4950) VBB 就地高频', 'C14': '电机侧 12V 储能',
        'C17': '电机侧 12V 储能'}
for ref in ['C5', 'C4', 'C1', 'C13', 'C16', 'C14', 'C17']:
    c = comps.get(ref)
    if not c: continue
    P("  %-6s %-8s (%7.3f, %7.3f)        %s"
      % (ref, caps.get(ref, ''), c['X_COORDINATE'] * MIL, c['Y_COORDINATE'] * MIL, role.get(ref, '')))

P("\n\n" + "=" * 78)
P("电容阻抗 @ 20 kHz（电机 PWM 频率）")
P("=" * 78)
f = 20e3
for ref, val, farad in [('C5', '100nF', 100e-9), ('C4', '10uF', 10e-6), ('C13/C16', '0.22uF(x2)', 0.22e-6),
                        ('C14/C17', '100uF(x2)', 200e-6)]:
    z = 1.0 / (2 * math.pi * f * farad)
    P("  %-10s %-10s  Zc = %8.4f Ω" % (ref, val, z))
P("\n  自谐振频率（陶瓷，ESL≈1nH）：")
for ref, val, farad in [('C5', '100nF', 100e-9), ('C4', '10uF', 10e-6), ('C13/C16', '0.22uF', 0.22e-6)]:
    f0 = 1.0 / (2 * math.pi * math.sqrt(1e-9 * farad))
    P("    %-10s %-8s  f0 = %.2f MHz" % (ref, val, f0 / 1e6))

_LOGF.close()
