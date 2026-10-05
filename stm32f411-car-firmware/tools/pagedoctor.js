#!/usr/bin/env node
/* pagedoctor.js —— 网页"死引用 / 哑兜底"体检（2026-10-05 新增）
 *
 * 为什么需要它：
 *   2026-10-05 的审计抓到 `setArmed()` 里调 `estop('已上锁')` —— 而**页面上根本没有
 *   `estop` 这个函数**，全库也没有定义。**但页面不报错**：`$()` 的哑对象兜底
 *   （见 index.html 的 `_stub()`）对任何名字都返回一个空函数 ⇒ 这个调用变成**静默 no-op**。
 *   ⇒ 真正的危害是"**点了上锁，车其实没收到 X**"，而不是崩溃。这种"安静的失效"
 *     正是测试最容易漏掉的（`proto_check.py` 查不到，浏览器也不报）。
 *
 * 它做四件事（全是静态分析，不开浏览器）：
 *   ① 语法检查：把每页的 <script> 解析一遍，语法错立刻报。
 *   ② 裸函数调用必须有定义（**本仓库唯一会真炸的一类** —— 对象兜底救不了裸调用）。
 *   ③ 危险命令拦截表是否还在引用**已经不危险**的命令（过期警告 = 让人不敢用安全命令）。
 *   ④ `$('id')` 引用统计：区分为"本页有真控件"与"靠哑对象兜底"（兜底是**有意设计**，
 *      只做提示，不算失败）。
 *
 * 用法： node tools/pagedoctor.js          （0 = 干净；1 = 有问题）
 */
'use strict';
const fs = require('fs');
const path = require('path');

const WEB = path.join(__dirname, 'web');
const PAGES = ['index.html', 'tune.html', 'audit.html'];

/* JS 内建 + 浏览器 API + 关键字（不算"未定义函数"） */
const BUILTIN = new Set([
  'Object', 'Array', 'String', 'Number', 'Boolean', 'Math', 'JSON', 'Date', 'RegExp', 'Error',
  'Promise', 'Map', 'Set', 'WeakMap', 'Symbol', 'BigInt', 'Proxy', 'Reflect', 'Function',
  'parseInt', 'parseFloat', 'isNaN', 'isFinite', 'encodeURIComponent', 'decodeURIComponent',
  'setTimeout', 'clearTimeout', 'setInterval', 'clearInterval', 'requestAnimationFrame',
  'cancelAnimationFrame', 'fetch', 'alert', 'confirm', 'prompt', 'queueMicrotask',
  'console', 'window', 'document', 'navigator', 'location', 'localStorage', 'sessionStorage',
  'EventSource', 'WebSocket', 'URL', 'URLSearchParams', 'Blob', 'File', 'FileReader',
  'TextDecoder', 'TextEncoder', 'AbortController', 'structuredClone', 'getComputedStyle',
  'Float32Array', 'Uint8Array', 'Int32Array', 'ArrayBuffer', 'DataView',
  'if', 'for', 'while', 'switch', 'catch', 'return', 'typeof', 'function', 'new', 'do', 'else',
  'try', 'finally', 'delete', 'void', 'in', 'of', 'case', 'break', 'continue', 'throw', 'yield',
  'async', 'await', 'get', 'set', 'static', 'class', 'extends', 'super', 'this', 'null',
  'undefined', 'true', 'false', 'import', 'export', 'default', 'let', 'const', 'var',
]);

/* 已过期的"危险命令"警告（2026-10-04 起，无参一律是纯查询；F P 分支已删） */
const STALE_DANGER = [
  [/F\s*\\s\+P/, 'F P（PWM 频率切换）—— 该分支已删除'],
  [/A\s*\\s\+W/, 'A W 无参 —— 现在是纯查询，不会关防撞'],
  [/G\s*\\s\+K/, 'G K 无参 —— 现在是纯查询，不会清零 kp/kd'],
  [/G\s*\\s\+S/, 'G S 无参 —— 现在是纯查询'],
  [/A\s*\\s\+[PST]/, 'A P/S/T 无参 —— 现在是纯查询'],
];

let failed = 0;
const fail = (m) => { failed++; console.log('  [!!] ' + m); };
const pass = (m) => console.log('  [OK] ' + m);
const note = (m) => console.log('  [--] ' + m);

function scripts(html) {
  const out = [];
  const re = /<script(?![^>]*\bsrc=)(?![^>]*application\/json)[^>]*>([\s\S]*?)<\/script>/gi;
  let m;
  while ((m = re.exec(html)) !== null) out.push(m[1]);
  return out;
}

function htmlIds(html) {
  const ids = new Set();
  const re = /\bid\s*=\s*["']([^"']+)["']/gi;
  let m;
  while ((m = re.exec(html)) !== null) ids.add(m[1]);
  return ids;
}

/* 剥注释 + 字符串内容（避免把注释/文本里的名字当引用）。保留 `$('id')` 里的 id 由调用方另查原始串。 */
function strip(js) {
  return js
    .replace(/\/\*[\s\S]*?\*\//g, ' ')
    .replace(/(^|[^:])\/\/[^\n]*/g, '$1 ')
    .replace(/'(?:\\.|[^'\\])*'/g, "''")
    .replace(/"(?:\\.|[^"\\])*"/g, '""')
    .replace(/`(?:\\.|[^`\\])*`/g, '``');
}

function definedNames(js) {
  const s = strip(js);
  const names = new Set(['$']);         /* 页面自己的选择器简写 */
  let m;
  const pats = [
    /\bfunction\s+([A-Za-z_$][\w$]*)/g,
    /\b(?:const|let|var)\s+([A-Za-z_$][\w$]*)/g,
    /\b(?:const|let|var)\s*\{([^}]*)\}/g,
    /\b(?:const|let|var)\s*\[([^\]]*)\]/g,
    /\bfunction\s*[A-Za-z_$\w]*\s*\(([^)]*)\)/g,
    /([A-Za-z_$][\w$]*)\s*:\s*(?:function|\()/g,
    /* 箭头函数的参数：`(a, b) => …` 与 `x => …`（含 `(text, font, base, min) =>` 这种用法） */
    /\(([^()]*)\)\s*=>/g,
    /(?<![.\w$])([A-Za-z_$][\w$]*)\s*=>/g,
  ];
  for (const re of pats) {
    re.lastIndex = 0;
    while ((m = re.exec(s)) !== null) {
      for (const raw of m[1].split(',')) {
        const n = raw.trim().split(/[\s:=]/)[0].replace(/^\.\.\./, '');
        if (/^[A-Za-z_$][\w$]*$/.test(n)) names.add(n);
      }
    }
  }
  return names;
}

const IDREF = /\$\(\s*['"]([^'"]+)['"]\s*\)|getElementById\(\s*['"]([^'"]+)['"]\s*\)/g;
const CALL = /(?<![.\w$])([A-Za-z_$][\w$]*)\s*\(/g;

for (const page of PAGES) {
  const p = path.join(WEB, page);
  console.log('\n=== ' + page + ' ===');
  const html = fs.readFileSync(p, 'utf8');
  const ids = htmlIds(html);
  const blocks = scripts(html);
  if (!blocks.length) { fail('没找到 <script> 块'); continue; }

  const js = blocks.join('\n;\n');
  const clean = strip(js);

  /* ① 语法 */
  try {
    new Function(js);                      /* eslint-disable-line no-new-func */
    pass('JS 语法通过（' + js.split('\n').length + ' 行）');
  } catch (e) {
    fail('JS 语法错：' + e.message);
    continue;
  }

  /* ② 裸函数调用必须有定义 —— 这是唯一会真炸的一类（$ 的哑对象救不了裸调用）。
        判据：紧邻 '(' 的名字前面不是 `.` / `?.` / `new`。 */
  const defs = definedNames(js);
  const badCalls = new Set();
  CALL.lastIndex = 0;
  let m;
  while ((m = CALL.exec(clean)) !== null) {
    const n = m[1];
    if (BUILTIN.has(n) || defs.has(n)) continue;
    const before = clean.slice(0, m.index).replace(/\s+$/, '');
    if (before.slice(-1) === '.' || before.slice(-1) === '?') continue;
    if (/\bnew$/.test(before)) continue;
    /* 对象字面量的简写方法（`{ add() {}, remove() {} }`）是**定义**不是调用 ——
       判据：这一对括号**里面是空的**，而且紧跟一个 `{`（函数体）。
       普通调用要么括号里有参数，要么后面不接 `{`。 */
    const open = clean.indexOf('(', m.index + n.length);
    const close = clean.indexOf(')', open + 1);
    if (close === open + 1 && /^\s*\{/.test(clean.slice(close + 1, close + 8))) continue;
    badCalls.add(n);
    if (process.env.PAGEDOCTOR_DEBUG) {
      console.log('      [debug] ' + n + ' ← …' +
        JSON.stringify(clean.slice(Math.max(0, m.index - 70), m.index + 12)));
    }
  }
  if (badCalls.size) fail('裸调用了本页没有定义的函数（点下去静默失效）：' + [...badCalls].join(' / '));
  else pass('所有裸函数调用都有定义（本页定义 ' + defs.size + ' 个名字）');

  /* ③ 过期的危险命令警告 */
  const stale = [];
  for (const [re, why] of STALE_DANGER) {
    if (re.test(clean)) stale.push(why);
  }
  if (stale.length) fail('危险命令拦截表里还有过期警告：' + stale.join('；'));
  else pass('危险命令拦截表没有过期项');

  /* ④ $('id') 引用：真控件 vs 哑对象兜底（兜底是有意设计，只提示） */
  const real = [], stub = [];
  const seen = new Set();
  IDREF.lastIndex = 0;
  while ((m = IDREF.exec(js)) !== null) {
    const id = m[1] || m[2];
    if (seen.has(id)) continue;
    seen.add(id);
    (ids.has(id) ? real : stub).push(id);
  }
  pass('$(\'id\') 引用 ' + seen.size + ' 个：本页真控件 ' + real.length +
       ' · 哑兜底 ' + stub.length);
  note('哑兜底（本页没有这些控件，靠 $() 的 Proxy 吞掉）: ' + (stub.join(' ') || '无'));
}

console.log('\n=== 结果：' + (failed ? failed + ' 项有问题' : '全部干净') + ' ===');
process.exit(failed ? 1 : 0);
