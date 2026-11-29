#!/usr/bin/env node
/**
 * web_logic_test.js —— 网页控制台的"无浏览器"逻辑测试（离线，不用车、不用浏览器）
 *
 * 为什么需要它：
 *   index.html 是单文件、内联脚本，改完只能靠"人肉刷新看有没有报错"。
 *   这个脚本用最小 DOM 桩把页面的 <script> 真跑起来，然后**点按钮、灌遥测、喂回执**，
 *   断言页面内部状态（回读值、回执配色、拦截行为、键盘混控、对账流程……）。
 *   它能抓的是**逻辑错**（抛异常、正则不对、状态没更新）；
 *   抓不到的是**渲染/样式问题** —— 那部分仍然要人眼看浏览器。
 *
 * 用法：node tools\web_logic_test.js      （全过退 0，有失败退 1）
 */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

/* 🔴 2026-10-04：页面拆成两个文件（仪表盘 index.html / 调参台 tune.html）。
 *  这个用例集主要验**调参/回读/命令台**那一套 ⇒ 默认验 tune.html（它保留全部 JS）。
 *  用法：node tools\web_logic_test.js [index.html|tune.html] */
const WHICH = process.argv[2] || 'tune.html';
const PAGE = path.join(__dirname, 'web', WHICH);
const html = fs.readFileSync(PAGE, 'utf8');

let pass = 0, fail = 0;
const check = (name, cond, extra = '') => {
  if (cond) { pass++; console.log(`  [OK] ${name}`); }
  else { fail++; console.log(`  [!!] ${name}   ${extra}`); }
};

// ----------------------------------------------------------------- DOM 桩
const ids = [...html.matchAll(/id="([^"]+)"/g)].map(m => m[1]);
const els = new Map();
const ctx2d = new Proxy({}, {
  get(t, k) { return (k in t) ? t[k] : (() => new Proxy({}, { get: () => () => {} })); },
  set(t, k, v) { t[k] = v; return true; },
});
function mkEl(id) {
  return {
    id, textContent: '', innerHTML: '', className: '', value: '', disabled: false,
    title: '', style: {}, dataset: {}, childNodes: [], scrollTop: 0, scrollHeight: 0,
    clientWidth: 400, clientHeight: 200, width: 400, height: 200,
    onclick: null, oninput: null, onchange: null,
    appendChild(c) { this.childNodes.push(c); return c; },
    removeChild(c) { const i = this.childNodes.indexOf(c); if (i >= 0) this.childNodes.splice(i, 1); return c; },
    get firstChild() { return this.childNodes[0] || null; },
    addEventListener() {}, focus() {}, blur() {}, closest: () => null,
    getContext: () => ctx2d,
  };
}
for (const id of ids) els.set(id, mkEl(id));
const DECLARED = new Set(ids);   /* 只造页面里真有的元素（真浏览器行为）*/
// 🔴 桩必须把 HTML 里写死的 value/min/max 也带上 —— 否则输入框是空串，
//    页面拼出来的命令会变成 "P" / "G K"（真浏览器里当然不是这样）。
for (const tag of html.match(/<input[^>]*>/g) || []) {
  const id = (tag.match(/id="([^"]+)"/) || [])[1];
  if (!id || !els.has(id)) continue;
  const v = (tag.match(/value="([^"]*)"/) || [])[1];
  if (v !== undefined) els.get(id).value = v;
}

const posts = [];
const storage = new Map();
const fieldRecordName = '2026-11-28-赛道实测.md';
const postTimes = [];                      // 与 posts 一一对应（时间戳）：用于断言"发送密度"
let esInstance = null;
const handlers = {};                       // 页面注册的 keydown/keyup/blur

const sandbox = {
  console,
  document: {
    getElementById: (id) => {
      if (els.has(id)) return els.get(id);
      if (DECLARED.has(id)) { els.set(id, mkEl(id)); return els.get(id); }
      return null;                     /* 真浏览器：没这个 id 就是 null */
    },
    querySelector: (sel) => (String(sel).includes('data-ver') ? { dataset: { ver: 'TEST-VER' } } : mkEl('q')),
    querySelectorAll: () => [],
    createElement: (tag) => mkEl('new-' + tag),
    addEventListener() {},
    activeElement: { tagName: 'BODY' },
  },
  devicePixelRatio: 1,
  performance: { now: () => Date.now() },
  setTimeout, clearTimeout,
  /* 🔴 2026-10-04 第三轮改：setInterval 从"空桩（返回 0、永不触发）"改成**真的跑**。
   *  为什么必须改：页面里那些定时器**正是刷屏事故的现场** ——
   *    · 150 ms 键盘刷新（按住键时补命令）
   *    · 500 ms 只补中位（车端锁着时）
   *  空桩的话，"按住键 1 秒发多少条"这类回归根本测不到。
   *  ⚠️ 周期下限压到 150 ms：如果谁再加一条 ≤100 ms 的定时器（就像被删掉的那条
   *     100 ms 心跳），这里会拖慢它的触发次数 —— 这是刻意的"护栏"。
   *  ⚠️ 第一次触发用真 setInterval（等一个周期）。**不要**用 0.001 ms 抢跑：
   *     那会让它和 keydown 落在同一毫秒里，把 80 ms 去重逼到毫秒边界（假失败）。*/
  setInterval: (fn, ms) => setInterval(fn, Math.max(ms, 150)),
  clearInterval,
  EventSource: class { constructor(u) { this.url = u; esInstance = this; } },
  fetch: (url, opt) => {
    if (url === '/field-profile') {
      return Promise.resolve({
        ok: true,
        json: async () => ({
          name: fieldRecordName,
          markdown: fs.readFileSync(path.join(__dirname, '..', '..', '记录', fieldRecordName), 'utf8'),
        }),
      });
    }
    if (String(url).includes('/cmd')) { posts.push(String(opt && opt.body)); postTimes.push(Date.now()); }
    return Promise.resolve({
      json: async () => ({ ok: true, results: [{ ok: true, msg: 'ok' }] }),
      text: async () => 'TEST-VER',
    });
  },
  addEventListener: (type, fn) => { handlers[type] = fn; },
  confirm: () => true,
  navigator: { sendBeacon() {} },
  localStorage: { getItem: key => storage.get(key) ?? null, setItem: (key, value) => storage.set(key, value) },
  alert: () => {},
};
sandbox.window = sandbox;
sandbox.globalThis = sandbox;

// ----------------------------------------------------------------- 加载
console.log('=== 0. 加载页面脚本：' + WHICH);
const js = html.match(/<script data-ver="[^"]*">([\s\S]*?)<\/script>/)[1];
try {
  vm.createContext(sandbox);
  vm.runInContext(js, sandbox, { filename: WHICH + '<script>' });
  check('脚本加载无异常', true);
} catch (e) {
  check('脚本加载无异常', false, `${e.message}\n${(e.stack || '').split('\n').slice(0, 4).join('\n')}`);
  process.exit(1);
}
const $ = (id) => els.get(id);
const ev = (obj) => esInstance.onmessage({ data: JSON.stringify(obj) });
const lastPost = () => posts[posts.length - 1];
const sleep = (ms) => new Promise(r => setTimeout(r, ms));

(async function main() {
  // --------------------------------------------------------------- 1. 遥测
  console.log('\n=== 1. 遥测灌进去，DOM 该更新的都更新');
  ev({ t: 'car', connected: true, addr: '192.168.6.50:56634' });
  /* 🔴 2026-10-04 复盘回归：车一上线**不能**自动发 Q。
   *    原来这里每 1 s 一条 Q（Q 一次回 8 行）⇒ 命令台每秒刷 8 行、每分钟 480 行。
   *    教训：Q 是"给人看的一次性对账"，**不是心跳**；只有真要开车时才问。*/
  await sleep(30);
  check('车一上线：页面不主动发任何命令（空闲必须安静）',
        posts.length === 0, posts.join(' | '));
  ev({ t: 'telem', ms: 1371000, vbat: 11.87, l: -0.8, r: 0.8, encl: 1456, encr: 728,
       key: 2, wifi: 'ON', spd: { tgt: [1426, 1426], act: [1400, 1420], duty: [0.5, 0.5] },
       trk: 0.125, bm: 0x18, lost: false, tof: 675, yaw: 12.3, auto: '前进', distl: 730, distr: 1212 });
  check('电压', $('h_vbat').textContent === '11.87', $('h_vbat').textContent);
  check('右轮 rpm = 728/1456*60 = 30', $('t_rrpm').textContent === '30', $('t_rrpm').textContent);
  check('左轮 m/s = 1456/7130.3 ≈ 0.20', $('t_lspd').textContent === '0.20', $('t_lspd').textContent);
  check('命令占空比带符号', $('t_duty').textContent === '-0.80 / 0.80', $('t_duty').textContent);
  check('速度环 tgt→act', $('t_spd').textContent === '1426/1426 → 1400/1420 cps', $('t_spd').textContent);
  check('巡线偏差 + 位图', $('t_trk').textContent.includes('0.125') && $('t_trk').textContent.includes('0x18'), $('t_trk').textContent);
  check('避障状态（旧页面丢掉的字段）', $('t_auto').textContent === '前进', $('t_auto').textContent);
  check('里程 DIST（pc_web 修好后才有）', $('t_odom').textContent === '730/1212 mm', $('t_odom').textContent);
  ev({ t: 'telem', ms: 1372000, vbat: 11.8, l: 0, r: 0, encl: 0, encr: 0, key: 0, wifi: 'ON', imerr: -1 });
  check('IMU 掉线能显示出来', $('t_imu').textContent.includes('掉线'), $('t_imu').textContent);

  // --------------------------------------------------------------- 2. 拦截
  console.log('\n=== 2. 锁定 / 危险命令拦截（发不出去 = posts 不增长）');
  const typeFree = (cmd) => { $('free').value = cmd; $('btn_free').onclick(); };
  posts.length = 0;
  typeFree('L 0.6');
  check('锁定时运动命令被拦', posts.length === 0, JSON.stringify(posts));
  check('日志说明了原因', $('log').childNodes.some(c => c.textContent.includes('已锁定')));
  // `Q B` 查询波特率，带参数时会切换波特率并断开链路。
  for (const [cmd, why] of [['Q B 0', '9600'], ['Q B 1', '115200']]) {
    posts.length = 0;
    typeFree(cmd);
    check(`危险命令 ${cmd} 被拦下`, posts.length === 0, JSON.stringify(posts));
    check(`  └ 日志说明了后果（切 ${why}）`, $('log').childNodes.some(c => c.textContent.includes(why)),
          $('log').childNodes.slice(-1)[0]?.textContent);
  }
  for (const cmd of ['Q B', 'A W', 'G K', 'G S', 'A P']) {
    posts.length = 0;
    typeFree(cmd);
    check(`无参 ${cmd} 放行（现在是无副作用的纯查询）`, lastPost() === cmd, JSON.stringify(posts));
  }
  posts.length = 0;
  typeFree('O P');
  check('只读的 O P 放行', lastPost() === 'O P', JSON.stringify(posts));

  // --------------------------------------------------------------- 3. 解锁
  console.log('\n=== 3. 解锁后能真正下发');
  posts.length = 0;
  $('btn_arm').onclick();
  await sleep(20);
  check('点"解锁"时问一次车身状态（只 1 条 Q）',
        posts.filter(p => p === 'Q').length === 1, posts.join(' | '));
  posts.length = 0;
  typeFree('L 0.6');
  check('解锁后 L 0.6 发出去了', lastPost() === 'L 0.6', JSON.stringify(posts));
  ev({ t: 'line', line: 'OK  L=+0.60  R=+0.00' });        // 清掉 L 的 pending（页面按 FIFO 配对）
  posts.length = 0;
  $('apply_spd').onclick();
  check('速度环应用 = P <kp> <ki> <kd>（顺序）', lastPost().startsWith('P 0.00012 0.002 0'), lastPost());
  ev({ t: 'line', line: 'OK  PID  kp=0.000120  ki=0.002000  kd=0.000000' });   // 清掉 P 的 pending

  // --------------------------------------------------------------- 4. 回执 + 回读
  console.log('\n=== 4. 回执配对 + 回读解析（喂实测原文）');
  posts.length = 0;
  $('read_spd').onclick();
  check('回读速度环发的是 Q', lastPost() === 'Q', JSON.stringify(posts));
  ev({ t: 'line', line: 'OK  速度环 OFF | kp=0.000120 ki=0.002000 kd=0.000000 | 堵转标志=0' });
  check('回执贴在卡片上并标绿', $('ack_spd').className.includes('ok'),
        `class="${$('ack_spd').className}" text="${$('ack_spd').textContent}" posts=${posts.join('|')}` +
        `\n      日志尾部：\n` + $('log').childNodes.slice(-4).map(c => '        ' + c.className + ' | ' + c.textContent).join('\n'));
  check('回读值解析成 kp/ki/kd', $('rb_spd').textContent.includes('kp=0.000120'), $('rb_spd').textContent);
  check('回读值回填输入框', String($('skp').value) === '0.00012', String($('skp').value));
  ev({ t: 'line', line: '    转弯: 空闲 | 蓝牙 9600 bps' });
  check('Q 第三行解出转弯状态', $('rb_turn').textContent.includes('空闲'), $('rb_turn').textContent);
  // 转向环读航向（实测原文：注意它是"转弯空闲"，没有冒号 —— 与 Q 的格式不同）
  posts.length = 0;
  $('y_read').onclick();
  check('读航向发的是 Y', lastPost() === 'Y', JSON.stringify(posts));
  ev({ t: 'line', line: 'OK  航向 -1.1°  转弯空闲' });
  check('Y 的回显能解出航向与转弯状态',
        $('rb_turn').textContent.includes('-1.1') && $('rb_turn').textContent.includes('空闲'),
        $('rb_turn').textContent);
  posts.length = 0;
  $('apply_spd').onclick();
  ev({ t: 'line', line: 'ERR 用法: P <kp> <ki> [kd]   例: P 0.0002 0.002' });
  check('ERR 回执标红', $('ack_spd').className.includes('bad'),
        `class="${$('ack_spd').className}" text="${$('ack_spd').textContent}" posts=${posts.join('|')}`);

  // --------------------------------------------------------------- 5. 输入框驾驶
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
  /* 🔴 2026-10-04 第八轮：`driveinfo` 随"驾驶卡片"一起删了 ⇒ 提示改到日志里看 */
  check('失联时在日志里提示重新操作',
        $('log').childNodes.some(c => c.textContent.includes('失联')), '');
  ev({ t: 'car', connected: true, addr: '192.168.6.50:56640' });
  await sleep(20);
  if ($('btn_arm').textContent.includes('已锁定')) $('btn_arm').onclick();  /* 后面用例还要发命令 */
  await sleep(20);

  if ($('load_field_profile')) {
    console.log('\n=== 6. 实测参数只导入网页');
    posts.length = 0;
    await $('load_field_profile').onclick();
    const expected = { tbase: '0.65', acr: '0.30', aat: '250', adi: '140', adg: '45', axd: '1',
      field_clearance: '180', field_rejoin: '600', field_ramp: '900', field_loss: '3', field_tof: 'SHORT' };
    check('已知参数填入对应输入框',
          Object.entries(expected).every(([id, value]) => $(id).value === value));
    check('草稿记录了来源和参数',
          $('field_profile_status').textContent.includes(fieldRecordName) &&
          JSON.parse(storage.get('car_field_profile_draft')).values.field_clearance === '180');
    check('未记录的终点横带仍是原值', $('mxs').value === '3');
    const file = $('field_profile_file');
    file.files = [{ name: '另一份实测.md', text: async () =>
      '## 收车时的车端参数\n| 巡线 `G S` | 0.48 m/s |\n| 名义绕行角、绕行侧 | 40°，向左 |' }];
    await file.onchange();
    check('文件导入使用实际内容，支持不同速度和方向',
          $('tbase').value === '0.48' && $('adg').value === '40' && $('axd').value === '0');
    file.files = [{ name: '无效实测.md', text: async () =>
      '## 收车时的车端参数\n| 巡线 `G S` | 0.50 m/s |\n| 回线 `A L` | 9000 mm |' }];
    await file.onchange();
    check('非法参数导致整次导入被拒绝',
          $('tbase').value === '0.48' && $('field_profile_status').textContent.includes('A L 参数无效'));
    check('导入没有向小车发命令', posts.length === 0, posts.join(' | '));
  }

  console.log(`\n=== 结果：${pass} 通过 / ${fail} 失败`);
  console.log('提醒：这只证明逻辑对；**样式/布局仍然要在浏览器里看一眼**。');
  process.exit(fail ? 1 : 0);
})();
