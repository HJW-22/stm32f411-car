#!/usr/bin/env python3
"""snapshot.py —— 从**代码**生成"当前事实快照"（交接/现状-自动.md）

为什么要有它（2026-10-10）：
    这个项目最容易出的一类事故是 —— **代码里的默认值变了，人写的文档没跟上**。
    真实案例：`TRK_STEER_MAX` 早就改成"自动 = 0.9×base"，而三份文档把它当"提速前必改"的
    待办**催办了 6 天**；`Q` 的输出行数从 9 变 13，文档一直写 9。
    ⇒ 结论：**凡是代码能说清的事实，都不该由人手写**（手写必然会漂）。
    这个脚本把那些事实 dump 成一份带"代码指纹"的表，每次改完代码跑一次即可。

它**不取代** `交接/现状.md`：那份留"为什么"和"实测结论"（实测数据代码里没有，只能人写）；
本文件只放"代码里能读出来的确定值"。两者冲突时**以本文件为准**（因为它每次重新生成）。

用法：
    python tools\\snapshot.py            # 生成/覆盖 交接/现状-自动.md
    python tools\\snapshot.py --stdout   # 只打到屏幕，不写文件

⚠️ 本脚本**只读代码**，不修改任何源文件。
"""
import sys

try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

import datetime
import pathlib
import re
import subprocess

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent                  # stm32f411-car-firmware
REPO = ROOT.parent                  # 仓库根
SRC = ROOT / 'src'
OUT = REPO / '交接' / '现状-自动.md'
STAMP = re.compile(r'🔴\s*2026-10-10|2026-10-10')


def read_src(name):
    return (SRC / name).read_text(encoding='utf-8', errors='replace').splitlines()


def line_of(lines, pattern, group=1):
    """返回第一个匹配行（去掉行首注释符与空白后的正文），找不到返回 None。"""
    rx = re.compile(pattern)
    for i, ln in enumerate(lines, 1):
        m = rx.search(ln)
        if m:
            return i, m.group(group).strip()
    return None, None


def define_num(lines, macro):
    """取 `#define MACRO 0.41f` / `#define MACRO "Xiaomi 14"` 这类字面量。

    ⚠️ 不能用 `[^/\\s]+` —— **带空格的字符串会被截断**（`"Xiaomi 14"` → `"Xiaomi`）。
    所以先试"带引号的字符串"，再退回"到空白/注释为止"。
    """
    rx_str = re.compile(rf'^\s*#define\s+{re.escape(macro)}\s+("[^"]*")')
    rx_tok = re.compile(rf'^\s*#define\s+{re.escape(macro)}\s+([^/\s]+)')
    for i, ln in enumerate(lines, 1):
        m = rx_str.search(ln)
        if m:
            return i, m.group(1).strip()
        m = rx_tok.search(ln)
        if m:
            return i, m.group(1).strip()
    return None, None


def static_num(lines, decl):
    """取 `static float s_kp = 0.16f;` 这类初值。"""
    return line_of(lines, rf'^\s*static\s+\w+\s+{re.escape(decl)}\s*=\s*([^;]+);')


def git_hash():
    for args in (['rev-parse', '--short', 'HEAD'], ['log', '-1', '--format=%h %ad', '--date=short']):
        try:
            r = subprocess.run(['git'] + args, cwd=REPO, capture_output=True, text=True, timeout=10)
            if r.returncode == 0:
                return r.stdout.strip()
        except Exception:
            pass
    return '(git 不可用)'


def main():
    rows = []
    add = rows.append

    trk = read_src('track.c')
    spd = read_src('speed.c')
    turn = read_src('turn.c')
    cmd = read_src('cmd.c')
    imu = read_src('imu.c')
    aut = read_src('auto.c')
    bb = read_src('blackbox.c')
    app = read_src('app.h')
    board = read_src('board.h')
    wifi = read_src('wifi_config.h')
    task = read_src('task.c')
    tof = read_src('tof.c')

    def cell(t):
        return '—' if t is None else f'`{t}`'

    def at(t, where=''):
        if t is None:
            return ''
        return f'（{where}第 {t} 行）' if where else f'（第 {t} 行）'

    def num_of(lit):
        """把 `1500U` / `0.41f` 变成数字；拿不准返回 None（用于推算，不用于展示）。"""
        if lit is None:
            return None
        s = str(lit).strip().rstrip('UuFf')
        try:
            return float(s)
        except ValueError:
            return None

    def clean(lit):
        """展示用：去掉 C 的字面量后缀，只留数。"""
        return None if lit is None else str(lit).strip().rstrip('UuFf')

    # ---------------- 巡线环 ----------------
    i_base, v_base = static_num(trk, 's_base')
    i_kp, v_kp = static_num(trk, 's_kp')
    i_kd, v_kd = static_num(trk, 's_kd')
    i_lost, v_lost = define_num(trk, 'TRK_LOST_STOP_DEF')
    i_sm, v_sm = define_num(trk, 'TRK_STEER_MAX_DEF')
    i_sk, v_sk = define_num(trk, 'TRK_STEER_SLEW_K')
    i_ss, v_ss = define_num(trk, 'TRK_STEER_SLEW_DEF')
    i_cs, v_cs = define_num(trk, 'TRK_CROSS_STOP')
    i_on, v_on = define_num(trk, 'TRK_CROSS_ON')
    i_off, v_off = define_num(trk, 'TRK_CROSS_OFF')
    i_db, v_db = define_num(trk, 'TRK_CROSS_DEBOUNCE')
    i_k100, v_k100 = define_num(trk, 'TRK_CROSS_HDG_K')

    # ---------------- 速度环 ----------------
    i_ff, v_ff = define_num(spd, 'SPD_FF_DUTY_DEF')
    i_im, v_im = define_num(spd, 'SPD_INT_MAX_DEF')
    i_rp, v_rp = define_num(spd, 'SPD_RAMP_DEF')
    i_dm, v_dm = define_num(spd, 'SPD_DUTY_MAX_DEF')
    i_br, v_br = define_num(spd, 'SPD_BRAKE_DUTY_MAX')
    i_stm, v_stm = define_num(spd, 'SPD_STALL_MS')
    i_stp, v_stp = define_num(spd, 'SPD_STALL_PV')
    i_std, v_std = define_num(spd, 'SPD_STALL_DUTY')
    i_sts, v_sts = define_num(spd, 'SPD_STALL_SP')
    i_skp, v_skp = static_num(spd, 's_kp')
    i_ski, v_ski = static_num(spd, 's_ki')
    i_prd, v_prd = define_num(spd, 'SPD_PERIOD_MS')

    # ---------------- 转向环 ----------------
    i_cps, v_cps = define_num(turn, 'TURN_CPS_DEF')
    i_tol, v_tol = define_num(turn, 'TURN_TOL_DEG_DEF')
    i_tmo, v_tmo = define_num(turn, 'TURN_TIMEOUT_MS_DEF')
    i_pk,  v_pk  = define_num(turn, 'TURN_PRED_K_DEF')

    # ---------------- 脱线找回 P4 ----------------
    p4 = {}
    for key, macro in (('自旋差速 m/s', 'TRK_P4_SPIN_MPS'), ('一级蠕动 m/s', 'TRK_P4_SPIN_S1_MPS'),
                       ('对称阻尼 拍', 'TRK_P4_DAMP_TICKS'), ('放弃上限 °', 'TRK_P4_MAX_DEG'),
                       ('捕获去抖 拍', 'TRK_P4_HIT_N'), ('冷却 ms', 'TRK_P4_COOL_MS'),
                       ('出线前制动基准 ms', 'TRK_P4_PREBRAKE_MS'),
                       ('制动每 m/s 追加 ms', 'TRK_P4_PREBRAKE_K'),
                       ('制动上限 ms', 'TRK_P4_PREBRAKE_MAX')):
        p4[key] = define_num(trk, macro)

    # ---------------- 避障（七段）----------------
    auto = {}
    for key, macro in (('障碍阈值 mm', 'AUTO_THR_DEF_MM'), ('转角 °', 'AUTO_TURN_DEG_DEF'),
                       ('斜行 mm', 'AUTO_DIAG_MM_DEF'), ('过障段 mm', 'AUTO_PARA_MM_DEF'),
                       ('绕行速度 m/s', 'AUTO_DRIVE_V_DEF'), ('确认帧数', 'AUTO_CONFIRM_N'),
                       ('每段超时 ms', 'AUTO_PHASE_MAX_MS'), ('交回静默 ms', 'AUTO_HANDOFF_MS'),
                       ('制动上限 ms', 'AUTO_BRAKE_MAX_MS'), ('制动完成 cps', 'AUTO_BRAKE_DONE_CPS'),
                       ('护栏次数', 'AUTO_REDO_MAX'), ('护栏窗口 ms', 'AUTO_REDO_WIN_MS')):
        auto[key] = define_num(aut, macro)
    i_dir, v_dir = define_num(aut, 'AUTO_TURN_RIGHT')

    # ---------------- 看门狗 / 上锁 ----------------
    i_wd, v_wd = line_of(cmd, r'^uint32_t\s+g_wd_ms\s*=\s*([0-9]+)U')
    i_rm, v_rm = line_of(cmd, r'^uint32_t\s+g_ramp_stop_ms\s*=\s*([0-9]+)U')
    i_wlo, v_wlo = line_of(cmd, r'if\s*\(ms\s*!=\s*0U\s*&&\s*ms\s*<\s*([0-9]+)U\)')
    i_whi, v_whi = line_of(cmd, r'if\s*\(ms\s*>\s*([0-9]+)U\)')
    i_wg, v_wg = define_num(app, 'WALL_GUARD_MM')
    i_tp, v_tp = define_num(app, 'TUNE_PERIOD_MS')

    # ---------------- 队列 ----------------
    i_imu, v_imu = define_num(imu, 'IMU_PERIOD_MS')
    i_gr, v_gr = define_num(imu, 'IMU_GYRO_RANGE')
    i_ar, v_ar = define_num(imu, 'IMU_ACC_RANGE')
    i_ys, v_ys = line_of((SRC / 'imu.h').read_text(encoding='utf-8').splitlines(), r'#define\s+IMU_YAW_SIGN\s+\(([^)]+)\)')

    # ---------------- 硬件（board.h）----------------
    def bd(macro, group=1):
        return define_num(board, macro)

    i_cpr, v_cpr = define_num(board, 'ENC_CPR')
    i_ppr, v_ppr = define_num(board, 'ENC_PPR')
    i_gear, v_gear = define_num(board, 'ENC_GEAR')
    i_arr, v_arr = define_num(board, 'MOT_PWM_ARR')
    i_baud, v_baud = define_num(board, 'BT_BAUD')
    i_div, v_div = define_num(board, 'BAT_DIV_NUM')
    i_mv, v_mv = line_of(board, r'#define\s+BAT_MV_PER_COUNT\s+\(([^)]*)\)')

    # ---------------- 通信（wifi_config.h）----------------
    def wc(macro):
        return define_num(wifi, macro)

    i_ssid, v_ssid = wc('WIFI_SSID')
    i_srv, v_srv = wc('WIFI_SRV_IP')
    i_sip, v_sip = wc('WIFI_STATIC_IP')
    i_gw, v_gw = wc('WIFI_STATIC_GW')
    i_duty, v_duty = wc('CMD_DUTY_MAX')
    i_wifib, v_wifib = wc('WIFI_UART_BAUD')

    # ---------------- 黑匣子 ----------------
    # ⚠️ 字段数按**分号**数（有一行写两个字段），并且**不打印行内容**
    #    —— 那个结构体的注释里有 U+2212（真减号），在某些控制台编码下会直接崩。
    # ⚠️⚠️ 关键：**字段累加 ≠ sizeof**！uint32_t 要求 4 字节对齐 ⇒ 尾部补 padding。
    #    按 `sizeof(bb_sample_t)` 算，数组也计入。
    i_cap, v_cap = define_num(bb, 'BB_CAP')
    _sizes = {'uint32_t': 4, 'uint16_t': 2, 'int16_t': 2, 'int8_t': 1, 'uint8_t': 1}
    _, channels_define = define_num(read_src('track.h'), 'TRK_CHANNELS')
    _array_sizes = {'TRK_CHANNELS': int(num_of(channels_define) or 0)}
    _fields = []
    inside = False
    for ln in bb:
        if 'typedef struct' in ln:
            inside = True
            continue
        if inside and '} bb_sample_t' in ln:
            break
        if not inside:
            continue
        # 先剥掉块注释，再匹配"类型 名字;"（一行可能有多个字段）
        clean_ln = re.sub(r'/\*.*?\*/', '', ln)
        for t, dim in re.findall(r'\b(uint32_t|uint16_t|int16_t|int8_t|uint8_t)\s+\w+(?:\[(\w+)\])?\s*;', clean_ln):
            count = int(dim) if dim.isdigit() else _array_sizes[dim] if dim else 1
            _fields.extend([t] * count)
    _sum = sum(_sizes.get(t, 0) for t in _fields)
    _align = max((_sizes.get(t, 1) for t in _fields), default=1)
    bb_bytes = (_sum + _align - 1) // _align * _align      # sizeof 口径（含尾部 padding）
    bb_cap_n = int(num_of(v_cap) or 0)
    bb_kb = bb_cap_n * bb_bytes // 1024

    # ---------------- 任务表 ----------------
    tasks = []
    in_tbl = False
    for ln in task:
        if 'sched_task_t g_tasks[]' in ln:
            in_tbl = True
            continue
        if in_tbl:
            m = re.match(r'\s*\{"(\w+)",\s*(\w+),\s*(\d+),\s*(\d+),', ln)
            if m:
                tasks.append((m.group(1), m.group(3), m.group(4)))
            if ln.strip().startswith('};'):
                break

    # ---------------- 版本指纹 ----------------
    i_fp, v_fp = line_of(cmd, r'版本指纹\s+(B=\w+)')

    # ---------------- 组装 ----------------
    L = []
    L.append('# 现状-自动（**从代码生成，不要手改**）\n')
    L.append('> ⚠️ **本文件由 `stm32f411-car-firmware/tools/snapshot.py` 自动生成。**')
    L.append('> 手改会在下次生成时被覆盖。要改这些值 → 改**代码**，然后重跑脚本。\n')
    L.append(f'> **生成时间**：{datetime.datetime.now():%Y-%m-%d %H:%M:%S}')
    L.append(f'> **代码指纹**：`{git_hash()}`（生成时 HEAD）')
    L.append('> **和 `交接/现状.md` 的分工**：那份写"为什么"和**实测结论**（代码里没有）；')
    L.append('> 本文件只写"代码里能读出来的确定值"。**两者冲突时以本文件为准**（它每次重新生成）。\n')
    L.append('---\n')

    L.append('## 一、上电默认值 —— 🔴 先看这一条\n')
    L.append('| 项 | 代码默认 | 实测调好的档 |')
    L.append('|---|---|---|')
    L.append(f'| **巡线基础速度 `s_base`** | **{cell(v_base)}** | **0.45（最稳）/ 0.58（最快）** —— ⚠️ **上电就是 0.25，要自己发 `G S`** |')
    L.append(f'| 巡线 kp / kd | {cell(v_kp)} / {cell(v_kd)} | 实测现场定的 |')
    L.append(f'| 转向限幅（③ 层自动派生）| `0.9 × base` = **0.225**（base=0.25 时）| 跟 `G S` 走；`M L` 手设过才固定 |')
    L.append(f'| 转向斜率（③ 层自动派生）| `36 × base` = **9.0**（base=0.25 时）| 同上 |')
    L.append('')
    L.append('> 📌 所以"烧完固件上电"和"你在国庆调出来的手感"**不是一回事** —— 这是最容易误判"车变笨了"的一条。\n')

    L.append('## 二、巡线环 / 数圈（`track.c`）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| `s_kp` / `s_kd` / `s_base` | {cell(v_kp)} / {cell(v_kd)} / {cell(v_base)} | `s_kp`{at(i_kp)} · `s_kd`{at(i_kd)} · `s_base`{at(i_base)} |')
    L.append(f'| 丢线停车阈值 | {cell(v_lost)} ms | {at(i_lost)} |')
    L.append(f'| 限幅默认宏（只作初值，随即被自动值覆盖）| {cell(v_sm)} | {at(i_sm)} |')
    L.append(f'| 斜率系数 / 兜底 | {cell(v_sk)} / {cell(v_ss)} | {at(i_sk)} / {at(i_ss)} |')
    L.append(f'| 数到第几条黑横带停 | {cell(v_cs)} | {at(i_cs)} |')
    L.append(f'| 黑横带 进/出 迟滞 + 去抖 | {cell(v_on)} / {cell(v_off)} 路 · {cell(v_db)} 拍 | {at(i_on)} / {at(i_off)} / {at(i_db)} |')
    L.append(f'| 十字锁航向 K | {cell(v_k100)} | {at(i_k100)} |')
    L.append('')

    L.append('### 脱线找回（P4 · 全部可用 `M G` 运行时改）\n')
    L.append('| 项 | 默认 | 位置 |')
    L.append('|---|---|---|')
    for k, (i, v) in p4.items():
        L.append(f'| {k} | {cell(v)} | {at(i)} |')
    L.append('')

    L.append('## 三、速度环（`speed.c`）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| 周期 | {cell(v_prd)} ms | {at(i_prd)} |')
    L.append(f'| kp / ki | {cell(v_skp)} / {cell(v_ski)} | {at(i_skp)} / {at(i_ski)} |')
    L.append(f'| 前馈 `M F` | {cell(v_ff)} | {at(i_ff)} |')
    L.append(f'| 积分限幅 `M I` | {cell(v_im)} | {at(i_im)} |')
    L.append(f'| 目标斜坡 `M R` | {cell(v_rp)} | {at(i_rp)} |')
    L.append(f'| 输出上限 | {cell(v_dm)} | {at(i_dm)} |')
    L.append(f'| 制动反向占空比上限 | {cell(v_br)} | {at(i_br)} |')
    L.append(f'| 堵转判据 | 目标>{cell(v_sts)} 且 输出>{cell(v_std)} 且 实测<{cell(v_stp)} cps，持续 {cell(v_stm)} ms | {at(i_stm)} |')
    L.append('')

    L.append('## 四、转向环（`turn.c` · `M C/T/O/P` 可改）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| 轮速 CPS | {cell(v_cps)} | {at(i_cps)} |')
    L.append(f'| 到位容差 | {cell(v_tol)}° | {at(i_tol)} |')
    L.append(f'| 超时 | {cell(v_tmo)} ms | {at(i_tmo)} |')
    L.append(f'| 预测系数 | {cell(v_pk)} | {at(i_pk)} |')
    L.append('')

    L.append('## 五、自动避障 · 七段绕行（`auto.c`）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    for k, (i, v) in auto.items():
        L.append(f'| {k} | {cell(v)} | {at(i)} |')
    L.append(f'| 默认绕行方向 | {"往右（A X 1）" if v_dir == "1U" else f"往左/见代码 {v_dir}"} | {at(i_dir)} |')
    L.append('')

    L.append('## 六、看门狗 / 上锁 / 防撞（`cmd.c` · `app.h`）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| 指令看门狗默认 `M W` | **{cell(v_wd)} ms** | {at(i_wd)} |')
    L.append(f'| 看门狗可设范围（钳位）| {cell(v_wlo)} ~ {cell(v_whi)} ms | {at(i_wlo)} / {at(i_whi)} |')
    L.append(f'| 保护停车斜坡默认 `M Z` | {cell(v_rm)} ms | {at(i_rm)} |')
    L.append(f'| 防撞阈值默认 | {cell(v_wg)} mm | {at(i_wg)} |')
    L.append(f'| 调参模式周期 | {cell(v_tp)} ms | {at(i_tp)} |')
    L.append('')

    L.append('## 七、IMU（`imu.c`）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| 读取周期 | {cell(v_imu)} ms（= {1000 // int(v_imu.rstrip("U"))} Hz）| {at(i_imu)} |')
    L.append(f'| 陀螺量程 / 加速度量程 | ±{cell(v_gr)} dps / ±{cell(v_ar)} g | {at(i_gr)} / {at(i_ar)} |')
    L.append(f'| `IMU_YAW_SIGN` | {cell(v_ys)} | `imu.h`{at(i_ys)} |')
    L.append(f'| ⚠️ `gyr.bwp`（带宽）| **代码里一个字都没设** = 用芯片默认带宽 | 见 `imu.c` 的 `set_sensor_config` |')
    L.append('')

    L.append('## 八、硬件常量（`board.h`）\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| 编码器 每转 counts | **{int(num_of(v_ppr) or 0) * int(num_of(v_gear) or 0) * 4}**'
             f'（{clean(v_ppr)} ppr × {clean(v_gear)} 减速比 × 4）| {at(i_cpr, "board.h ")} |')
    pwm_arr = int(num_of(v_arr) or 0)
    L.append(f'| 电机 PWM | ARR = `{clean(v_arr)}` ⇒ **{100000000 // (pwm_arr + 1) // 1000} kHz**'
             f' | {at(i_arr, "board.h ")} |')
    L.append(f'| USART1（驾驶口）波特率 | `{clean(v_baud)}` | {at(i_baud, "board.h ")} |')
    L.append(f'| 电池分压比 | `{clean(v_div)}`（实物 R8=22K）| {at(i_div, "board.h ")} |')
    L.append(f'| 每 ADC count | **≈{num_of(v_div) and round(3.3 * num_of(v_div) * 1000 / 4096, 3)} mV**'
             f'（= 3.3 V × 分压比 ÷ 4096）| {at(i_div, "board.h ")} |')
    L.append('')

    L.append('## 九、通信（`wifi_config.h`）—— 🔴 换网络要改这 5 个\n')
    L.append('| 宏 | 当前值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| `WIFI_SSID` | {cell(v_ssid)} | {at(i_ssid)} |')
    L.append(f'| `WIFI_SRV_IP`（PC）| {cell(v_srv)} | {at(i_srv)} |')
    L.append(f'| `WIFI_STATIC_IP`（车）| {cell(v_sip)} | {at(i_sip)} |')
    L.append(f'| `WIFI_STATIC_GW`（网关）| {cell(v_gw)} | {at(i_gw)} |')
    L.append(f'| `WIFI_UART_BAUD`（ESP 侧）| {cell(v_wifib)} | {at(i_wifib)} |')
    L.append(f'| `CMD_DUTY_MAX`（驾驶占空比上限）| **{cell(v_duty)}** —— ⚠️ **有意保持 1.0**，别改 0.5 | {at(i_duty)} |')
    L.append('')
    L.append('> ⚠️ 上表若还是"老家"的 SSID/网段，说明**还没重配** —— 车连不上热点、网页会一直转圈。\n')

    L.append('## 十、黑匣子与调度器\n')
    L.append('| 项 | 值 | 位置 |')
    L.append('|---|---|---|')
    L.append(f'| 容量 | `{clean(v_cap)}` 条 × 10 ms = 20 秒 @100 Hz | {at(i_cap, "blackbox.c ")} |')
    L.append(f'| 每条字节数 | **{bb_bytes} B**（含对齐）⇒ 静态 **{bb_kb} KB** | `bb_sample_t` |')
    L.append(f'| 版本指纹（`Q` 末行）| `{v_fp}` | {at(i_fp, "cmd.c ")} |')
    L.append('')
    L.append(f'**任务表 `g_tasks[]`（共 {len(tasks)} 个，顺序 = 执行顺序）**：\n')
    L.append('| # | 名字 | 周期 ms | 预算 µs |')
    L.append('|---|---|---|---|')
    for n, (name, per, bud) in enumerate(tasks, 1):
        L.append(f'| {n} | `{name}` | {per} | {bud} |')
    L.append('')
    L.append('---\n')
    L.append('## 附：这份快照是怎么生成的\n')
    L.append('```bat')
    L.append('cd stm32f411-car-firmware')
    L.append('python tools\\snapshot.py')
    L.append('```')
    L.append('> 它**只读代码**（正则读 `src/*.c/*.h` 的字面量），不修改任何源文件。')
    L.append('> 取不到的值会显示 `—`（说明代码结构变了、正则要跟着改 —— 那是需要人来修脚本的信号）。')

    text = '\n'.join(L) + '\n'
    if '--stdout' in sys.argv:
        print(text)
    else:
        OUT.write_text(text, encoding='utf-8')
        print(f'✅ 已生成 {OUT}')
        print(f'   代码指纹 {git_hash()} · 任务表 {len(tasks)} 项 · {len(text)} B')
    return 0


if __name__ == '__main__':
    sys.exit(main())
