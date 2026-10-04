#!/usr/bin/env python3
"""_trim_tests.py —— 把测试里"滑块"相关用例删掉，换成现在页面真正有的部分。"""
P = 'tools/web_logic_test.js'
t = open(P, 'rb').read().decode('utf-8')
if '\r\n' in t:
    t = t.replace('\r\n', '\n')
    print('行尾转 LF')


def cut(a, b, what):
    global t
    assert t.count(a) == 1, f'{what}: 起点命中 {t.count(a)} 次'
    assert t.count(b) == 1, f'{what}: 终点命中 {t.count(b)} 次'
    i, j = t.index(a), t.index(b)
    assert i < j
    print(f'  {what}: 删 {j - i} 字符')
    t = t[:i] + t[j:]


# 把 "5. 滑块驾驶" / "5a. 心跳" / "5b." / "5c." 四段整体换成一段"输入框驾驶"
cut('  // --------------------------------------------------------------- 5. 滑块驾驶',
    '  // --------------------------------------------------------------- 6. 对账',
    '旧的 5/5a/5b/5c 全部')

NEW = r'''  // --------------------------------------------------------------- 5. 输入框驾驶
  /* 🔴 2026-10-04 第七轮：**滑块整块删掉**（用户："已经不需要滑块了，输入框输入即可"）。
   *    连带删掉了那条 100 ms 心跳（它只为"拖住滑块"服务），刷屏根源消失。
   *    这里只验现在页面真正有的东西：输入框能发命令、急停能发 X、
   *    车端锁着时不发动力命令、失联时提示用户重新操作。*/
  console.log('\n=== 5. 输入框驾驶（D <l> <r>）+ 急停 + 车端锁 + 失联');
  if ($('btn_arm').textContent.includes('已锁定')) $('btn_arm').onclick();  /* 确保已解锁 */
  await sleep(20);
  posts.length = 0;
  typeFree('D 0.30 0.70');                 /* 用户在输入框里打一条驾驶命令 */
  check('输入框能发原子双轮命令', lastPost() === 'D 0.30 0.70', posts.join(' | '));
  posts.length = 0;
  $('btn_estop').onclick();
  check('急停按钮发 X', lastPost() === 'X', posts.join(' | '));

  /* 车端锁着时：动力命令发不出去，但**停车命令必须能发**（否则解锁的钥匙被锁在门里）*/
  ev({ t: 'line', line: '    保护 锁=ON（只认中位：X 或 L0+R0） 看门狗=1500ms 已触发=1 斜坡=150ms | 收到命令=42 条' });
  await sleep(30);
  posts.length = 0;
  typeFree('D 0.30 0.70');
  check('车端锁着时不发动力命令', posts.filter(p => /^D /.test(p)).length === 0, posts.join(' | '));
  check('  日志说明了原因', $('log').childNodes.some(c => /车端保护锁|保护锁/.test(c.textContent)), '');
  posts.length = 0;
  typeFree('X');
  check('  但停车命令 X **能发出去**（解锁的钥匙不能在门里）', posts.includes('X'), posts.join(' | '));
  ev({ t: 'line', line: '    保护 锁=OFF 看门狗=1500ms 已触发=0 斜坡=150ms | 收到命令=45 条' });
  await sleep(30);
  posts.length = 0;
  typeFree('D 0.30 0.70');
  check('车端解锁后输入框能重新下发', posts.includes('D 0.30 0.70'), posts.join(' | '));
  $('btn_estop').onclick();
  await sleep(20);

  // --------------------------------------------------------------- 5c. 失联提示
  console.log('\n=== 5c. 小车失联：提示"请重新操作"');
  ev({ t: 'car', connected: false });      // 掉线沿
  await sleep(20);
  check('失联提示"重新操作"', $('driveinfo').textContent.includes('重新操作'), $('driveinfo').textContent);
  ev({ t: 'car', connected: true, addr: '192.168.6.50:56640' });
  await sleep(20);
  if ($('btn_arm').textContent.includes('已锁定')) $('btn_arm').onclick();  /* 后面用例还要发命令 */
  await sleep(20);

'''
i = t.index('  // --------------------------------------------------------------- 6. 对账')
t = t[:i] + NEW + t[i:]

# 清掉对已删元素的引用/断言
for bad in ["check('锁定即清空滑块'", "check('失联即清空滑块'"]:
    assert bad not in t, f'还残留: {bad}'

open(P, 'wb').write(t.replace('\n', '\r\n').encode('utf-8'))
print('已重写 5/5a/5b/5c 段')
