"""lf.py —— 把文件在 CRLF / LF 之间整体转换（只动行尾，不动内容）。

为什么需要：
    这个仓库的 .c/.md 都是 **CRLF**，而 DSH 的 edit 工具按 LF 送字面量 ⇒
    多行 edit 永远匹配不上（ContentNotFound）。手工写的 Python 补丁脚本又要
    套一层引号转义，更容易出错。
    做法：先把文件转成 LF → 用 edit 工具改 → 再转回 CRLF → 校验。

用法：
    python tools/lf.py to-lf  src/cmd.c [更多文件...]
    python tools/lf.py to-crlf src/cmd.c [更多文件...]

⚠️ 只改行尾字节；UTF-8 内容逐字节保留（不重新编码）。
"""
import sys as _sys
try:  # 🔴 2026-10-10 UTF-8 兜底：本机 Python 3.12 stdout=GBK，打 emoji 会 UnicodeEncodeError 直接崩；不能再依赖 PYTHONUTF8 环境变量（本机没设）
    _sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    _sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import sys


def convert(path: str, target: bytes) -> tuple[int, int]:
    b = open(path, 'rb').read()
    if target == b'\n':
        out = b.replace(b'\r\n', b'\n')
    else:
        out = b.replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
    n_old = b.count(b'\r\n')
    n_new = out.count(b'\r\n')
    open(path, 'wb').write(out)
    return n_old, n_new


def main() -> int:
    if len(sys.argv) < 3 or sys.argv[1] not in ('to-lf', 'to-crlf'):
        print(__doc__)
        return 2
    target = b'\n' if sys.argv[1] == 'to-lf' else b'\r\n'
    for path in sys.argv[2:]:
        a, c = convert(path, target)
        print(f'  {path}: CRLF {a} -> {c}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
