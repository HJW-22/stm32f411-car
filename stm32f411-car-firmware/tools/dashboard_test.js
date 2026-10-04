#!/usr/bin/env node
/**
 * dashboard_test.js —— 仪表盘页（index.html）的自测
 *
 * 为什么单独一个文件：2026-10-04 页面拆成两页 ——
 *    index.html（仪表盘）：俯视图/遥测 · 闭环里程 · 对账 · 黑匣子 · 外设 · 命令台
 *    tune.html （调参台）：调参（4 标签） · 命令台/转速曲线（2 标签）
 * web_logic_test.js 主要验"调参/回读/对账"那一套 ⇒ 它以 **tune.html** 为准。
 * 这个文件负责验**仪表盘自己的东西**：卡片齐不齐、控件在不在、拆页有没有漏。
 *
 * 用法：node tools\dashboard_test.js     （全过退 0）
 */
'use strict';
const fs = require('fs');
const path = require('path');

const WEB = path.join(__dirname, 'web');
const dash = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8');
const tune = fs.readFileSync(path.join(WEB, 'tune.html'), 'utf8');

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

check('仪表盘有 6 张卡：俯视图/闭环/对账/黑匣子/外设/命令台',
      dCards.length === 6 &&
      ['俯视图', '闭环', '一键对账', '黑匣子', '外设', '命令台']
        .every(k => dCards.some(c => c.includes(k))),
      dCards.join(' | '));
check('调参台有 2 张卡：调参 + 命令台/曲线',
      tCards.length === 2 && tCards[0].includes('调参') && tCards[1].includes('命令台'),
      tCards.join(' | '));
check('调参台有 4+2 两组标签',
      ['data-ltab="spd"', 'data-ltab="trk"', 'data-ltab="turn"', 'data-ltab="wall"',
       'data-t2="log"', 'data-t2="curve"'].every(k => tune.includes(k)));

console.log('\n=== 2. 仪表盘该有的控件');
for (const id of ['pose', 'h_ver', 'btn_arm', 'btn_estop',
                  't_lrpm', 't_rrpm', 't_lspd', 't_enc', 't_duty', 't_tof', 't_yaw', 't_key',
                  't_spd', 't_trk', 't_auto', 't_imu', 't_odom',
                  'mps', 'btn_go', 'btn_z', 'odom_clr', 'odom_read', 'ack_close',
                  'btn_audit', 'audit_raw', 'bb_on', 'bb_off', 'bb_stat', 'bb_dump', 'sweep',
                  'led', 'led_hex', 'btn_led', 'free', 'btn_free', 'btn_clear', 'log']) {
  check(`  ${id}`, has(dash, id));
}

console.log('\n=== 3. 仪表盘**不该有**调参页的东西（拆页要干净）');
for (const [what, pat] of [
        ['调参卡片', '<h2>调参'], ['命令台/曲线双标签', 'data-t2="log"'],
        ['速度环参数输入框', 'id="skp"'], ['巡迹参数输入框', 'id="tkp"'],
        ['转向角输入框', 'id="ydeg"'], ['防撞阈值输入框', 'id="wmm"'],
        ['转速曲线 canvas', 'id="chart"'],
        ['调参标签页（属性）', 'data-ltab='], ['命令台/曲线标签（属性）', 'data-t2='],
        ['标签面板（属性）', 'data-lpanel=']]) {
  check(`  没有 ${what}`, !dash.includes(pat));
}

console.log('\n=== 4. 调参台该有的控件（含两套标签页）');
for (const id of ['skp', 'ski', 'skd',
                  'data-t2="log"', 'data-t2="curve"', 'data-p2="log"', 'data-p2="curve"',
                  'skp', 'ski', 'skd', 'apply_spd', 'read_spd', 'rb_spd', 'ack_spd',
                  'tkp', 'tkd', 'tbase', 'apply_trk', 'read_trk',
                  'ydeg', 'y_go', 'y_read', 'y_cal', 'y_zero',
                  'wmm', 'w_set', 'w_read', 'w_clr', 'acr', 'a_on', 'a_off',
                  'chart', 'chart_clr', 'free', 'btn_free', 'log']) {
  check(`  ${id}`, tune.includes(id));
}

console.log('\n=== 5. 两页互链 + 版本自检各自的文件');
check('仪表盘顶部有去调参台的链接', dash.includes('href="tune.html"'));
check('调参台顶部有回仪表盘的链接', tune.includes('href="index.html"'));
check('仪表盘 /ver 不带参数（默认 index.html）',
      dash.includes("fetch('/ver', {cache:'no-store'})"));
check('调参台 /ver 指定 tune.html',
      tune.includes("fetch('/ver?p=tune.html'"));
check('两页版本号一致（同一次改动一起涨）',
      (dash.match(/data-ver="([^"]+)"/) || [])[1] === (tune.match(/data-ver="([^"]+)"/) || [])[1],
      `${(dash.match(/data-ver="([^"]+)"/) || [])[1]} vs ${(tune.match(/data-ver="([^"]+)"/) || [])[1]}`);

console.log(`\n=== 结果：${pass} 通过 / ${fail} 失败`);
process.exit(fail ? 1 : 0);
