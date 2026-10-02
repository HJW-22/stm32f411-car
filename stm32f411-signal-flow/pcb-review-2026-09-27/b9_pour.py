# -*- coding: utf-8 -*-
"""从 .epru 抽出所有铺铜对象（带名字 POURn），算出板坐标 bbox。"""
import sys, os, json
_LOGF = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'b9_pour.txt'), 'w', encoding='utf-8')
class _T:
    def write(self, t):
        _LOGF.write(t)
        try: sys.__stdout__.write(t)
        except Exception: pass
    def flush(self): _LOGF.flush()
sys.stdout = _T()
def P(*a):
    sys.stdout.write(" ".join(str(x) for x in a) + "\n"); sys.stdout.flush()

EP = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27\ep27\Altium_stm32f411校赛小车扩展板_2026-09-24.epru"
MIL = 0.0254
lines = [l.rstrip('|') for l in open(EP, encoding='utf-8', errors='replace').read().split('\n')]

pours = []
for ln in lines:
    if '"type":"POUR"' not in ln or '||' not in ln: continue
    try:
        b = json.loads(ln.split('||', 1)[1])
    except Exception:
        continue
    pours.append(b)
P("POUR 对象总数: %d" % len(pours))

def bbox(path):
    """path 可能是 [[...]] 或 [...]，里面混着 'L'/'R'/'CIRCLE' 标记。把所有数字对当顶点。"""
    flat = path
    while isinstance(flat, list) and len(flat) == 1 and isinstance(flat[0], list):
        flat = flat[0]
    if isinstance(flat, list) and flat and flat[0] == 'R':
        _, x, y, w, h = flat[0], flat[1], flat[2], flat[3], flat[4]
        return x, y, x + w, y + h
    nums = []
    i = 0
    while i < len(flat):
        v = flat[i]
        if isinstance(v, str):
            i += 1; continue
        if i + 1 < len(flat) and isinstance(flat[i + 1], (int, float)):
            nums.append((v, flat[i + 1])); i += 2
        else:
            i += 1
    if not nums: return None
    xs = [n[0] for n in nums]; ys = [n[1] for n in nums]
    return min(xs), min(ys), max(xs), max(ys)

P()
P("%-8s %-12s %-6s %-10s %-10s %-10s %-10s  %s" % ("名字", "网络", "层", "x0", "y0", "x1", "y1", "尺寸 mm"))
P("-" * 96)
rows = []
for b in pours:
    bb = bbox(b.get('path'))
    if not bb: continue
    x0, y0, x1, y1 = [v * MIL for v in bb]
    lay = b.get('layerId')
    rows.append((b.get('name', '?'), b.get('netName', ''), lay, x0, y0, x1, y1))
rows.sort(key=lambda r: (int(''.join(c for c in r[0] if c.isdigit()) or 0)))
for (nm, net, lay, x0, y0, x1, y1) in rows:
    P("%-8s %-12s %-6s %-10.2f %-10.2f %-10.2f %-10.2f  %.2f x %.2f" %
      (nm, net, "顶" if lay == 1 else "底", x0, y0, x1, y1, x1 - x0, y1 - y0))

P()
P("=" * 96)
P("你要看的三块：POUR8 / POUR9 / POUR14")
P("=" * 96)
for want in ('POUR8', 'POUR9', 'POUR14'):
    hit = [r for r in rows if r[0] == want]
    if not hit:
        P("  %s : **没找到**" % want); continue
    nm, net, lay, x0, y0, x1, y1 = hit[0]
    P("  %-8s 网络=%-10s 层=%s   bbox x[%.2f, %.2f] y[%.2f, %.2f]   %.2f x %.2f mm"
      % (nm, net, "顶层" if lay == 1 else "底层", x0, x1, y0, y1, x1 - x0, y1 - y0))

# 两两求交
P()
P("  两两重叠检查（交集 bbox）：")
sel = {}
for want in ('POUR8', 'POUR9', 'POUR14'):
    hit = [r for r in rows if r[0] == want]
    if hit: sel[want] = hit[0]
keys = sorted(sel)
for i in range(len(keys)):
    for j in range(i + 1, len(keys)):
        a, b = sel[keys[i]], sel[keys[j]]
        ix0, iy0 = max(a[3], b[3]), max(a[4], b[4])
        ix1, iy1 = min(a[5], b[5]), min(a[6], b[6])
        if ix1 > ix0 and iy1 > iy0:
            P("     %s ∩ %s = x[%.2f, %.2f] y[%.2f, %.2f]   %.2f x %.2f mm  (有重叠)"
              % (keys[i], keys[j], ix0, ix1, iy0, iy1, ix1 - ix0, iy1 - iy0))
        else:
            P("     %s ∩ %s = **没有重叠**  (x 间隙 %.2f, y 间隙 %.2f)"
              % (keys[i], keys[j], max(0, max(a[3], b[3]) - min(a[5], b[5])),
                 max(0, max(a[4], b[4]) - min(a[6], b[6]))))
_LOGF.close()
