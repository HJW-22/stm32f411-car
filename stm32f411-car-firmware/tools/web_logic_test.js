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

const PAGE = path.join(__dirname, 'web', 'index.html');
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
// 🔴 桩必须把 HTML 里写死的 value/min/max 也带上 —— 否则输入框是空串，
//    页面拼出来的命令会变成 "P" / "G K"（真浏览器里当然不是这样）。
for (const tag of html.match(/<input[^>]*>/g) || []) {
  const id = (tag.match(/id="([^"]+)"/) || [])[1];
  if (!id || !els.has(id)) continue;
  const v = (tag.match(/value="([^"]*)"/) || [])[1];
  if (v !== undefined) els.get(id).value = v;
}

const posts = [];
const postTimes = [];                      // 与 posts 一一对应（时间戳）：用于断言"发送密度"
let esInstance = null;
const handlers = {};                       // 页面注册的 keydown/keyup/blur

const sandbox = {
  console,
  document: {
    getElementById: (id) => { if (!els.has(id)) els.set(id, mkEl(id)); return els.get(id); },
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
    if (String(url).includes('/cmd')) { posts.push(String(opt && opt.body)); postTimes.push(Date.now()); }
    return Promise.resolve({
      json: async () => ({ ok: true, results: [{ ok: true, msg: 'ok' }] }),
      text: async () => 'TEST-VER',
    });
  },
  addEventListener: (type, fn) => { handlers[type] = fn; },
  confirm: () => true,
  navigator: { sendBeacon() {} },
  localStorage: { getItem: () => null, setItem() {} },
  alert: () => {},
};
sandbox.window = sandbox;
sandbox.globalThis = sandbox;

// ----------------------------------------------------------------- 加载
console.log('=== 0. 加载页面脚本');
const js = html.match(/<script data-ver="[^"]*">([\s\S]*?)<\/script>/)[1];
try {
  vm.createContext(sandbox);
  vm.runInContext(js, sandbox, { filename: 'index.html<script>' });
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
  for (const [cmd, why] of [['F P', '1525'], ['Q B', '9600'], ['G K', 'kp/kd'], ['G S', '0.05'], ['A W', '防撞'], ['A P', '50']]) {
    posts.length = 0;
    typeFree(cmd);
    check(`无参 ${cmd} 被拦下`, posts.length === 0, JSON.stringify(posts));
    check(`  └ 日志说明了后果（${why}）`, $('log').childNodes.some(c => c.textContent.includes(why)),
          $('log').childNodes.slice(-1)[0]?.textContent);
  }
  posts.length = 0;
  typeFree('O P');
  check('只读的 O P 放行', lastPost() === 'O P', JSON.stringify(posts));
  typeFree('F P 20');
  check('带参数的 F P 20 放行', lastPost() === 'F P 20', JSON.stringify(posts));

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

  // --------------------------------------------------------------- 5. 键盘
  console.log('\n=== 5. 键盘混控（W/A/S/D + 松手只补一个 X）');
  posts.length = 0;
  handlers.keydown({ key: 'w', preventDefault() {} });
  await sleep(30);
  check('按住 W：原子 D 0.60 0.60（不是 L/R 两条）', posts.join(' | ') === 'D 0.60 0.60', posts.join(' | '));
  /* ⚠️ 这里要等 >80 ms 再按下一个键：闸门会压掉"同一毫秒级的重复"。
   *    真人也做不到 20 ms 内按两个键（何况 W+A 是同时按的）。*/
  await sleep(120);
  posts.length = 0;
  handlers.keydown({ key: 'a', preventDefault() {} });
  await sleep(30);
  check('W+A：内轮降速不归零（0.84 / 0.36）', posts.join(' | ') === 'D 0.84 0.36', posts.join(' | '));
  await sleep(120);
  handlers.keyup({ key: 'a', preventDefault() {} });
  await sleep(120);
  handlers.keyup({ key: 'w', preventDefault() {} });
  await sleep(30);
  check('全松开：最后一条是 X', lastPost() === 'X', posts.join(' | '));
  posts.length = 0;
  $('btn_estop').onclick();
  await sleep(20);
  check('急停发 X 且清空滑块', lastPost() === 'X' && $('sl').value === 0, `${posts.join('|')} sl=${$('sl').value}`);

  // ------------------------------------------------- 5a. 命令速率（防刷屏，2026-10-04 第三/四轮）
  console.log('\n=== 5a. 按住一个键 1 秒发多少条（刷屏复盘回归）');
  if ($('btn_arm').textContent.includes('已锁定')) $('btn_arm').onclick();  // 上一条(急停)把它锁了
  await sleep(20);
  posts.length = 0; postTimes.length = 0;
  const dstat0 = Object.assign({ asked: 0, posted: 0 }, sandbox.window.__dstat || {});
  handlers.keydown({ key: 'w', preventDefault() {} });
  await sleep(1000);          // setInterval 现在真的在跑（150 ms 键盘刷新）
  const dcmds = posts.filter(p => /^D /.test(p));
  /* 🔴 第四轮的正解：**按住不动就只发 1 条**。
   *    原来 1 秒 8~10 条（键盘 150 ms + 滑块心跳 100 ms + 滑块 80 ms 防抖，三路各发一条）。
   *    现在只有一条 —— 因为"值没变就不发"，而值确实没变。
   *    （这也是安全的：车端看门狗只在"有动力在输出"时计时，占空比是常数时不会误停。）*/
  check('按住 W 1 秒：只有 1 条 D（值没变就不发）',
        dcmds.length === 1, `${dcmds.length} 条: ${dcmds.join(' | ')}`);
  posts.length = 0;
  handlers.keyup({ key: 'w', preventDefault() {} });
  await sleep(30);
  check('  松手发 X', lastPost() === 'X', posts.join(' | '));
  /* 反向验证：**值真的变了就必须发**（否则车不会跟着动）*/
  posts.length = 0;
  handlers.keydown({ key: 'w', preventDefault() {} });
  await sleep(30);
  await sleep(120);
  handlers.keydown({ key: 'a', preventDefault() {} });   // 值变了：0.60/0.60 → 0.84/0.36
  await sleep(30);
  const dOnly = posts.filter(p => /^D /.test(p));
  /* ⚠️ 这里**不数条数**：150 ms 的键盘刷新定时器会在断言前后各插一拍，
   *    数条数必然是脆的（我第一版就是这么写错的，改了两遍）。
   *    真正要守的是：**值变了就一定发得出去** —— 否则车不跟着动。*/
  check('  再按一个键（值变了）⇒ 新的一对值确实发下去了',
        dOnly.some(p => p === 'D 0.84 0.36'), `posts=[${posts.join('] [')}]`);
  await sleep(120);
  handlers.keyup({ key: 'a', preventDefault() {} });
  await sleep(120);
  handlers.keyup({ key: 'w', preventDefault() {} });
  await sleep(30);
  /* 🔴 去重计数（可观测、确定性的断言）。
   *    ⚠️ 不要用"比较两条命令的时间戳差"来断言：JS 定时器只到毫秒，
   *    keydown 与定时器落在同一毫秒是正常现象，那样断言会假失败（踩过）。*/
  {
    const st = Object.assign({ asked: 0, posted: 0 }, sandbox.window.__dstat || {});
    const asked = st.asked - dstat0.asked, posted = st.posted - dstat0.posted;
    check('  闸门确实压掉了重复（asked > posted）',
          asked > posted, `asked=${asked} posted=${posted}`);
  }
  await sleep(30);

  // --------------------------------------------------------------- 5b. 车端保护锁
  console.log('\n=== 5b. 车端保护锁（neutral-first）：清空输入 + 拒绝下发动力 + 只补中位');
  // 车端 Q 报"锁=ON"（这就是固件新加的那一行）
  ev({ t: 'line', line: '    保护 锁=ON（只认中位：X 或 L0+R0） 看门狗=1500ms 已触发=1 斜坡=150ms | 收到命令=42 条' });
  await sleep(20);
  check('从 Q 认出车端已锁', $('driveinfo').textContent.includes('车端保护停车'),
        $('driveinfo').textContent);
  check('锁定即清空键盘与滑块', $('sl').value === 0 && $('sr').value === 0,
        `sl=${$('sl').value} sr=${$('sr').value}`);
  posts.length = 0;
  handlers.keydown({ key: 'w', preventDefault() {} });   // 用户按 W：必须**发不出去**
  await sleep(30);
  check('车端锁着时不发动力命令', posts.filter(p => /^D /.test(p)).length === 0, posts.join(' | '));
  check('  日志说明了原因', $('log').childNodes.some(c => c.textContent.includes('车端保护锁')), '');
  handlers.keyup({ key: 'w', preventDefault() {} });
  await sleep(30);
  check('松手回中位发的是一条 X（neutral-first）', posts.includes('X'), posts.join(' | '));
  // 车端解锁后再按 W，应该恢复
  ev({ t: 'line', line: '    保护 锁=OFF 看门狗=1500ms 已触发=0 斜坡=150ms | 收到命令=45 条' });
  await sleep(20);
  posts.length = 0;
  handlers.keydown({ key: 'w', preventDefault() {} });
  await sleep(30);
  check('车端解锁后 W 能重新下发', posts.includes('D 0.60 0.60'), posts.join(' | '));
  handlers.keyup({ key: 'w', preventDefault() {} });
  await sleep(30);
  $('btn_arm').onclick();   // 交回"已上锁"状态，后面的用例接着用

  // --------------------------------------------------------------- 5c. 失联清场
  console.log('\n=== 5c. 小车失联：清空键盘/滑块 + 提示"已停车，请重新操作"');
  $('btn_arm').onclick();
  handlers.keydown({ key: 'w', preventDefault() {} });
  await sleep(20);
  posts.length = 0;
  ev({ t: 'car', connected: false });      // 掉线沿
  await sleep(20);
  check('失联即清空按键与滑块', $('sl').value === 0 && $('sr').value === 0,
        `sl=${$('sl').value} sr=${$('sr').value}`);
  check('失联提示"重新操作"', $('driveinfo').textContent.includes('重新操作'), $('driveinfo').textContent);
  check('失联后驱动回到锁定态', $('btn_arm').textContent.includes('已锁定'), $('btn_arm').textContent);
  ev({ t: 'car', connected: true, addr: '192.168.6.50:56640' });
  await sleep(20);
  $('btn_arm').onclick();   // 解锁：后面用例还要发命令
  await sleep(20);

  // --------------------------------------------------------------- 6. 对账
  console.log('\n=== 6. 一键对账（命令序列 + 回读表）');
  await sleep(450);                      // 等前面 apply_spd 排的那条延时 Q 落地，别混进序列
  posts.length = 0;
  $('btn_audit').onclick();
  await sleep(1200);                     // 对账进行中，把回执喂进去
  ev({ t: 'line', line: 'OK  巡线 kp=0.130 kd=0.030' });
  ev({ t: 'line', line: 'OK  巡线基础速度 = 0.20 m/s' });
  ev({ t: 'line', line: 'OK  防撞阈值 = 250 mm' });
  ev({ t: 'line', line: 'OK  里程 L=730 mm  R=1212 mm  平均=971 mm' });
  await sleep(2400);
  const want = ['Q', 'G K 0.13 0.03', 'G S 0.20', 'A P 250', 'O P', 'G'];
  check('六条命令按顺序发出', JSON.stringify(posts) === JSON.stringify(want), JSON.stringify(posts));
  check('对账表渲染出来了', String($('audit_box').innerHTML).includes('<table'), String($('audit_box').innerHTML).slice(0, 60));
  check('表里出现一致项 ✅', String($('audit_box').innerHTML).includes('✅'));
  check('回读原文区有内容', $('audit_raw').textContent.includes('kp=0.130'), $('audit_raw').textContent.slice(0, 60));

  console.log(`\n=== 结果：${pass} 通过 / ${fail} 失败`);
  console.log('提醒：这只证明逻辑对；**样式/布局仍然要在浏览器里看一眼**。');
  process.exit(fail ? 1 : 0);
})();
