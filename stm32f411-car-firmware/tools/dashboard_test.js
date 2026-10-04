#!/usr/bin/env node
/**
 * dashboard_test.js —— 仪表盘页（index.html）的自测
 *
 * 🔴 v2 的教训：第一版只做"文本检查"（卡片齐不齐、id 在不在），
 *    结果漏掉一个真 bug —— 拆页后 `#chart` 不在仪表盘上，`onTelem()` 里的
 *    `drawChart()` 抛异常，把后面的 `drawPose()` 一起带走了 ⇒ **俯视图空白**
 *    （用户报："俯视图 · 遥测 不显示了"）。
 *    ⇒ 现在会用最小 DOM 桩**真的把页面脚本跑起来**，灌一条遥测，
 *      断言"canvas 上确实画了东西、而且没抛异常"。
 *
 * 用法：node tools\dashboard_test.js     （全过退 0）
 */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const WEB = path.join(__dirname, 'web');
const dash = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8');
const tune = fs.readFileSync(path.join(WEB, 'tune.html'), 'utf8');
const audit = fs.readFileSync(path.join(WEB, 'audit.html'), 'utf8');

let pass = 0, fail = 0;
const check = (name, cond, extra = '') => {
  if (cond) { pass++; console.log(`  [OK] ${name}`); }
  else { fail++; console.log(`  [!!] ${name}   ${extra}`); }
};
const cards = (h) => [...h.matchAll(/<h2>([^<]+)/g)].map(m => m[1].trim());
const has = (h, id) => h.includes(`id="${id}"`);

console.log('=== 1. 两页各自装了哪些卡片');
const dCards = cards(dash), tCards = cards(tune);
console.log('  仪表盘：' + dCards.join(' | '));
console.log('  调参台：' + tCards.join(' | '));
/* 2026-10-05 最终布局：左列=对账/外设，中列=俯视图，右列=命令台
   （闭环/里程 与 黑匣子/扫参 已挪到调参台）*/
/* 2026-10-05：对账搬到 audit.html；布局改成 2 列 × 2 行 */
check('仪表盘有 3 张卡：外设 / 俯视图 / 命令台',
      dCards.length === 3 &&
      ['外设', '俯视图', '命令台'].every(k => dCards.some(c => c.includes(k))),
      dCards.join(' | '));
/* 2026-10-05：防撞/避障 从标签页里独立成卡（原来长文案会顶出去）*/
/* 2026-10-05：黑匣子/扫参 与 闭环/里程 搬到 audit.html */
check('调参台有 4 张卡：调参 / 防撞·避障 / 转速曲线 / 命令台',
      tCards.length === 4 && tCards[0].includes('调参') &&
      ['防撞', '转速曲线', '命令台'].every(k => tCards.some(c => c.includes(k))),
      tCards.join(' | '));
/* 防撞已经独立成卡 ⇒ 标签页只剩 3 个（速度环/巡迹环/转向环）*/
check('调参标签剩 3 个（防撞已独立成卡）',
      ['data-ltab="spd"', 'data-ltab="trk"', 'data-ltab="turn"'].every(k => tune.includes(k)) &&
      !tune.includes('data-ltab="wall"') && !tune.includes('data-t2'));

console.log('\n=== 2. 仪表盘该有的控件');
for (const id of ['pose', 'h_ver', 'btn_arm', 'btn_estop',
                  't_lrpm', 't_rrpm', 't_lspd', 't_enc', 't_duty', 't_tof', 't_yaw', 't_key',
                  't_spd', 't_trk', 't_auto', 't_imu', 't_odom',
                  'led', 'led_hex', 'btn_led', 'free', 'btn_free', 'btn_clear', 'log']) {
  check(`  ${id}`, has(dash, id));
}

console.log('\n=== 3. 仪表盘**不该有**调参页的东西（拆页要干净）');
for (const [what, pat] of [
        ['调参卡片', '<h2>调参'], ['命令台/曲线双标签', 'data-t2="log"'],
        ['速度环参数输入框', 'id="skp"'], ['巡迹参数输入框', 'id="tkp"'],
        ['转向角输入框', 'id="ydeg"'], ['防撞阈值输入框', 'id="wmm"'],
        ['闭环/里程卡', '<h2>闭环 / 里程'], ['黑匣子卡', '<h2>黑匣子'],
        ['转速曲线 canvas', 'id="chart"'],
        ['调参标签页（属性）', 'data-ltab='], ['标签面板（属性）', 'data-lpanel=']]) {
  check(`  没有 ${what}`, !dash.includes(pat));
}

console.log('\n=== 4. 调参台该有的控件');
for (const id of ['skp', 'ski', 'skd', 'apply_spd', 'read_spd', 'rb_spd', 'ack_spd',
                  'tkp', 'tkd', 'tbase', 'apply_trk', 'read_trk',
                  'ydeg', 'y_go', 'y_read', 'y_cal', 'y_zero',
                  'wmm', 'w_set', 'w_read', 'w_clr', 'acr', 'a_on', 'a_off',
                  'chart', 'chart_clr', 'free', 'btn_free', 'log',
                  ]) {
  check(`  ${id}`, tune.includes(id));
}

console.log('\n=== 4b. 一键对账已独立成第三页 audit.html');
{
  const aCards = cards(audit);
  check('audit.html 有 4 张卡：一键对账 / 黑匣子·扫参 / 闭环·里程 / 命令台',
        aCards.length === 4 && aCards[0].includes('一键对账') &&
        ['黑匣子', '闭环', '命令台'].every(k => aCards.some(c => c.includes(k))),
        aCards.join(' | '));
  check('黑匣子控件在 audit.html', ['id="bb_on"', 'id="bb_off"', 'id="bb_stat"',
        'id="bb_dump"', 'id="sweep"'].every(k => audit.includes(k)));
  check('闭环/里程控件在 audit.html', ['id="mps"', 'id="btn_go"', 'id="btn_z"',
        'id="odom_clr"', 'id="odom_read"', 'id="ack_close"'].every(k => audit.includes(k)));
  check('这两张卡已从调参台移走',
        !tune.includes('id="bb_dump"') && !tune.includes('id="mps"'));
  check('对账控件都在 audit.html（btn_audit / audit_box / audit_raw / audit_st）',
        ['id="btn_audit"', 'id="audit_box"', 'id="audit_raw"', 'id="audit_st"']
          .every(k => audit.includes(k)));
  check('对账页有命令台（回读原文打在它的日志里）',
        audit.includes('id="log"') && audit.includes('id="free"'));
  check('对账页有隐藏的遥测暂存 span（共用 JS 要写）', audit.includes('id="t_lrpm"'));
  check('对账页有导航（回仪表盘 / 去调参台）',
        audit.includes('href="index.html"') && audit.includes('href="tune.html"'));
  check('对账已从另两页移走', !dash.includes('id="btn_audit"') && !tune.includes('id="btn_audit"'));
  check('另两页导航都有一键对账入口',
        dash.includes('href="audit.html"') && tune.includes('href="audit.html"'));
  check('对账页版本号与另两页一致',
        (audit.match(/data-ver="([^"]+)"/) || [])[1] ===
        (dash.match(/data-ver="([^"]+)"/) || [])[1]);
}

console.log('\n=== 4c. 按钮规范（用户："每个按钮都是独特的，太杂乱"）');
{
  const OLD = ['class="p"', 'class="g"', 'class="d "'];
  check('两页都没有旧的按钮类（p / g / d）',
        OLD.every(k => !dash.includes(k) && !tune.includes(k)),
        OLD.filter(k => dash.includes(k) || tune.includes(k)).join(' '));
  check('定义了四类角色 primary/success/danger + 按钮网格 .btnrow',
        dash.includes('button.primary{') && dash.includes('button.success{') &&
        dash.includes('button.danger{') && dash.includes('.btnrow{'));
  check('三个环的按钮数量与顺序一致（应用 → 回读 → 启动 → 停止）',
        /id="apply_spd"[\s\S]{0,200}id="read_spd"/.test(tune) &&
        /id="apply_trk"[\s\S]{0,300}id="read_trk"[\s\S]{0,300}id="track_on"[\s\S]{0,300}id="track_off"/.test(tune) &&
        /id="y_go"[\s\S]{0,300}id="y_read"/.test(tune));
  check('防撞/避障 是独立卡片（有自己的 h2 与回执行）',
        tune.includes('<h2>防撞 / 避障') && tune.includes('id="ack_wall"'));
}

console.log('\n=== 4e. 读数横向一排（用户："这些参数横向摆放,不要在下面"）');
check('读数用 HTML 格子（.ledger），不再画在 canvas 下部',
      dash.includes('class="ledger"') && dash.includes("['左轮', 't_lrpm'") === false);
check('.ledger 是 8 列网格（窄屏自动 4 / 2 列）',
      dash.includes('grid-template-columns:repeat(8,minmax(0,1fr))') &&
      dash.includes('repeat(4,minmax(0,1fr))'));
check('8 个读数 id 都在（左轮/右轮/速度/编码器/占空比/TOF/航向/按键）',
      ['t_lrpm', 't_rrpm', 't_lspd', 't_enc', 't_duty', 't_tof', 't_yaw', 't_key']
        .every(i => dash.includes(`id="${i}"`)));

console.log('\n=== 4d. 三页都要有隐藏遥测暂存 span（共用 JS 的落脚点）');
{
  /* 🔴 这个坑踩了三次：每次重建 <main> 都会把挂在卡片外的 span 丢掉，
     然后 web_logic_test 就报 "Cannot read properties of undefined (reading 'textContent')"。*/
  const NEED = ['t_lrpm', 't_rrpm', 't_lspd', 't_enc', 't_duty', 't_tof', 't_yaw',
                't_key', 't_spd', 't_trk', 't_auto', 't_imu', 't_odom'];
  for (const [name, h] of [['仪表盘', dash], ['调参台', tune], ['对账页', audit]]) {
    const miss = NEED.filter(i => !h.includes(`id="${i}"`));
    check(`${name}：13 个遥测暂存 span 齐全`, miss.length === 0, miss.join(','));
  }
}

console.log('\n=== 4f. HTML 结构健全（踩过：标签缺 > 导致整列塌掉）');
{
  const TAG = /^\s*<(div|section|span|button|input|canvas|pre)\b/;
  for (const [name, h] of [['仪表盘', dash], ['调参台', tune], ['对账页', audit]]) {
    const bad = h.split('\n').map((L, i) => [i + 1, L])
      .filter(([, L]) => TAG.test(L) && !L.slice(L.indexOf('<') + 1).includes('>'))
      .map(([i, L]) => i + ':' + L.trim().slice(0, 40));
    check(`${name}：标签都有收尾 >`, bad.length === 0, bad.join(' '));
    const o = (h.match(/<div\b/g) || []).length, c = (h.match(/<\/div>/g) || []).length;
    check(`${name}：<div> 与 </div> 配平`, o === c, `${o} vs ${c}`);
  }
  for (const [name, h] of [['仪表盘', dash], ['调参台', tune]]) {
    check(`${name}：两列等高（main 没有 align-items:start）`,
          !/^main\{[^\n]*align-items:start/.test(h));
    check(`${name}：两列都是 flex 纵向容器（等分/贴底）`,
          (h.match(/display:flex;flex-direction:column;justify-content:space-between/g) || []).length === 2);
  }
}

console.log('\n=== 5. 两页互链 + 版本自检各自的文件');
check('仪表盘顶部有去调参台的链接', dash.includes('href="tune.html"'));
check('调参台顶部有回仪表盘的链接', tune.includes('href="index.html"'));
check('仪表盘 /ver 不带参数（默认 index.html）', dash.includes("fetch('/ver', {cache:'no-store'})"));
check('调参台 /ver 指定 tune.html', tune.includes("fetch('/ver?p=tune.html'"));
/* 俯视图读数对齐（2026-10-05 用户："参数没有对齐"）
   —— 读数后来搬到了 HTML（.ledger），所以这里只留还成立的检查：
      ① canvas 里剩下的文字（状态药丸）仍必须显式设中线基线
      ② 药丸宽度统一（按最长一格量）
      ③ 读数格子改用 HTML 后，靠 CSS 的 overflow/ellipsis 防溢出 */
check('canvas 里的文字用统一中线基线（textBaseline=middle）',
      dash.includes("g.textBaseline = 'middle'"));
check('状态药丸宽度统一（按最长一格量，不再逐个变宽）',
      dash.includes('const cw2 = keyW + 6 + valW + 20'));
check('读数格子防溢出（nowrap + 省略号）',
      dash.includes('.ledger .v{') && dash.includes('text-overflow:ellipsis'));
check('三页版本号一致',
      new Set([dash, tune, audit].map(x => (x.match(/data-ver="([^"]+)"/) || [])[1])).size === 1,
      [dash, tune, audit].map(x => (x.match(/data-ver="([^"]+)"/) || [])[1]).join(' / '));

// ================================================================ 6. 真跑一遍页面脚本
/* 第 6/7 节要真跑脚本、喂遥测、等定时器 ⇒ 包进 async main
   （CommonJS 顶层不能 await；结果输出与 exit 也必须在 await 之后）*/
(async () => {
console.log('\n=== 6. 把仪表盘脚本真跑起来，灌遥测，看有没有画');
{
  const ids = [...dash.matchAll(/id="([^"]+)"/g)].map(m => m[1]);
  const els = new Map();
  let drawCalls = 0;
  const ctx = new Proxy({}, {
    get(t, k) {
      if (['fillStyle', 'strokeStyle', 'lineWidth', 'font', 'globalAlpha'].includes(k)) return t[k];
      if (k === 'measureText') return () => ({ width: 40 });
      if (k === 'createRadialGradient') return () => ({ addColorStop() {} });
      return () => { drawCalls++; };
    },
    set(t, k, v) { t[k] = v; return true; },
  });
  const mkEl = (id) => ({
    id, textContent: '', innerHTML: '', className: '', value: '', disabled: false, title: '',
    style: {}, dataset: {}, childNodes: [], scrollTop: 0, scrollHeight: 0,
    clientWidth: 600, clientHeight: 400, width: 600, height: 400,
    onclick: null, oninput: null,
    appendChild(c) { this.childNodes.push(c); return c; },
    removeChild(c) { return c; },
    get firstChild() { return this.childNodes[0] || null; },
    addEventListener() {}, focus() {}, blur() {},
    getContext: () => ctx,
    setTransform() { drawCalls++; }, clearRect() { drawCalls++; }, beginPath() { drawCalls++; },
    fill() { drawCalls++; }, stroke() { drawCalls++; }, fillRect() { drawCalls++; },
    moveTo() { drawCalls++; }, lineTo() { drawCalls++; }, closePath() { drawCalls++; },
    arc() { drawCalls++; }, fillText() { drawCalls++; }, strokeRect() { drawCalls++; },
    roundRect() { drawCalls++; },
    createRadialGradient: () => ({ addColorStop() {} }),
    measureText: () => ({ width: 40 }),
  });
  /* ⚠️ 只给**页面里真有的 id** 造元素 —— 真浏览器不会凭空造元素。
   *    这样"代码引用了别的页面的控件"就会在这里暴露成 null（而不是被桩掩盖）。*/
  for (const id of ids) els.set(id, mkEl(id));
  const DECLARED = new Set(ids);
  /* 🔴 必须把 HTML 里写死的 value 读进桩 —— 否则输入框是空串，
   *    页面拼出来的命令是残缺的（对账曾经只发出第一条 Q 就卡住，就是这个原因）。*/
  for (const tag of dash.match(/<input[^>]*>/g) || []) {
    const id = (tag.match(/id="([^"]+)"/) || [])[1];
    if (!id || !els.has(id)) continue;
    const v = (tag.match(/value="([^"]*)"/) || [])[1];
    if (v !== undefined) els.get(id).value = v;
  }
  let esInstance = null;
  const posts = [];
  const sandbox = {
    console,
    document: {
      getElementById: (id) => {
        if (els.has(id)) return els.get(id);
        if (DECLARED.has(id)) { els.set(id, mkEl(id)); return els.get(id); }
        return null;                       /* 真浏览器：没这个 id 就是 null */
      },
      querySelector: (s) => (String(s).includes('data-ver') ? { dataset: { ver: 'TEST' } } : mkEl('q')),
      querySelectorAll: () => [],
      createElement: (t) => mkEl('new-' + t),
      addEventListener() {}, activeElement: { tagName: 'BODY' },
    },
    devicePixelRatio: 1,
    performance: { now: () => Date.now() },
    setTimeout: () => 0, clearTimeout() {}, setInterval: () => 0, clearInterval() {},
    EventSource: class { constructor(u) { this.url = u; esInstance = this; } },
    fetch: (url, opt) => {
      if (String(url).includes('/cmd')) posts.push(String(opt && opt.body));
      return Promise.resolve({ json: async () => ({ ok: true, results: [] }), text: async () => 'TEST' });
    },
    addEventListener() {}, confirm: () => true,
    navigator: { sendBeacon() {} }, localStorage: { getItem: () => null, setItem() {} }, alert: () => {},
  };
  sandbox.window = sandbox; sandbox.globalThis = sandbox;
  const js = dash.match(/<script data-ver="[^"]*">([\s\S]*?)<\/script>/)[1];
  try {
    vm.createContext(sandbox);
    vm.runInContext(js, sandbox, { filename: 'index.html<script>' });
    check('仪表盘脚本加载无异常', true);
  } catch (e) {
    check('仪表盘脚本加载无异常', false, e.message);
  }
  try {
    esInstance.onmessage({ data: JSON.stringify({ t: 'car', connected: true, addr: 'x' }) });
    drawCalls = 0;
    esInstance.onmessage({ data: JSON.stringify({
      t: 'telem', ms: 1, vbat: 11.8, l: .3, r: .7, encl: 1456, encr: 728, key: 0, wifi: 'ON',
      spd: { tgt: [1000, 2000], act: [900, 1900], duty: [.3, .7] },
      trk: .1, bm: 0x18, lost: false, tof: 246, yaw: 3.2, auto: 'IDLE', distl: 100, distr: 120 }) });
    check('灌一条遥测：canvas 真的画了（drawPose 跑到了）', drawCalls > 10, `drawCalls=${drawCalls}`);
    check('  暂存 span 的值被更新（左轮 rpm = 60）',
          els.get('t_lrpm').textContent === '60', els.get('t_lrpm').textContent);
  } catch (e) {
    check('灌遥测不抛异常（这就是"俯视图空白"的根因）', false, e.message);
  }
}

  console.log(`\n=== 结果：${pass} 通过 / ${fail} 失败`);
  process.exit(fail ? 1 : 0);
})();

