#!/usr/bin/env python3
"""_dbg_audit.py —— 临时诊断：对账循环到底发了几条。"""
A = 'tools/dashboard_test.js'
a = open(A, 'rb').read().decode('utf-8').replace('\r\n', '\n')
old = """    check('对账发的是那串命令（顺序对）',"""
new = """    console.log('      DBG posts=[' + posts.join('] [') + ']  audit_st=' + JSON.stringify(els.get('audit_st').textContent));
    check('对账发的是那串命令（顺序对）',"""
assert a.count(old) == 1
a = a.replace(old, new, 1)
open(A, 'wb').write(a.replace('\n', '\r\n').encode('utf-8'))
print('ok')
