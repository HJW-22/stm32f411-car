#!/usr/bin/env python3
"""proto_check.py —— 网页 ↔ 固件 协议对账（离线回归，不需要车）

为什么有这个东西：
    "网页调参没生效 / 生效了看不出来" 这类问题，十有八九出在**回执解析**上
    （固件改了格式、页面正则没跟上；或者页面发的命令字串本身就不对）。
    这个脚本把"页面上真正在用的正则"从 index.html 里**自动抽出来**，
    再拿**实测抓到的固件回执原文**去跑，一条条判定 —— 改完页面/改完固件都能立刻回归。

抓样本的办法（只读命令，不动轮子）：
    见 tools/README 或 `交接/命令速查.md`：Q / G / O P / O S / I / Y / D / K / ? / E
    然后用 `tools/web_debug.log` 里的 RX 原文替换下面的 LIVE 列表。

用法：
    python tools\\proto_check.py          # 全部通过退 0，有失败退 1
"""
import re
import sys
from pathlib import Path

PAGE = Path(__file__).resolve().parent / 'web' / 'index.html'
js = PAGE.read_text(encoding='utf-8')

ok = fail = 0


def check(name, cond, extra=''):
    global ok, fail
    if cond:
        ok += 1
        print(f'  [OK] {name}')
    else:
        fail += 1
        print(f'  [!!] {name}   {extra}')


def grab(pattern, label):
    m = re.search(pattern, js)
    if not m:
        print(f'  [!!] 抽不出 {label} —— 页面结构变了？')
        sys.exit(2)
    v = m.group(1)
    # JS 正则字面量 /.../i 要脱掉斜杠与标志位，才是 Python 的 pattern
    if v.startswith('/'):
        v = v[1:]
        v = v[:v.rfind('/')] if '/' in v else v
    return v


print('=== 1. 从页面源码抽出正则（自动，不手抄）')
RX = {
    'spd':     grab(r"expectRb\('spd',\s*(/.+?/),", '速度环 kp/ki/kd'),
    'spdturn': grab(r"expectRb\('spdturn',\s*(/.+?/),", 'Q 的转弯状态'),
    'spdbaud': grab(r"expectRb\('spdbaud',\s*(/.+?/),", 'Q 的蓝牙波特率'),
    'trk':     grab(r"expectRb\('trk',\s*(/.+?/),", '巡迹 kp/kd'),
    'trkbase': grab(r"expectRb\('trkbase',\s*(/.+?/),", '巡迹基础速度'),
    'wall':    grab(r"expectRb\('wall',\s*(/.+?/),", '防撞阈值'),
    'cruise':  grab(r"expectRb\('cruise',\s*(/.+?/),", '避障巡航速度'),
    'odom':    grab(r"const odo = f\((/.+?/)\)", '里程 O P'),
    'bb':      grab(r"const BB_RE = (/.+?/);", '黑匣子'),
}
for k, v in RX.items():
    print(f'       {k:8} {v}')

print('\n=== 2. 拿"实测回执原文"跑这些正则')
# 2026-10-04 通过桥接实测抓到的原文（只读命令），一字未改
check('速度环 kp/ki/kd 解析',
      (lambda m: bool(m) and m.groups() == ('0.000120', '0.002000', '0.000000'))(
          re.search(RX['spd'], 'OK  速度环 OFF | kp=0.000120 ki=0.002000 kd=0.000000 | 堵转标志=0')))
check('转弯状态 能从 Q 解析出来',
      re.search(RX['spdturn'], '    转弯: 空闲 | 蓝牙 9600 bps') is not None)
check('蓝牙波特率 能从 Q 解析出来',
      re.search(RX['spdbaud'], '    转弯: 空闲 | 蓝牙 9600 bps') is not None)
check('里程 L/R 解析（实测 L=730 R=1212）',
      (lambda m: bool(m) and m.groups() == ('730', '1212'))(
          re.search(RX['odom'], 'OK  里程 L=730 mm  R=1212 mm  平均=971 mm')))

print('\n  —— 🔴 车端保护锁（neutral-first）：Q 最后一行 → 页面 carLock ——')
lock_re = grab(r"const CARLOCK_RE = (/.+?/);", '车端保护锁')
for line, want in [
        ('    保护 锁=ON（只认中位：X 或 L0+R0） 看门狗=1500ms 已触发=1 斜坡=150ms | 收到命令=42 条', 'ON'),
        ('    保护 锁=OFF 看门狗=1500ms 已触发=0 斜坡=150ms | 收到命令=45 条', 'OFF')]:
    m = re.search(lock_re, line)
    check(f'锁定状态解析 -> {want}', bool(m) and m.group(1) == want, f'{line!r} -> {m.group(1) if m else None}')
# ⚠️ 这一行是**新增在 Q 末尾**的：老固件没有它 ⇒ 解析不到就什么都不做（不能报错、不能当成锁）
check('老固件没有这一行时不误判为已锁', re.search(lock_re, 'OK  速度环 OFF | kp=0.000120') is None)
# 🔴 2026-10-04 第三轮改：页面**不再**周期性发 Q。
#    原来每秒一条 Q（而一条 Q 回 8 行）⇒ 命令台每秒刷 8 行、每分钟 480 行。
#    Q 是"给人看的一次性对账"，不是心跳 ⇒ 现在只在"真要开车"时按需问 1~2 条。
check('页面**不再**定时发 Q（刷屏防回归）',
      not re.search(r"setInterval\([^;]*send\('Q'\)", js) and 'askCarLock' in js)
# 🔴 2026-10-04 第七轮：滑块已删 ⇒ 只剩"点解锁时问一次"；
#    而定时轮询 Q 那个写法**必须永远不存在**（它就是刷屏的元凶）。
check('按需问 Q：点解锁时 1 条（且绝不周期性轮询）',
      bool(re.search(r"else askCarLock\(true\)", js)) and
      not re.search(r"setInterval\([^;]*askCarLock", js) and
      not re.search(r"setInterval\([^;]*send\('Q'\)", js))
# 🔴 2026-10-04 第六轮：WASD 键盘驾驶已砍掉 ⇒ 页面里**不该再有**键盘事件、
#    键盘速度滑块、混控、progSlider/sliderHold 那套互相接管的机制。
# 只查 **WASD 专属**标识符。
# ⚠️ 别把 `addEventListener('keydown'` 算进来：页面上还有一处**合法**用途 ——
#    自由命令输入框的"回车发送"（`$('free').addEventListener('keydown', …)`）。
_KB = ['driveFromKeys', 'KSPD', 'id="kspd"', 'anyHeld', 'sliderHold', 'sendDrive',
       'id="sl"', 'id="sr"', 'btn_zero']
check('键盘驾驶与滑块都已移除（只用输入框）',
      all(w not in js for w in _KB), str([w for w in _KB if w in js]))
check('滑块用的防抖已删（发送是同步的，重复由闸门压）',
      'clearTimeout(tL)' not in js and 'setTimeout' in js)  # 其它功能仍在用 setTimeout

print('\n  —— 巡迹/防撞没有纯查询，靠"原值回写看回显"；格式取自固件 printf 原文 ——')
for key, line, want in [('trk', 'OK  巡线 kp=0.130 kd=0.030', ('0.130', '0.030')),
                        ('trkbase', 'OK  巡线基础速度 = 0.20 m/s', ('0.20',)),
                        ('wall', 'OK  防撞阈值 = 250 mm', ('250',)),
                        ('cruise', 'OK  巡航速度 = 0.30 m/s', ('0.30',))]:
    m = re.search(RX[key], line)
    check(f'{key} 回显解析', bool(m) and m.groups() == want,
          f'{line!r} -> {m.groups() if m else None}')

print('\n  —— 黑匣子：三种列格式都要能吃下（老日志不能整行丢）——')
for name, line, want_odomL in [
        ('16 值/17 字段（当前）', 'B,10000,400,300,412,-100,395,402,873,125,0,125,180,24,0,167,164', 167),
        ('14 值/15 字段（中期）', 'B,10000,400,300,412,-100,395,402,873,125,0,125,180,24,0', 0),
        ('7 值/8 字段（最老）', 'B,10000,400,300,412,-100,395,402', 0)]:
    m = re.search(RX['bb'], line)
    g = [int(x) if x is not None else 0 for x in (m.groups() if m else [])]
    g += [0] * (16 - len(g))
    check(f'{name} 解析（里程列={g[14]}）', bool(m) and g[14] == want_odomL,
          '匹配失败' if not m else str(g))

print('\n=== 3. 危险命令拦截表 / 运动命令判定')
danger = [d[1:d.rfind('/')] for d in re.findall(r"\[(/\^.*?/i),\s*'", js)]
# 🔴 2026-10-05 重写：这张表原来有 8 条，其中 7 条**早就不是危险了** ——
#    2026-10-04 加了 parse_count() 之后，无参形式一律变成**纯查询**（不改任何参数），
#    而 `F P`（PWM 频率）整个分支也已删除 ⇒ 留着它们只会让人不敢用最安全的查询。
#    现在唯一真正会改变行为的只有 `Q B <n>`（切 USART1 波特率，切错就断链）。
check(f'危险规则只剩 1 条（Q B 带参数）', len(danger) == 1, str(danger))
check('  那一条拦的是「Q B <n>」而不是裸 Q B',
      any(re.match(d, 'Q B 2', re.I) and not re.match(d, 'Q B', re.I) for d in danger))
for c in ['Q B 0', 'Q B 1', 'Q B 2']:
    check(f'拦截 「{c}」（会切波特率 ⇒ 断链）', any(re.match(d, c, re.I) for d in danger))
# 这些现在都是**纯查询**，必须放行 —— 拦了就是"把最安全的命令锁在门外"
for c in ['Q B', 'A W', 'G K', 'G S', 'A P', 'A S', 'A T']:
    check(f'放行 「{c}」（无参=纯查询）', not any(re.match(d, c, re.I) for d in danger))
check('不再有已删命令 F P 的规则',
      not any(re.match(d, 'F P', re.I) for d in danger))
for c in ['F P 20', 'G K 0.13 0.03', 'G S 0.20', 'A P 250', 'A S 0.30',
          'A T 300', 'X', 'Q', 'O P', 'J C']:
    check(f'放行 「{c}」', not any(re.match(d, c, re.I) for d in danger))

MOTION_CASES = [('L 0.6', True), ('R -0.8', True), ('V 0.2', True), ('U B 3000', True),
                ('Y 90', True), ('N L', True), ('G 1', True), ('A 1', True), ('F 1', True),
                ('M D', True), ('Q', False), ('G', False), ('O P', False), ('E', False),
                ('A P 250', False), ('G K 0.13 0.03', False), ('P 0.00012 0.002', False),
                ('J C', False), ('T', False), ('X', False),
                # 🔴 2026-10-04 第二轮：原子双轮命令。⚠️ 只有"两个数字"才算运动 ——
                #    裸 `D`（测距）和 `D R`（重扫 I2C）必须放行，否则每次测距都要先解锁。
                ('D 0.60 0.60', True), ('D -0.3 +0.3', True),
                ('D', False), ('D R', False), ('M Z 150', False)]


def motion(c):
    """与 index.html 里 MOTION 的语义保持一致（页面用的是同一组判定）"""
    return (bool(re.match(r'(L|R|V|U|Y|N)\b', c, re.I)) or bool(re.match(r'G\s+1\b', c, re.I))
            or bool(re.match(r'A\s+1\b', c, re.I)) or bool(re.match(r'F\s+1\b', c, re.I))
            or bool(re.match(r'M\s+D\b', c, re.I))
            or bool(re.match(r'D\s+[+-]?[\d.]+\s+[+-]?[\d.]+\s*$', c, re.I)))


bad = [(c, want, motion(c)) for c, want in MOTION_CASES if motion(c) != want]
check(f'运动命令判定 {len(MOTION_CASES)} 例全对（这些命令必须解锁才能发）', not bad, str(bad))

print('\n=== 4. 遥测字段对账（页面读的 vs 桥接发的）')
# 这正是 DIST 那个坑的通用检查：pc_web.py 正则里解析了、却没塞进 telem 字典 ⇒ 页面永远拿不到
BRIDGE = Path(__file__).resolve().parent / 'pc_web.py'
pj = BRIDGE.read_text(encoding='utf-8')
lit = re.search(r"telem = \{(.*?)\n        \}", pj, re.S)
sent = set(re.findall(r"'(\w+)'", lit.group(1))) if lit else set()
sent |= set(re.findall(r"telem\['(\w+)'\]", pj))
body = re.search(r"function onTelem\(m\)\{(.*?)\n\}", js, re.S)
used = set(re.findall(r"\bm\.([a-z_][a-z0-9_]*)", body.group(1))) if body else set()
print(f'  桥接能发 {len(sent)} 个字段：{sorted(sent)}')
print(f'  页面在用 {len(used)} 个字段：{sorted(used)}')
check('页面读的字段桥接都会发（不会永远是 undefined）', not (used - sent), str(sorted(used - sent)))
dead = sorted(sent - used)
print(f'  桥接发了但页面没用的：{dead if dead else "（无）"}')
for f in ['distl', 'distr']:
    check(f'里程 {f} 已接通（DIST= 那个坑）', f in sent and f in used, f'sent={f in sent} used={f in used}')

# 🔴 2026-10-05：上面两条是"代码里有没有这个词"的**静态**检查 —— 它们抓不到正则失配。
#    真实踩过：TOF 组没吃掉单位 `mm`，正则停在 "TOF=248"，紧跟的 "DIST=..." 永远匹配不上，
#    页面"里程"一直空着，而静态检查**全绿**（还以为重启桥接就好了）。
#    ⇒ 这里拿一条和固件真实输出同格式的**满字段**遥测行，直接跑 TELEM_RE，逐字段点名。
_src = pj[pj.index('TELEM_RE = re.compile('):]
_src = _src[:_src.index('\n)\n') + 3]
_ns = {}
exec(_src, {'re': re}, _ns)
_line = ('[5762107 ms] VBAT=11.62 V L=+0.35 R=+0.35 | encL=   +1435 encR=   +1482'
         ' | KEY=0 | W=ON | SPD tgt=+3500/+3500 act=+3400/+3450 d=+0.610/+0.620'
         ' | YAW=+87\u00b0 | AUTO=\u5de1\u822a | TRK=+0.12/0x1F | TOF=248mm | DIST=6467/16899mm')
_g = _ns['TELEM_RE'].search(_line)
check('满字段遥测行能被 TELEM_RE 整条匹配（含尾部 DIST）', bool(_g), '没匹配上')
if _g:
    _d = _g.groupdict()
    _must = ['ms', 'vbat', 'l', 'r', 'encl', 'encr', 'key', 'wifi',
             'stl', 'str', 'sal', 'sar', 'sdl', 'sdr', 'yaw', 'auto', 'trk', 'bm',
             'tof', 'distl', 'distr']
    _miss = [k for k in _must if _d.get(k) is None]
    check(f'  21 个字段全部捕获（DIST 紧跟 TOF 的 mm 之后）', not _miss, f'没抓到 {_miss}')

print('\n=== 5. 三个环的命令字串顺序（写反 = 增益差 1000 倍且照样回 OK）')
check("速度环用 P <kp> <ki> <kd>（顺序）",
      "`P ${pv('skp')} ${pv('ski')} ${pv('skd')}`" in js)
check("巡迹用 G K <kp> <kd>（顺序）", 'send(`G K ${kp} ${kd}`' in js)
check("巡迹基础速度用 G S <m/s>", 'send(`G S ${v}`' in js)
check("防撞阈值用 A P <mm>", "send(`A P ${pv('wmm')}`" in js)
check("避障巡航用 A S <m/s>", 'send(`A S ${$(\'acr\').value}`' in js)
check("闭环用 V <m/s>", 'send(`V ${$(\'mps\').value}`' in js)
check("定角转弯用 Y <度>", 'send(`Y ${d}`' in js)
check("一键对账的顺序：Q → G K → G S → A P → O P → G",
      bool(re.search(r"const cmds = \['Q', `G K[^\]]*'A P ' \+ pv\('wmm'\), 'O P', 'G'\]", js)))
check('对账/应用都用 pv() 取值（本页没有输入框时退回默认值，不会发 undefined）',
      "function pv(" in js and "TUNE_DEF" in js and "G K ${$('tkp').value}" not in js)

print('\n=== 6. 桥接的链路活性（防"命令积压 → 重连后被回放"）')
# 🔴 2026-10-04 第五轮实测事故：WiFi 断的时候命令积压在 ESP 模块的 TCP 缓冲里，
#    2 分 49 秒后重连、一次性灌进 MCU 执行（用户原话："刚连上就又执行了上一次的命令"）。
#    关键点：**命令和遥测走同一条链路** ⇒ 车不吭声了，就说明命令也到不了。
_pj = (Path(__file__).resolve().parent / 'pc_web.py').read_text(encoding='utf-8')
_cmdc = (Path(__file__).resolve().parent / '..' / 'src' / 'cmd.c').read_text(encoding='utf-8')
_m = re.search(r'STALE_IDLE_MS\s*=\s*(\d+)', _pj)
_mb = re.search(r'STALE_BUSY_MS\s*=\s*(\d+)', _pj)
check('桥接定义了"链路判死"阈值（空闲 / 刚发过命令 两档）', bool(_m) and bool(_mb),
      f'idle={bool(_m)} busy={bool(_mb)}')
if _m and _mb:
    _idle, _busy = int(_m.group(1)), int(_mb.group(1))
    # 🔴 空闲阈值必须 > 2× 遥测周期（1 Hz）：否则会在两次遥测**正中间**周期性误判。
    #    我第一版取 500 ms 就是这么错的 —— 实测刷成"哑了/恢复/哑了"。
    check(f'  空闲阈值 {_idle} ms ≥ 4×遥测周期（1000 ms）⇒ 容纳四次遥测全丢',
          3000 <= _idle <= 8000, f'idle={_idle}')
    check(f'  刚发过命令时更严（{_busy} ms，那时应该有回执）', 300 <= _busy <= _idle, f'busy={_busy}')
# 🔴 2026-10-05 用户定：判死期间**只放行一条命令 = `B`（读电池电压）**，其余全锁。
#    为什么是 B 而不是老的"一串只读命令"：① 它无参是**纯查询**，任何状态都可用；
#    ② 它**不会像 T 那样把链路弄哑** ⇒ 以前那个"遥测关了 ⇒ 判死 ⇒ 连 T 都发不出去"
#       的自锁死场景从根上消失；③ 它回的是"多少伏"，顺手回答"车活着吗/电池还有电吗"。
check('链路哑了：除"读电池"外**全部拒发**（用户："什么都不能操控"）',
      bool(re.search(r"if stale and text\.strip\(\) in STALE_ALLOW:", _pj)) and
      bool(re.search(r"elif stale:", _pj)),
      'send_to_car 里没有 STALE_ALLOW 放行分支')
_allow = re.search(r'STALE_ALLOW = \{([^}]*)\}', _pj)
check('放行清单只有 B（读电池），没有别的命令',
      bool(_allow) and _allow.group(1).strip() == "'B'",
      _allow.group(1) if _allow else '没找到 STALE_ALLOW')
check('放行清单不含任何动力命令（L/R/V/U/G/A/F/Y 一个都不能有）',
      bool(_allow) and not re.search(r"'[LRVUGAFY][^']*'", _allow.group(1)),
      _allow.group(1) if _allow else '没找到 STALE_ALLOW')
check('探针命令就是那条放行的命令（PROBE_CMD 必须在 STALE_ALLOW 里）',
      bool(re.search(r"PROBE_CMD = 'B'", _pj)) and bool(_allow) and "'B'" in _allow.group(1),
      'PROBE_CMD 与 STALE_ALLOW 不一致 ⇒ 判死时连探针都发不出去（永远出不来）')
check('判死之前先敲链路，连敲不响才判死',
      'PROBE_CMD' in _pj and bool(re.search(r"if _probe_misses < PROBE_GIVEUP:", _pj)),
      '没有"先敲后判死"逻辑')
check('遥测被 T 关掉时提示说人话（不再让用户以为车坏了）',
      "'telem_off'" in _pj and '遥测被你关掉了' in _pj)
check('活性巡检线程已挂上', 'liveness_thread' in _pj and 'target=liveness_thread' in _pj)
check('车端有静默的 `-` 命令（重同步用：必须无副作用、不回执）',
      bool(re.search(r"case '-':", _cmdc)))

print('\n=== 6b. ESP 重连能自愈（2026-10-05 修，"热重启卡半天"）')
_esp = (Path(__file__).resolve().parent / '..' / 'src' / 'esp8266.c').read_text(encoding='utf-8')
# 事故：`s_boot_done = 1U` 原来写在 `AT+CWMODE` 之后（完整路的**中间**），
# 后面还有「写IP → CWJAP → CIFSR → CIPSTART → CIPMODE → CIPSEND」。
# 只要后面任何一步失败，标记已置 ⇒ 下个 10 秒的重试走**轻量路**（没有硬复位、没有 +++）
# ⇒ 卡在透传就再也出不来，只能整车断电（用户现象："有时候能好、有时候卡半天"）。
check('`s_boot_done` 只在状态机最后一步（ESK_FINISH）置位',
      bool(re.search(r'case ESK_FINISH:[\s\S]{0,200}?s_boot_done\s*=\s*1U;', _esp)) and
      _esp.count('s_boot_done = 1U;') == 1,
      's_boot_done 又跑到流程中间了 ⇒ 半路失败会退化成轻量路，卡透传无法自愈')
check('  原来的 7 个失败点都还在（错误串一个不少）',
      all(s in _esp for s in ('"no AT"', '"no AT2"', '"cwm_mode"', '"join ap"',
                              '"cifsr"', '"tcp conn"', '"cipmode"', '"cipsend"')),
      '状态机里少了某个失败点 ⇒ 那一步失败会被静默忽略')
check('发 `+++` 前先置静默标志 + 等缓冲排空（否则日志插进 20ms 窗口 ⇒ 退不出透传）',
      bool(re.search(r'g_uart6_silent\s*=\s*1U;\s*\n\s*bsp_tx6_drain\(\);', _esp)),
      'esp_exit_passthrough 里没有"先静默 + 排空"')
check('  静默标志会还原（`+++` 保存/还原；对话闸门用完清 0）',
      bool(re.search(r'g_uart6_silent\s*=\s*prev_silent;', _esp)) and
      bool(re.search(r'g_uart6_silent\s*=\s*0U;', _esp)),
      '静默标志没还原 ⇒ 日志再也不走 WiFi（网页全哑）')
check('  `+++` 前后都有延时（前静默 + 后静默各 ≥20 ms）',
      bool(re.search(r'bsp_delay_ms\(30\);\s*\n\s*esp_tx\("\+\+\+"\);\s*\n\s*bsp_delay_ms\(1000\);', _esp)),
      '+++ 的时序不对')
check('日志分流认得静默标志（置位时强制走 USART1）',
      bool(re.search(r'g_uart6_silent\s*==\s*0U', (Path(__file__).resolve().parent / '..' / 'src' / 'bsp.c').read_text(encoding='utf-8'))),
      'bsp.c 的 _write 没看静默标志')

print('\n=== 6c. 非堵塞第 0 段：AT 对话闸门（2026-10-05）')
# 上次改非堵塞炸掉的两个抢线问题：① 日志插进 AT 对话；② 命令解析器把 AT 应答吃掉。
# 第 0 段先铺前提：对话期间日志改道 + 命令解析器闭麦 + 尾巴窗口 + 超时兜底。
check('连接流程被"对话闸门"包住（对话期间日志改走 USART1）',
      bool(re.search(r's_dialog\s*=\s*1U;[\s\S]{0,200}?g_uart6_silent\s*=\s*1U;', _esp)),
      '没有闸门 ⇒ 一旦改非堵塞，日志会插进 AT 对话里')
check('  闸门退出时还原（日志改回 WiFi + 清对话标记 + 丢尾巴）',
      bool(re.search(r'g_uart6_silent\s*=\s*0U;[^\n]*\n[^\n]*s_dialog\s*=\s*0U;[^\n]*\n'
                     r'[^\n]*s_dialog_end\s*=\s*bsp_millis\(\);[^\n]*\n[^\n]*rx_flush\(\);', _esp)),
      '闸门没有还原路径 ⇒ 日志可能永远走串口（网页全哑）')
check('`esp_get_line` 对话期间"一个字节都不动"（留给状态机看应答）',
      bool(re.search(r'if \(s_dialog != 0U\) return 0;', _esp)) and 'if (drop)' in _esp,
      'esp_get_line 闭麦方式不对 ⇒ 上一版就是在这里把 AT 应答吃掉、每步都超时')
check('有兜底强清（对话标记超时 30 s 强制复位）',
      bool(re.search(r'\(int32_t\)\(bsp_millis\(\)\s*-\s*s_dialog_t0\)\s*>\s*\(int32_t\)DIALOG_MAX_MS', _esp)),
      '没有兜底 ⇒ 万一开关漏了，日志永远走串口、网页全哑')

print('\n=== 6d. 非堵塞第 1 段：连接状态机（2026-10-05 深夜）')
# 目标：`esp_task()` 每 2 ms 只推进一步 ⇒ 重连期间主循环不停（串口命令照收、遥测照打）。
check('连接流程改成步骤表（PLAN_FULL / PLAN_LIGHT / PLAN_TAIL）',
      all(s in _esp for s in ('PLAN_FULL[]', 'PLAN_LIGHT[]', 'PLAN_TAIL[]')),
      '步骤表没了 ⇒ 又回到"一串死等"')
check('`esp_task` 每次只推进一小步（`esp_sm_tick()`）',
      'esp_sm_tick();' in _esp)
check('  死等的连接函数已删掉（不再有 esp_cmd / esp_cmd_b / esp_at_test / esp_hw_reset）',
      all(s not in _esp for s in ('static uint8_t esp_cmd_b(', 'static uint8_t esp_cmd(',
                                  'static uint8_t esp_at_test(', 'static void esp_hw_reset(')),
      '旧的阻塞连接函数还在 ⇒ 容易又被调回去')
check('  状态机里没有任何死等（`bsp_delay_ms` / `HAL_Delay`）',
      ('bsp_delay_ms' not in _esp.split('static void esp_sm_tick')[1].split('void esp_task')[0]) and
      ('HAL_Delay' not in _esp.split('static void esp_sm_tick')[1].split('void esp_task')[0]),
      '状态机里还留着 HAL_Delay ⇒ 主循环还是会被占住')
check('  硬复位拆成非阻塞两步（拉低 100 ms → 放开等 1.5 s）',
      ('GPIO_PIN_RESET);' in _esp) and ('s_sub = 3U;' in _esp) and ('s_sub = 4U;' in _esp))
check('  单指令预算（ESP_CMD_BUDGET_MS）已作废（非堵塞下不再需要）',
      '#define ESP_CMD_BUDGET_MS' not in _esp)

print('\n=== 7. 看门狗不能误杀"车自己开"的模式（2026-10-05 实测）')
# 用户实测："G 1 之后 1.5 秒就被停车 + 上锁"。根因：看门狗靠"有没有收到给动力的命令"判活，
# 而巡线/避障/定角转弯**本来就没有命令流**（轮速目标是车自己算的）⇒ 必然误杀。
_taskc = (Path(__file__).resolve().parent / '..' / 'src' / 'task.c').read_text(encoding='utf-8')
check('自驾模式（巡线 / 避障 / 定角转弯）由控制环自己喂狗',
      bool(re.search(r'track_following\(\)\s*\|\|\s*auto_enabled\(\)\s*\|\|\s*turn_busy\(\)', _taskc)),
      'task.c 里没有自驾豁免')
check('手动模式仍严格判死（busy 判据 + 超时停车那一段还在）',
      'uint8_t busy = (g_duty_l != 0.0f)' in _taskc and 'watchdog_stop();' in _taskc)
check('豁免写在判死之前（顺序反了就没用）',
      _taskc.index('track_following() || auto_enabled() || turn_busy()')
      < _taskc.index('if (g_wd_ms && !g_wd_tripped && !g_safe_lock)'))

print(f'\n=== 结果：{ok} 通过 / {fail} 失败')
print('提示：改了 index.html 的回读正则、或改了固件的回执 printf，都要重跑这个脚本。')
sys.exit(1 if fail else 0)
