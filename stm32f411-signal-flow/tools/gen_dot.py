import json, io, sys, collections
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

OUT = r'C:\Users\16117\Desktop\stm32f411-signal-flow\data'
d = json.load(open(OUT + r'\netlist.json', encoding='utf-8'))
comps = {c['designator']: c for c in d['components']}
nets = d['nets']


def esc(s):
    return str(s).replace('\\', '\\\\').replace('"', '\\"')


PWR = {'GND', 'VCC_+5V', 'VCC_+3.3V', 'VIN_12V'}

lines = []
lines.append('graph netlist {')
lines.append('  graph [rankdir=LR, fontname="Microsoft YaHei", overlap=false, splines=true];')
lines.append('  node  [fontname="Microsoft YaHei", shape=box, style="rounded,filled", fillcolor="#dbeafe"];')
lines.append('  edge  [fontname="Microsoft YaHei", fontsize=9];')
lines.append('')
lines.append('  // ---- 元件节点 ----')
for des in sorted(comps, key=lambda x: (x[0], x)):
    c = comps[des]
    parts = [des]
    if c['device_title']:
        parts.append(c['device_title'])
    if c['value']:
        parts.append(c['value'])
    label = '\\n'.join(parts)
    colour = '#fde68a' if des.startswith(('R', 'C')) else ('#bbf7d0' if des.startswith(('U', 'Q', 'D', 'L')) else '#dbeafe')
    if des == 'U5':
        colour = '#93c5fd'
    lines.append('  "%s" [label="%s", fillcolor="%s"];' % (esc(des), esc(label), colour))

lines.append('')
lines.append('  // ---- 网络节点 ----')
for net in sorted(nets):
    if net in PWR:
        continue
    lines.append('  "N_%s" [label="%s", shape=ellipse, fillcolor="#f3f4f6", fontsize=9];' % (esc(net), esc(net)))

lines.append('')
lines.append('  // ---- 连接边 ----')
for net in sorted(nets):
    if net in PWR:
        continue
    for c in nets[net]:
        lines.append('  "%s" -- "N_%s" [label="%s"];' % (esc(c['designator']), esc(net), esc(c['pad'])))

lines.append('')
lines.append('  // ---- 电源轨 (星形，避免连线过多) ----')
for p in sorted(PWR):
    lines.append('  "PWR_%s" [label="%s", shape=ellipse, fillcolor="#fecaca", penwidth=2];' % (esc(p), esc(p)))
for p in sorted(PWR):
    for c in nets.get(p, []):
        lines.append('  "PWR_%s" -- "%s" [style=dashed, color="#b91c1c", fontsize=8];' % (esc(p), esc(c['designator'])))

lines.append('}')

path = OUT + r'\signal-flow.dot'
open(path, 'w', encoding='utf-8').write('\n'.join(lines))
print('written:', path, len('\n'.join(lines)), 'bytes')
print('node count:', len(comps), 'component +', len(nets) - len(PWR), 'net +', len(PWR), 'power')
print('edge count:', sum(len(v) for v in nets.values()))
