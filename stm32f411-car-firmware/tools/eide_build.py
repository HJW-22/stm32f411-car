#!/usr/bin/env python3
"""
eide_build.py —— 🔴 **复刻 EIDE 的构建**，命令行跑，支持增量

为什么要它（2026-10-04）：
    · 用户在 EIDE 里点构建要切窗口、慢；而 AI 调不了 EIDE 的 GUI
    · 我先前自己写的 `build.ps1` 用的是**另一套工具链**（xpack GCC 15.2.1）
      且**全量编 56 个文件**，约 40 秒 —— 已删除
    · 但 EIDE 把它自己的一切都留在磁盘上了，**可以完整复刻**：
        build/Debug/compile_commands.json  → 每个文件的完整编译命令
        build/Debug/<name>.lnp             → 链接参数
        build/Debug/.obj/                  → 中间产物（增量靠它）

怎么复刻（关键：**用 EIDE 自己生成的命令，不自己拼参数**）：
    1. 读 compile_commands.json，对每个条目
    2. 若 .o 不存在、或 源文件/头文件 比 .o 新 → 重新编译
    3. 全部编完后，用 .lnp 链接
    ⇒ 编译器、include、define、浮点 ABI（softfp）**全部和 EIDE 一致**

用法：
    python tools/eide_build.py            # 增量构建（只编改动过的）
    python tools/eide_build.py --all      # 全量重建
    python tools/eide_build.py --check    # 只报"哪些要重编"，不真编

⚠️ 前提：`.eide/eide.yml` 里的配置**没变过**。若你改了 EIDE 的工程设置
   （加文件、改 include），要先在 EIDE 里构建一次，让它重新生成
   compile_commands.json —— 这个脚本只读它、不生成它。
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

# 🔴 2026-10-10：本机（台式机）Python 3.12 的 stdout 编码是 **GBK（cp936）**，
#   而本脚本要打 ✅ / ❌ / ➜ 这些字符 ⇒ 直接 `UnicodeEncodeError` 崩掉（不是乱码，是崩）。
#   原来靠用户级环境变量 `PYTHONUTF8=1`，但那**在这台机器上没有设**（实测 `$env:PYTHONUTF8` 为空），
#   而且 DSH 每次起 python 都是新进程，指望外部变量不可靠 ⇒ 在脚本里自己兜住。
#   为什么必须放最前面：错误信息本身也要能打出来，否则"崩了还看不到原因"。
try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)                      # stm32f411-car-firmware
DBG = os.path.join(ROOT, 'build', 'Debug')
CC_JSON = os.path.join(DBG, 'compile_commands.json')
LNP = os.path.join(DBG, 'stm32f411-car-firmware.lnp')


SRC = os.path.join(ROOT, 'src')


# ---------------------------------------------------------------- 找编译器
# 🔴 2026-10-10 修：原来这里**写死** `~/.eide/tools/gcc_arm/bin/arm-none-eabi-gcc.exe`，
#   而换到这台台式机之后那个目录**不存在**（`~/.eide/tools` 是空的）⇒
#   命令行构建直接 `❌ 找不到 EIDE 的 gcc` 退出。用户侧的体感就是
#   "命令行构建是坏的，只能回到 EIDE 点两下"，而 EIDE 自己一直是好的
#   —— 因为 EIDE 有它自己的工具链设置，压根不看这个路径。
#   实测这台机器上 EIDE 真正用的是：
#       %USERPROFILE%\.embedded\tools\xpack-arm-none-eabi-gcc-15.2.1-1.1
#   （证据：build/Debug/compiler.log 第 3 行 "GCC 15.2.1 20251203"，
#     且链接命令里的路径就是它。）
#   ⇒ 改成"按顺序找第一个存在的"，并把旧路径留着兼容别的机器。
GCC_CANDIDATES = [
    # ① EIDE 自带工具链（老机器上 ~/.eide/tools/gcc_arm 是指向 ② 的 junction）
    os.path.join(os.path.expanduser('~'), '.eide', 'tools', 'gcc_arm', 'bin',
                 'arm-none-eabi-gcc.exe'),
    # ② xpack 装法（本机就是走这条）
    os.path.join(os.path.expanduser('~'), '.embedded', 'tools',
                 'xpack-arm-none-eabi-gcc-15.2.1-1.1', 'bin', 'arm-none-eabi-gcc.exe'),
]


def _glob_embedded_gcc():
    """兜底：~/.embedded/tools/ 下不管装的哪个 xpack 版本，都扫出来。"""
    pat = os.path.join(os.path.expanduser('~'), '.embedded', 'tools',
                       'xpack-arm-none-eabi-gcc-*', 'bin', 'arm-none-eabi-gcc.exe')
    return sorted(glob.glob(pat))


def find_gcc():
    """返回第一个存在的 arm-none-eabi-gcc；找不到返回 None。

    ⚠️ 这里**不自己决定用哪个编译器** —— 真正的编译命令是从 EIDE 生成的
    `compile_commands.json` 里逐条读出来的（见 load_cmds），链接命令来自 `.lnp`。
    本函数只负责"把链接器那份 exe 找出来"，不参与参数拼装。
    """
    for p in GCC_CANDIDATES + _glob_embedded_gcc():
        if os.path.isfile(p):
            return p
    return None


def load_cmds():
    """读 EIDE 生成的编译命令清单。

    🔴 2026-10-04 补：**自动发现清单里还没有的 .c**。
       为什么需要：`compile_commands.json` 是 EIDE 点构建时生成的；
       我新加了 `src/odom.c`，EIDE 还没跑过 ⇒ 清单里没有它 ⇒ 链接会
       `undefined reference`。而 EIDE 的 `srcDirs: - src` 是**整目录扫**的，
       所以"目录里存在但清单里没有"就等于"EIDE 下次构建会编它"。
       ⇒ 这里拿同目录已有条目的命令行当模板，把 `-o` 和源文件换掉即可
         （include / define / 浮点 ABI 全一致，不会编出 ABI 不同的目标文件）。

    返回 (cmds, 新增条目列表)；新增条目的 .o 要额外加进链接命令。
    """
    if not os.path.isfile(CC_JSON):
        print(f'❌ 找不到 {CC_JSON}')
        print('   先在 EIDE 里构建一次，让它生成这个文件。')
        sys.exit(1)
    with open(CC_JSON, encoding='utf-8') as f:
        cmds = json.load(f)

    have = set()
    template = {}
    for e in cmds:
        f_abs = os.path.normcase(os.path.normpath(
            e['file'] if os.path.isabs(e['file']) else os.path.join(e['directory'], e['file'])))
        have.add(f_abs)
        template.setdefault(os.path.dirname(f_abs).lower(), e)

    added = []
    for root, _dirs, files in os.walk(SRC):
        for fn in sorted(files):
            if not fn.endswith('.c'):
                continue
            full = os.path.normcase(os.path.normpath(os.path.join(root, fn)))
            if full in have:
                continue
            tpl = template.get(os.path.dirname(full).lower()) or cmds[0]
            rel_src = os.path.relpath(os.path.join(root, fn), ROOT).replace('\\', '/')
            rel_out = 'build/Debug/.obj/' + rel_src[:-2] + '.o'   # .c → .o，与 EIDE 同构
            cmd = tpl['command'].replace(tpl['file'], rel_src).replace(out_path(tpl), './' + rel_out)
            entry = {'directory': tpl['directory'], 'file': rel_src, 'command': cmd}
            cmds.append(entry)
            added.append(entry)
            print(f'  ➕ 清单里没有、自动加入: {rel_src}')
    return cmds, added


def missing_from_link(link_args):
    """🔴 找出"link_args 里没提到的目标文件"，返回它们要插入的路径列表。

    为什么需要：`compile_commands.json` 和 `.lnp` 都是 **EIDE 点构建时生成的**。
    我新加 `src/odom.c` 之后 EIDE 还没跑过 ⇒ 两个文件里都没有它 ⇒
    `undefined reference to 'odom_left_mm'`。
    EIDE 的 `srcDirs: - src` 是整目录扫的，所以下次 EIDE 构建会自动带上它；
    在那之前这里兜底，新文件也能立刻编、立刻烧。

    ⚠️ 判据我**连续踩了两次**，写清楚免得再犯：
       第一版用 `os.path.normcase(os.path.normpath(...))` 比较 ——
       链接命令里是 `./build/Debug/.obj/src/x.o`（**正斜杠**），
       `normpath` 在 Windows 上产出**反斜杠** ⇒ 一个都对不上 ⇒
       把已有的 21 个 src 目标文件全判成"缺"，重复加进去 ⇒ 链接失败。
       第二版改成"目标文件在磁盘上存不存在" —— 又漏了"存在但没进命令"的情况。
       ⇒ 现在：**统一转成小写正斜杠再比字符串**，不比文件系统。
    """
    link_txt = ' '.join(link_args).replace('\\', '/').lower()
    out = []
    for root, _dirs, files in os.walk(SRC):
        for fn in sorted(files):
            if not fn.endswith('.c'):
                continue
            rel = os.path.relpath(os.path.join(root, fn), ROOT).replace('\\', '/')
            rel_obj = 'build/Debug/.obj/' + rel[:-2] + '.o'
            if rel_obj.lower() not in link_txt:
                out.append('./' + rel_obj)
    return out


def patch_lnp_objects():
    """把缺的目标文件补进 .lnp（原文件备份为 .lnp.bak）。

    ⚠️ `.lnp` 最后一行长这样：`./.../turn.o -lm`
       ⇒ 新目标文件必须插在 **`-lm` 之前**，不能直接追加到文件尾。
    """
    lines = open(LNP, encoding='utf-8', errors='replace').read().splitlines()
    missing = missing_from_link(lines)
    if not missing:
        return []
    shutil.copy2(LNP, LNP + '.bak')
    done = False
    out = []
    for l in lines:
        if (not done) and ('-lm' in l):
            out.append(l.replace('-lm', ' '.join(missing) + ' -lm'))
            done = True
        else:
            out.append(l)
    if not done:                      # 没有 -lm 就追加到最后一行
        out[-1] = out[-1] + ' ' + ' '.join(missing)
    with open(LNP, 'w', encoding='utf-8', newline='') as f:
        f.write('\n'.join(out) + '\n')
    return missing


def out_path(entry):
    """从编译命令里抠出 -o 的输出路径"""
    cmd = entry['command']
    toks = cmd.split()
    for i, t in enumerate(toks):
        if t == '-o' and i + 1 < len(toks):
            return toks[i + 1]
    return None


def deps_from_dfile(out_abs):
    r"""🔴 从 -MMD 生成的 .d 文件里读真实依赖。

    ⚠️ 2026-10-04 踩过：第一版我"扫 include 目录下所有 .h"来判断是否需要重编，
       结果**57 个文件全被判成要重编** —— 那不是增量，白费时间。
       EIDE 的编译命令本来就带 `-MMD`，会生成 `.d`（GCC 标准依赖文件），
       格式：  build/.../x.o: src/x.c src/board.h \
                    src/other.h
       ⇒ 直接读它，只跟**真的被 include 的头**比时间。

    解 .d 的规则：去掉 "目标:"，把续行符（反斜杠 + 换行）拼起来，剩下的都是依赖路径。
    路径可能是相对的（相对 entry['directory']）也可能是绝对的。
    """
    dfile = os.path.splitext(out_abs)[0] + '.d'
    if not os.path.isfile(dfile):
        return None                       # 没有 .d ⇒ 调用方退回"保守判断"
    try:
        with open(dfile, encoding='utf-8', errors='replace') as f:
            txt = f.read()
    except OSError:
        return None
    txt = txt.replace('\\\n', ' ').replace('\\\r\n', ' ')
    if ':' not in txt:
        return None
    _, _, rest = txt.partition(':')
    deps = [t for t in rest.split() if t and not t.startswith('-')]
    out = []
    for d in deps:
        p = d if os.path.isabs(d) else os.path.join(ROOT, d)
        out.append(os.path.normpath(p))
    return out


def needs_build(entry, force):
    src = entry['file']
    op = out_path(entry)
    if not op:
        return False, 'no -o'
    op_abs = op if os.path.isabs(op) else os.path.normpath(os.path.join(ROOT, op.lstrip('./')))
    if force or not os.path.isfile(op_abs):
        return True, 'missing'

    if not os.path.isfile(src):
        # 汇编文件（startup_*.s）没有 .d，按源文件时间判
        return (not os.path.isfile(op_abs)) or (os.path.getmtime(src) > os.path.getmtime(op_abs)), 'asm'

    deps = deps_from_dfile(op_abs)
    if deps is None:
        # 没有 .d：保守——只看源文件本身（不扫目录，避免"全部重编"）
        return os.path.getmtime(src) > os.path.getmtime(op_abs), 'no .d'

    t_out = os.path.getmtime(op_abs)
    for d in deps:
        try:
            if os.path.isfile(d) and os.path.getmtime(d) > t_out:
                return True, os.path.relpath(d, ROOT)
        except OSError:
            pass
    return False, 'up to date'


def compile_one(entry):
    r = subprocess.run(entry['command'], shell=True, cwd=entry['directory'],
                       capture_output=True, text=True, errors='replace')
    return entry['file'], r.returncode, (r.stdout or '') + (r.stderr or '')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--all', action='store_true', help='全量重建')
    ap.add_argument('--check', action='store_true', help='只报要重编的文件')
    ap.add_argument('--link-only', action='store_true',
                    help='跳过编译，只重新链接（改了 .lnp 或只想重链时用）')
    args = ap.parse_args()

    cmds, added = load_cmds()
    todo = []
    for e in cmds:
        need, why = needs_build(e, args.all)
        if need:
            todo.append((e, why))

    print(f'EIDE 构建复刻 · 共 {len(cmds)} 个文件')
    print(f'  需要重编: {len(todo)}')
    for e, why in todo:
        print(f'    {os.path.relpath(e["file"], ROOT)}  ({why})')
    if args.check:
        if not todo:
            print('  ✅ 全部是最新的')
        return 0
    if not todo and not args.link_only:
        print('  ✅ 全部是最新的（要强制重链加 --link-only）')
        return 0
    if args.link_only:
        print('  （--link-only：跳过编译，直接重链）')

    print()
    t0 = time.time()
    failed = []
    with ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 4)) as ex:
        for i, (src, rc, log) in enumerate(ex.map(compile_one, [e for e, _ in todo]), 1):
            name = os.path.relpath(src, ROOT)
            if rc != 0:
                failed.append((name, log))
                print(f'  🔴 [{i}/{len(todo)}] {name}')
            else:
                warn = log.count('warning:')
                print(f'  ✅ [{i}/{len(todo)}] {name}' + (f'  ({warn} 警告)' if warn else ''))
    t_cc = time.time() - t0

    if failed:
        print()
        for name, log in failed[:5]:
            print(f'--- {name} ---')
            for ln in log.splitlines():
                if 'error' in ln or 'Error' in ln:
                    print('   ' + ln.strip()[:160])
        print(f'\n❌ 编译失败 {len(failed)} 个，不链接')
        return 1

    print(f'\n编译完成，{t_cc:.1f} 秒。链接 …')

    # 🔴 把"链接命令里缺的目标文件"补进 .lnp（比如新加的 src/odom.c）。
    #    为什么必须**改文件**而不是只改内存里的 link_args：
    #    这个函数在编译前就要知道最终目标文件清单，而链接用的是 .lnp ——
    #    内存里加一次、下次构建又丢，等于每次都得记得手工修。
    patched = patch_lnp_objects()
    for m in patched:
        print(f'   + 补进 .lnp: {m}')
    with open(LNP, encoding='utf-8', errors='replace') as f:
        link_args = f.read().split()

    gcc = find_gcc()
    if not gcc:
        print('❌ 找不到 arm-none-eabi-gcc。找过这些地方：')
        for p in GCC_CANDIDATES:
            print(f'     {p}')
        print('   ⇒ 在 EIDE 里点一次"构建"，它会重新生成 compile_commands.json；')
        print('     若 EIDE 用的是别处的工具链，把那个路径加进本脚本的 GCC_CANDIDATES。')
        return 1
    t1 = time.time()
    r = subprocess.run([gcc] + link_args, cwd=ROOT, capture_output=True,
                       text=True, errors='replace')
    out = (r.stdout or '') + (r.stderr or '')
    for ln in out.splitlines():
        if 'region' in ln.lower() or 'error' in ln.lower() or 'undefined' in ln.lower():
            print('   ' + ln.strip()[:160])
    if r.returncode != 0:
        print('❌ 链接失败')
        for ln in out.splitlines()[-15:]:
            print('   ' + ln.strip()[:160])
        return 1

    elf = os.path.join(DBG, 'stm32f411-car-firmware.elf')
    print(f'✅ 链接成功（{time.time()-t1:.1f} 秒，总 {time.time()-t0:.1f} 秒）')
    print(f'   {elf}')
    print('   注：本脚本产出的 elf 与 EIDE 点构建**等价**（同一套编译/链接命令）')
    return 0


if __name__ == '__main__':
    sys.exit(main())
