#!/usr/bin/env python3
"""doc_lint.py —— 活跃文档的"不该再出现"体检（防止噪声回流）

由来：2026-10-04/05 清过一轮文档噪声（过期状态、自相矛盾、旧数字、作废编号）。
这份脚本把那些**已经修掉的坑**写成规则，以后改完文档跑一遍，防止它们悄悄长回来。

只查**活跃/参考**文档 —— 自动跳过：
  · 归档/ 与任何 _archive/（纪律：归档不动，不参与检查）
  · 状态行写着 ⚫ 冻结 / ❌ 作废 的文件（记录/ 与归档件属于这类）
  · 资料/（外部资料）· stm32f411-car-firmware/drivers/（厂商代码）· node_modules

用法：python doc_lint.py        （干净退 0；有命中退 1，逐条列出文件:行号）
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SKIP_DIRS = {'归档', '_archive', '资料', 'drivers', 'node_modules', '.git', '.tmp', '.pylibs'}

# (正则, 说明, 允许的"解释性"上下文关键词 —— 行里出现任一就不算命中)
RULES = [
    (r'唯一阻塞项', '「车走不动」已结案，不该再写成"唯一阻塞项"', []),
    (r'卡在「?车走不动」?', '"卡在车走不动"已过期', []),
    (r'\|\s*阻塞\s*\|\s*🔴', '进度表里"阻塞"不该还是红灯', []),
    (r'wifi_config\.h:53', 'CMD_DUTY_MAX 在 wifi_config.h:96，不是 :53', []),
    (r'\|\s*行数\s*\|', '源码表别再写行数（一改就漂）', ['你的文件']),
    (r'gcc 15\.2\.1', '构建用的是 EIDE 自带 GCC 10.2.1（15.2.1 只用于 GDB）', ['只用在', '只用于']),
    (r'9\.9 V 低压告警', '9.9V 告警代码里并不存在', ['没有', '不存在', '待补', '未实现', '只在文档']),
    (r'发 I C', '零偏标定是 J C，不是 I C', ['错', '并不存在', '真命令']),
    (r'(?<![A-Za-z0-9])S3(?![A-Za-z0-9])', 'S 编号已作废，别再用它做引用', ['作废', '历史', '只作']),
    (r'^\| `F <kHz>`', 'F 的真命令是 `F P <kHz>`', []),
    (r'325 条.*完整清单', '台账不是 325 条（325 只是去重前的原始抽取数）', ['去重前']),
]


def active_docs():
    out = []
    for p in ROOT.rglob('*.md'):
        parts = set(p.relative_to(ROOT).parts)
        if parts & SKIP_DIRS:
            continue
        try:
            head = p.read_text(encoding='utf-8', errors='replace')[:600]
        except OSError:
            continue
        if '⚫ 冻结' in head or '❌ 作废' in head:
            continue
        out.append(p)
    return sorted(out)


def main():
    docs = active_docs()
    hits = []
    for p in docs:
        rel = p.relative_to(ROOT).as_posix()
        for i, line in enumerate(p.read_text(encoding='utf-8', errors='replace').splitlines(), 1):
            for pat, why, allow in RULES:
                if re.search(pat, line) and not any(a in line for a in allow):
                    hits.append((rel, i, why, line.strip()[:100]))

    print(f'doc_lint：检查 {len(docs)} 份活跃文档 × {len(RULES)} 条规则')
    if not hits:
        print('✅ 干净：那些修过的坑没有回流。')
        return 0
    print(f'\n⚠️ {len(hits)} 处命中：\n')
    for rel, i, why, line in hits:
        print(f'  {rel}:{i}  {why}\n      {line}')
    return 1


if __name__ == '__main__':
    sys.exit(main())
