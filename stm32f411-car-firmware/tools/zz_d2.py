#!/usr/bin/env python3
"""zz_d2.py —— 把 btn_audit / audit_raw 从"仪表盘该有控件"清单里删掉（它们搬去调参台了）。"""
D = 'tools/dashboard_test.js'
d = open(D, 'rb').read().decode('utf-8').replace('\r\n', '\n')
old = """                  'btn_audit', 'audit_raw', 'bb_on', 'bb_off', 'bb_stat', 'bb_dump', 'sweep',"""
new = """                  'bb_on', 'bb_off', 'bb_stat', 'bb_dump', 'sweep',"""
assert d.count(old) == 1, '锚点命中 %d 次' % d.count(old)
d = d.replace(old, new, 1)
open(D, 'wb').write(d.replace('\n', '\r\n').encode('utf-8'))
print('ok')
