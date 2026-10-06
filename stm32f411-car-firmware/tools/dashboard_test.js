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
check('调参台有 4 张卡：调参 / 保护·避障·找回 / 转速曲线 / 命令台（2026-10-07 改名）',
      tCards.length === 4 && tCards[0].includes('调参') &&
      ['保护 / 避障 / 找回', '转速曲线', '命令台'].every(k => tCards.some(c => c.includes(k))),
      tCards.join(' | '));
/* 🔴 2026-10-07（用户："网页很挤，特别是防撞/避障，能不能写成跟调参一样的模式"
      + "D 脱线找回放到防撞/避障内，并且防撞/避障名字改一下"
      + "寻迹环的子页面高度超了，会有一个下拉，非常的丑"）：
   两张卡都是标签页；P4 搬到"保护/避障/找回"那张，并把"设一次就不动"的三项拆成"判据"页，
   "巡迹环"那一页因此不再需要滚动：
     调参卡        = 速度环 / 巡迹环 / 转向环
     保护避障卡    = 防撞 / 避障 / 绕行几何 / 脱线找回 / 判据 */
check('两张卡都是标签页（调参 3 · 保护/避障/找回 5）',
      ['data-ltab="spd"', 'data-ltab="trk"', 'data-ltab="turn"'].every(k => tune.includes(k)) &&
      ['data-ltab="wall"', 'data-ltab="avoid"', 'data-ltab="geo"',
       'data-ltab="p4"', 'data-ltab="judge"'].every(k => tune.includes(k)) &&
      !tune.includes('data-t2'));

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
  /* 🔴 2026-10-07（用户："闭环/里程这个子页面直接删除了，完全用不到，然后空出来刚好给
        黑匣子/扫参 · 一键对账使用"）⇒ 4 张卡变 3 张 */
  check('audit.html 有 3 张卡：一键对账 / 黑匣子·扫参 / 命令台（闭环·里程 已删）',
        aCards.length === 3 && aCards[0].includes('一键对账') &&
        ['黑匣子', '命令台'].every(k => aCards.some(c => c.includes(k))),
        aCards.join(' | '));
  check('黑匣子控件在 audit.html', ['id="bb_on"', 'id="bb_off"', 'id="bb_stat"',
        'id="bb_dump"', 'id="sweep"'].every(k => audit.includes(k)));
  check('闭环/里程 控件已从 audit.html 删除（命令仍可在命令台发：V / Z / O M / O P）',
        ['id="mps"', 'id="btn_go"', 'id="btn_z"', 'id="odom_clr"', 'id="odom_read"',
         'id="ack_close"'].every(k => !audit.includes(k)));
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
  /* 🔴 2026-10-07：每个环多了一个"应用附加参数"按钮（把 M F/I/R、M L/S/X/Y、M C/T/O/P
     这些**本来就能改、只是页面没接出来**的参数搬上来）⇒ 放宽距离限制，顺序不变 */
  check('三个环的按钮数量与顺序一致（应用 → 应用附加 → 回读 → 启动 → 停止）',
        /id="apply_spd"[\s\S]{0,600}id="read_spd"/.test(tune) &&
        /id="apply_trk"[\s\S]{0,900}id="read_trk"[\s\S]{0,300}id="track_on"[\s\S]{0,300}id="track_off"/.test(tune) &&
        /id="y_go"[\s\S]{0,300}id="y_read"/.test(tune));
  check('防撞/避障/找回 是独立卡片（改名后仍有自己的 h2 与回执行）',
        tune.includes('<h2>保护 / 避障 / 找回') && tune.includes('id="ack_wall"'));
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

console.log('\n=== 4d. 三页的遥测落脚点（共用 JS 写哪儿）+ id 不许重复');
{
  /* 🔴 这个坑踩了三次：每次重建 <main> 都会把挂在卡片外的 span 丢掉，
     然后 web_logic_test 就报 "Cannot read properties of undefined (reading 'textContent')"。
     ⚠️ 2026-10-06 又踩一次（用户报"这些遥测页面不显示"）：仪表盘曾把 t_lrpm…t_key
        写成**两份**（卡片头一批隐藏 span + .ledger 里一批可见格子，同一个 id）——
        真浏览器 getElementById 只返回**第一个** ⇒ 值全写进隐藏的那批，看得见的格子
        永远停在占位 `—`。所以这里第一条规则就是 **id 必须唯一**。*/
  /* ⚠️ 只数**HTML 元素**上的 id：
       · 注释里的说明文字（`写成 <h1 id="h_ver"> 的 title`）不算；
       · `<style>` 里的 `#h_ver{…}` 不算；
       · `data-ver="…"` **不算** —— `\bid=` 里的 `\b` 会匹配 `data-ver` 的连字符后面，
         必须用负向后顾 `(?<![-\w])` 把它挡掉（我第一版就是这么误报的）。*/
  const idsOf = (h) => [...h.replace(/<style[\s\S]*?<\/style>/gi, '')
    .replace(/<!--[\s\S]*?-->/g, '').matchAll(/<[a-zA-Z][^>]*?(?<![-\w])id="([^"]+)"/g)].map(m => m[1]);
  for (const [name, h] of [['仪表盘', dash], ['调参台', tune], ['对账页', audit]]) {
    const ids = idsOf(h);
    const dup = [...new Set(ids.filter((x, i) => ids.indexOf(x) !== i))];
    check(`${name}：id 不重复（重复会让 getElementById 只认第一个）`, dup.length === 0, dup.join(','));
  }
  const NEED = ['t_lrpm', 't_rrpm', 't_lspd', 't_enc', 't_duty', 't_tof', 't_yaw',
                't_key', 't_spd', 't_trk', 't_auto', 't_imu', 't_odom'];
  for (const [name, h] of [['仪表盘', dash], ['调参台', tune], ['对账页', audit]]) {
    const miss = NEED.filter(i => !h.includes(`id="${i}"`));
    check(`${name}：13 个遥测落脚点齐全`, miss.length === 0, miss.join(','));
  }
  /* 仪表盘那 8 个必须长在 .ledger 的格子里（可见），不能再有一份隐藏的 */
  for (const i of ['t_lrpm', 't_rrpm', 't_lspd', 't_enc', 't_duty', 't_tof', 't_yaw', 't_key']) {
    check(`  仪表盘：${i} 在 .ledger 里（可见格子）`,
          new RegExp(`<span id="${i}">`).test(dash.slice(dash.indexOf('class="ledger"'))));
  }
  check('  仪表盘：没有 hidden 的 t_lrpm（那份重复的已删）',
        !/<span id="t_lrpm"[^>]*display:none/.test(dash));
}

console.log('\n=== 4f. 表头三页一致（用户：桥接/遥测药丸去掉 · 车地址与页面版本改悬停 · 锁按钮不写"点此…"）');
{
  /* 🔴 用户 2026-10-06 的要求：
       · 桥接小卡片、遥测小卡片 **直接去掉**
       · 页面版本 **并进"小车控制台"标题**，鼠标悬停才显示
       · 车那一格**只写"已连接/未连接"**，`192.168.6.50:64134` 改成悬停
       · 锁按钮后面那截"点此解锁 / 点此上锁"去掉
       · **三页表头必须一致**（以前电池只在仪表盘上有，三页各不相同）*/
  const bar = (h) => (h.match(/<header>[\s\S]*?<\/header>/) || [''])[0].replace(/<!--[\s\S]*?-->/g, '');
  const full = { 仪表盘: dash, 调参台: tune, 对账页: audit };
  const bars = { 仪表盘: bar(dash), 调参台: bar(tune), 对账页: bar(audit) };
  for (const [name, h] of Object.entries(bars)) {
    const page = full[name];
    check(`${name}：没有"桥接"药丸`, !has(h, 'dot_web') && !/>\s*桥接\s*</.test(h));
    check(`${name}：没有"遥测 x s 前"药丸`, !has(h, 'h_age'));
    check(`${name}：没有独立的"页面 —"药丸`, !/<span class="pill" id="h_ver"/.test(h));
    check(`${name}：标题就是版本载体（h1#h_ver = 小车控制台）`,
          /<h1 id="h_ver"[^>]*>小车控制台<\/h1>/.test(h));
    check(`${name}：电池图标 + 百分数在表头`,
          ['bat_pill', 'bat_icon', 'bat_fill', 'bat_pct'].every(i => has(h, i)));
    check(`${name}：车那一格只写状态，地址留给悬停（没把地址拼进 textContent）`,
          has(h, 'car_txt') && /function showCarStatus\(\)/.test(page) &&
          /textContent = carUp \? '连接中\.\.'/.test(page));
    check(`${name}：页面版本写在标题的 title 上`,
          /const el = \$\('h_ver'\)[\s\S]{0,200}el\.title = /.test(page));
    check(`${name}：锁按钮只有"锁定/解锁"（没有"已…"、没有"点此…"）`,
          !h.includes('点此解锁') && !h.includes('点此上锁') &&
          !/id="btn_arm"[^>]*>🔒 已锁定/.test(h));
    check(`${name}：急停按钮 = "⛔ 急停"（不带 X、不带 big 类）`,
          /<button id="btn_estop" class="d">⛔ 急停<\/button>/.test(h));
    /* 用户 2026-10-06："锁定改成急停的大小"（基准是急停原来的 15px/10×18） */
    check(`${name}：表头按钮等宽等高（.hero > button 一套尺寸）`,
          /\.hero > button\{height:39px;min-width:112px;padding:0 18px;font-size:15px/.test(page));
  }
  /* 表头形状一致：把"导航链接"整段抹掉（各页的指向与文字本来就不同）+ 注释 + 空白，
     剩下的部分（车那一格 · 电池 · 锁 · 急停）三页必须逐字相同
     ⇒ 以后改一页必须三页一起改（用户："不同的网页上面的栏要对应"）。*/
  const shape = (h) => h.replace(/<!--[\s\S]*?-->/g, '')
    .replace(/<a class="navlink"[\s\S]*?<\/a>/g, '<a></a>')
    .replace(/\s+/g, ' ').trim();
  const shapes = Object.values(bars).map(shape);
  check('三页表头形状完全一致（除导航链接）',
        new Set(shapes).size === 1,
        Object.entries(bars).map(([k]) => k + ':' + shape(bars[k]).length).join(' '));
  if (new Set(shapes).size !== 1) console.log('    ' + shapes[0] + '\n    ' + shapes[1]);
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
/* 🔴 2026-10-07（用户："俯视图的下面的小卡片直接去掉即可，就是已经在右侧实现的那个小卡片"）：
   画布底部那排"状态药丸"（速度环/巡线/避障/IMU/里程）删掉了 —— 它们已经在右侧读数格子里。*/
check('画布上不再重复画"状态药丸"（那 5 项只在右侧格子里）',
      !dash.includes('const cw2 = keyW') && !dash.includes("['速度环', 't_spd']"));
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
check('对账卡最高（flex 1.5；闭环那张删掉后只剩两张卡分整列高度）',
      audit.includes('style="flex:1.5 1 0"') && !audit.includes('style="flex:0.8 1 0"'));
check('页面1 不再有通栏按钮（用户："不要站 2 列 1 行，缺一格没关系"）',
      !dash.includes('class="full"'));
check('导航里那一页改叫"调试台"（不再叫"一键对账"）',
      dash.includes('🔧 调试台 →') && tune.includes('🔧 调试台 →') && !dash.includes('📋 一键对账 →'));
check('对账结果 / 黑匣子倾倒：占剩余高度 + 内部滚动（展开不顶走下面的卡）',
      audit.includes('#audit_box{flex:1 1 auto;min-height:0;overflow:auto')
      && audit.includes('#tuneresult{flex:1 1 auto'));
/* 🔴 2026-10-07：仪表盘那张卡的按钮组加了 max-height（铺满 900px 会拉开一大截），
   所以这里改成"规则前缀存在即可"，不再要求整行完全一致。 */
check('按钮组在卡片里均匀铺开（用户："按键都聚集在上面"）',
      [dash, tune, audit].every(h => /\.col > \.card > \.btnrow\{flex:1 1 auto;min-height:0;overflow:auto;align-content:space-evenly/.test(h)));
check('外设按钮统一 2 列网格（以后加按钮只多一行，不溢出）',
      dash.includes('.btnrow{display:grid;grid-template-columns:repeat(2,minmax(0,1fr))')
      && !dash.includes('auto-fill,minmax(118px'));
/* 🔴 2026-10-07（用户："设置灯颜色按钮和选取 rgb 颜色各占一个格子，能否融合"）：
   色块 + 色号 + "设置灯颜色"挤进**同一格** ⇒ ledrow 现在带 title 属性，检查放宽。*/
check('灯光格把"选颜色 + 设颜色"合成一格（不再各占一格），也不通栏突出',
      /<div class="ledrow"[^>]*>/.test(dash) && dash.includes('id="led_hex"') &&
      dash.includes('id="btn_led"') && !dash.includes('class="ledrow full"'));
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
   *    这样"代码引用了别的页面的控件"就会在这里暴露成 null（而不是被桩掩盖）。
   * 🔴 2026-10-06：同一个 id 出现多次时**只留第一个**（真浏览器 getElementById 就这样）。
   *    以前这里是 `els.set(id, …)` 逐个覆盖 ⇒ 重复 id 被悄悄合成一个，
   *    "值写进了隐藏的那份、看得见的格子没更新"这种 bug 在这套桩里**永远看不出来**。*/
  for (const id of ids) if (!els.has(id)) els.set(id, mkEl(id));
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
  let titleAfterVer = { v: null, t: null };
  try {
    esInstance.onmessage({ data: JSON.stringify({ t: 'car', connected: true, addr: '192.168.6.50:64134' }) });
    drawCalls = 0;
    esInstance.onmessage({ data: JSON.stringify({
      t: 'telem', ms: 1, vbat: 11.8, l: .3, r: .7, encl: 1456, encr: 728, key: 0, wifi: 'ON',
      spd: { tgt: [1000, 2000], act: [900, 1900], duty: [.3, .7] },
      trk: .1, bm: 0x18, lost: false, tof: 246, yaw: 3.2, auto: 'IDLE', distl: 100, distr: 120 }) });
    check('灌一条遥测：canvas 真的画了（drawPose 跑到了）', drawCalls > 10, `drawCalls=${drawCalls}`);
    check('  暂存 span 的值被更新（左轮 rpm = 60）',
          els.get('t_lrpm').textContent === '60', els.get('t_lrpm').textContent);
    /* 表头三条（用户 2026-10-06）：车只写"已连接"、地址藏悬停；电池百分比 + 悬停电压 */
    check('  车那一格文字只有"连接中.."（地址不在文字里）',
          els.get('car_txt').textContent === '连接中..', els.get('car_txt').textContent);
    check('  车地址在悬停里（192.168.6.50:64134）',
          els.get('car_txt').title === '192.168.6.50:64134', els.get('car_txt').title);
    check('  电池 11.80 V ⇒ 73% + 悬停电压',
          els.get('bat_pct').textContent === '73%' &&
          els.get('bat_pill').title === 'VBAT = 11.80 V',
          els.get('bat_pct').textContent + ' / ' + els.get('bat_pill').title);
    check('  电池图标填充 = 百分比',
          els.get('bat_fill').style.width === '73.3%', els.get('bat_fill').style.width);
    esInstance.onmessage({ data: JSON.stringify({ t: 'telem', ms: 2, vbat: 9.9, l: 0, r: 0, encl: 0, encr: 0,
      key: 0, wifi: 'ON', tof: 200, bm: 0, distl: 0, distr: 0 }) });
    check('  9.90 V ⇒ 10% 且红', els.get('bat_pct').textContent === '10%' &&
          els.get('bat_icon').style.color === 'var(--err)', els.get('bat_pct').textContent);
    esInstance.onmessage({ data: JSON.stringify({ t: 'car', connected: false }) });
    check('  车掉线 ⇒ 车文字回未连接 + 电池回落 --% 灰',
          els.get('car_txt').textContent === '小车未连接' &&
          els.get('bat_pct').textContent === '--%' &&
          els.get('bat_icon').style.color === 'var(--dim)', els.get('bat_pct').textContent);
    /* 🔴 2026-10-06：这一条就是用户报的"遥测页面不显示"（左轮/右轮/速度/编码器/占空比/TOF/航向/按键
       全是占位 `—`）。根因：这 8 个 id 在页面里**写了两份**（卡片头一批隐藏 transport + .ledger
       里一批可见格子），真浏览器 getElementById 只认第一个 ⇒ 值全进隐藏那份。
       现在桩也按"只认第一个"来，所以"写进了哪个元素"这里能直接断言。
       ⚠️ `t_tof` 存进来的是**数字**（桥接 TELEM_RE 解析成 int），真 DOM 会自己转字符串，
          这套桩不会 ⇒ 判据用 String() 包一层。*/
    check('  遥测写进了 .ledger 的可见格子（左轮 rpm / TOF / 编码器不是占位 —）',
          els.get('t_lrpm').textContent === '0' &&
          String(els.get('t_tof').textContent) === '200' &&
          els.get('t_enc').textContent === '+0 / +0',
          `${els.get('t_lrpm').textContent} / ${els.get('t_tof').textContent} / ${els.get('t_enc').textContent}`);
    /* 页面版本挂在标题上（悬停才显示）。⚠️ 两个坑：
       ① verLoop() 是 async ⇒ 先 await fetch('/ver')，这里必须让出一次微任务队列；
       ② `$('h_ver')` 在 verLoop 里拿到的**不是** HTML 里那个 h1，而是哑对象 —— `_HTML_IDS`
          是在**脚本执行时**抓的，此时还没解析到 header ⇒ 它不在集合里。
          所以判据只能看"标题的文字没被改掉 + title 写上了"（真浏览器里写的确实是 h1）。*/
    await new Promise(r => setImmediate(r));
    titleAfterVer = { v: els.get('h_ver').title, t: els.get('h_ver').textContent };
  } catch (e) {
    check('灌遥测不抛异常（这就是"俯视图空白"的根因）', false, e.message);
  }
  check('  页面版本写在标题 title（不再是表头一块状态）',
        titleAfterVer.v === '小车控制台 · 页面版本 TEST' && titleAfterVer.t === '',
        JSON.stringify(titleAfterVer));
  /* h1 上的静态 title 只作占位（见 HTML），verLoop 拿到 /ver 后会写"页面版本 …" */
  check('  静态 h1 的 title 只是占位（"页面版本"）',
        /<h1 id="h_ver" title="页面版本">/.test(dash));
}

console.log('\n=== 6b. 另两页也必须有同一套电池显示（以前电池只在仪表盘有 ⇒ 三页各不相同）');
/* 复用上面那套桩，把 tune.html / audit.html 的脚本也真跑一遍 —— "静态看着像"不算数。*/
for (const [name, html] of [['调参台', tune], ['对账页', audit]]) {
  const ids = [...html.matchAll(/id="([^"]+)"/g)].map(m => m[1]);
  const els = new Map();
  let es = null;
  const ctx = new Proxy({}, { get: (t, k) => k === 'createRadialGradient'
      ? () => ({ addColorStop() {} }) : (k === 'measureText' ? () => ({ width: 40 }) : () => {}),
    set: () => true });
  const mkEl = (id) => ({ id, textContent: '', innerHTML: '', className: '', value: '', title: '',
    style: {}, dataset: {}, childNodes: [], scrollTop: 0, scrollHeight: 0,
    clientWidth: 600, clientHeight: 400, width: 600, height: 400,
    onclick: null, oninput: null, appendChild(c) { this.childNodes.push(c); return c; },
    removeChild(c) { return c; }, get firstChild() { return this.childNodes[0] || null; },
    addEventListener() {}, focus() {}, blur() {}, getContext: () => ctx,
    setTransform() {}, clearRect() {}, beginPath() {}, fill() {}, stroke() {}, fillRect() {},
    moveTo() {}, lineTo() {}, closePath() {}, arc() {}, fillText() {}, strokeRect() {}, roundRect() {},
    createRadialGradient: () => ({ addColorStop() {} }), measureText: () => ({ width: 40 }) });
  for (const id of ids) if (!els.has(id)) els.set(id, mkEl(id));   /* 同 id 只留第一个（同真浏览器） */
  const DECL = new Set(ids);
  const sb = {
    console, devicePixelRatio: 1, performance: { now: () => Date.now() },
    document: {
      getElementById: (id) => els.has(id) ? els.get(id) : (DECL.has(id) ? (els.set(id, mkEl(id)), els.get(id)) : null),
      querySelector: (s) => String(s).includes('data-ver') ? { dataset: { ver: 'TEST' } } : mkEl('q'),
      querySelectorAll: () => [], createElement: (t) => mkEl('new-' + t),
      addEventListener() {}, activeElement: { tagName: 'BODY' },
    },
    setTimeout: () => 0, clearTimeout() {}, setInterval: () => 0, clearInterval() {},
    EventSource: class { constructor(u) { this.url = u; es = this; } },
    fetch: (u, opt) => Promise.resolve({ json: async () => ({ ok: true, results: [] }), text: async () => 'TEST' }),
    addEventListener() {}, confirm: () => true, alert: () => {},
    navigator: { sendBeacon() {} }, localStorage: { getItem: () => null, setItem() {} },
  };
  sb.window = sb; sb.globalThis = sb;
  try {
    vm.createContext(sb);
    vm.runInContext(html.match(/<script data-ver="[^"]*">([\s\S]*?)<\/script>/)[1], sb, { filename: name });
    es.onmessage({ data: JSON.stringify({ t: 'car', connected: true, addr: '192.168.6.50:64134' }) });
    es.onmessage({ data: JSON.stringify({ t: 'telem', ms: 1, vbat: 11.8, l: 0, r: 0, encl: 0, encr: 0,
      key: 0, wifi: 'ON', tof: 200, bm: 0, distl: 0, distr: 0 }) });
    check(`${name}：电池 11.80 V ⇒ 73% + 悬停电压 + 填充`,
          els.get('bat_pct').textContent === '73%' &&
          els.get('bat_pill').title === 'VBAT = 11.80 V' &&
          els.get('bat_fill').style.width === '73.3%',
          els.get('bat_pct').textContent);
    check(`${name}：车文字只有"连接中.."，地址在悬停`,
          els.get('car_txt').textContent === '连接中..' &&
          els.get('car_txt').title === '192.168.6.50:64134', els.get('car_txt').textContent);
    es.onmessage({ data: JSON.stringify({ t: 'car', connected: false }) });
    check(`${name}：掉线 ⇒ 电池回落 --% 灰`,
          els.get('bat_pct').textContent === '--%' &&
          els.get('bat_icon').style.color === 'var(--dim)', els.get('bat_pct').textContent);
  } catch (e) {
    check(`${name}：脚本跑得起来并能更新表头`, false, e.message);
  }
}

  console.log(`\n=== 结果：${pass} 通过 / ${fail} 失败`);
  process.exit(fail ? 1 : 0);
})();

