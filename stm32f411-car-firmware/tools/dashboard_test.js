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
  check('另两页导航都有调试台入口',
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
check('.posebody 把 canvas 和读数并排（读数在图**右侧**）',
      dash.includes('<div class="posebody">') &&
      dash.indexOf('<div class="posebody">') < dash.indexOf('<canvas id="pose"') &&
      dash.indexOf('class="ledger"') > dash.indexOf('<canvas id="pose"'));
check('.ledger 是 2 列网格（窄屏堆叠到图下面，4 / 2 列）',
      dash.includes('.ledger{display:grid;grid-template-columns:repeat(2,minmax(0,1fr))') &&
      dash.includes('.posebody{grid-template-columns:1fr}'));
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

// ================================================================ 5b. 结构健康（栈式嵌套）
/* 🔴 教训：标签**数量相等 ≠ 嵌套正确**。audit.html 里"一键对账"卡少写了一个
   </div> + </section>，于是把后面两张卡吞进它肚子里 —— 数量检查照样全绿，
   浏览器里却是"一张大卡套着两张卡"（用户："没实现我的要求"）。
   ⇒ 这里做栈式解析：剥掉注释 / `<script>` / `<style>`（里面的 JS 有 `a<b`），
     跳过 void 元素，任何错配都算失败。*/
const VOID_TAGS = new Set(['input', 'br', 'img', 'meta', 'link', 'hr', 'source', 'col']);
function nestingErrors(html){
  const t = html.replace(/<!--[\s\S]*?-->/g, '')
    .replace(/<script\b[\s\S]*?<\/script>/gi, '<script></script>')
    .replace(/<style\b[\s\S]*?<\/style>/gi, '<style></style>');
  const stack = [], errs = [];
  for (const m of t.matchAll(/<(\/?)([a-zA-Z][\w]*)\b[^>]*?(\/?)>/g)) {
    const tag = m[2].toLowerCase();
    if (VOID_TAGS.has(tag) || m[3]) continue;
    if (!m[1]) { stack.push(tag); continue; }
    if (!stack.length) errs.push(`多余的 </${tag}>`);
    else if (stack[stack.length - 1] !== tag) {
      errs.push(`</${tag}> 对不上（当前开着 <${stack[stack.length - 1]}>）`); stack.pop();
    } else stack.pop();
  }
  if (stack.length) errs.push(`这些没闭合：${stack.join(',')}`);
  return errs;
}

console.log('\n=== 5b. 结构健康（栈式嵌套 / 每页 2 列 / 铺满一屏）');
for (const [name, html] of [['仪表盘', dash], ['调参台', tune], ['对账页', audit]]) {
  const errs = nestingErrors(html);
  check(`${name}：标签嵌套正确`, errs.length === 0, errs.join('; '));
  const ncol = (html.match(/class="col"/g) || []).length;
  check(`${name}：正好 2 列（.col）`, ncol === 2, `${ncol} 列`);
  check(`${name}：命令台在列里（不是 <main> 下的散块）`,
        /class="col"[^>]*>[\s\S]*card console/.test(html));
}
check('三页都有"铺满一屏"机制（main 吃掉剩余高度 + 列里卡片等分长高）',
      [dash, tune, audit].every(h => h.includes('grid-template-rows:minmax(0,1fr)')
        && h.includes('.col > .card{flex:1 1 0;min-height:0') && h.includes('flex:1 1 auto;min-height:0')));

console.log('\n=== 5c. 高度稳定（切标签 / 对账展开都不许把别的卡顶走）');
/* 用户原话："点巡迹环会把防撞/避障挤下去""对账完会展开，也会把闭环/里程、黑匣子/扫参挤下去" */
check('卡片高度 = 列高的等分（flex:1 1 0 + min-height:0，与内容多少无关）',
      [dash, tune, audit].every(h => h.includes('.col > .card{flex:1 1 0;min-height:0;margin-bottom:0;display:flex;flex-direction:column')));
check('调参面板只占剩余空间并**内部滚动**（切环不改变卡片高度）',
      tune.includes('.panel.active{display:flex;flex-direction:column;flex:1 1 0;min-height:0;overflow:auto}'));
check('调参的回执行贴卡片底（用户："跟其它一样放底侧"）',
      tune.includes('.panel.active > .ack{margin-top:auto}'));
check('闭环/里程 的 5 个控件排成 2 列网格（不再挤在两行 row 里）',
      audit.includes('<div class="btnrow" style="margin-top:8px">') &&
      ['mps', 'btn_go', 'btn_z', 'odom_clr', 'odom_read'].every(i => audit.includes(`id="${i}"`)) &&
      audit.includes('<div class="ledrow" title="闭环目标速度'));
check('对账卡比另两张高（flex 1.5 : 1 : 0.8）',
      audit.includes('style="flex:1.5 1 0"') && audit.includes('style="flex:0.8 1 0"'));
check('页面1 不再有通栏按钮（用户："不要站 2 列 1 行，缺一格没关系"）',
      !dash.includes('class="full"'));
check('导航里那一页改叫"调试台"（不再叫"一键对账"）',
      dash.includes('🔧 调试台 →') && tune.includes('🔧 调试台 →') && !dash.includes('📋 一键对账 →'));
check('对账结果 / 黑匣子倾倒：占剩余高度 + 内部滚动（展开不顶走下面的卡）',
      audit.includes('#audit_box{flex:1 1 auto;min-height:0;overflow:auto')
      && audit.includes('#tuneresult{flex:1 1 auto'));
check('按钮组在卡片里均匀铺开（用户："按键都聚集在上面"）',
      [dash, tune, audit].every(h => h.includes('.col > .card > .btnrow{flex:1 1 auto;min-height:0;overflow:auto;align-content:space-evenly}')));
check('外设按钮统一 2 列网格（以后加按钮只多一行，不溢出）',
      dash.includes('.btnrow{display:grid;grid-template-columns:repeat(2,minmax(0,1fr))')
      && !dash.includes('auto-fill,minmax(118px'));
check('灯光行只占一格（色块 + 色号），不再通栏突出',
      dash.includes('<div class="ledrow">') && !dash.includes('class="ledrow full"'));
check('对账用 pv() 取值（跨页/缺失都有兜底 ⇒ 不会再发 "G K undefined undefined"）',
      audit.includes("pv('tkp')") && !audit.includes("G K ${$('tkp').value}"));
check('调参台的输入会存 localStorage（对账页据此对照"你填的值"）',
      tune.includes("LS.setItem('car_' + id"));
check('.card.view 是 flex 列 + canvas flex:1 1 0（否则高度被内在 300×N 比例拉疯）',
      [dash, tune].every(h => h.includes('.card.view{display:flex')
        && h.includes('.card.view > canvas{flex:1 1 0')));
check('canvas 带 width 属性（没 width 时内在尺寸是 300×N —— 俯视图曾被拉成 1666px）',
      /<canvas id="pose" width="\d+"/.test(dash) && /<canvas id="chart" width="\d+"/.test(tune));
check('日志区吃掉命令台剩余高度（#log flex:1 + .card.console 是 flex 列）',
      dash.includes('#log{flex:1 1 0') && dash.includes('.card.console{display:flex'));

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

