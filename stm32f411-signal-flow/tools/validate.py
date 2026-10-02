import io, sys, re, os
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

OUT = r'C:\Users\16117\Desktop\stm32f411-signal-flow'
ID = r'[A-Za-z_][A-Za-z0-9_]*'
CONN = (r'(?:'
        r'--\s*(?:Q\s*)?-->'
        r'|--\s*Q\s*---'
        r'|---'
        r'|-.->'
        r'|-\.[ \t]*(?:Q[ \t]*)?\.->'
        r'|-\.[ \t]*Q[ \t]*\.-'
        r'|==\s*(?:Q\s*)?==>'
        r'|--\s*Q\s*==>'
        r')')
EDGE = re.compile(r'^%s(?:\s*\[.*?\])?\s*%s\s*(?:\|\s*Q\s*\|\s*)?(?:%s)(?:\s*\[.*?\])?\s*$'
                  % (ID, CONN, ID))
NODEDEF = re.compile(r'^%s(\[.*\]|\(.*\)|\{[^}]*\})?\s*(:::%s)?\s*$' % (ID, ID))
KEY = re.compile(r'^((flowchart|graph)\s+(LR|TD|TB|RL|BT)|subgraph\s+%s(\[.*\])?|end|classDef\s+%s\s+.*|class\s+.*|style\s+.*|linkStyle\s+.*|direction\s+\w+)$' % (ID, ID))


def strip_labels(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == '"':
            j = i + 1
            while j < len(s) and s[j] != '"':
                j += 1
            if j >= len(s):
                return None
            out.append('Q'); i = j + 1; continue
        out.append(s[i]); i += 1
    return ''.join(out)


def take_label(s):
    out, i, depth = [], 0, 0
    while i < len(s):
        ch = s[i]
        if ch in '[({':
            depth += 1
            if depth == 1:
                out.append('L')
            i += 1; continue
        if ch in '])}':
            depth -= 1
            if depth < 0:
                return None
            i += 1; continue
        if depth == 0:
            out.append(ch)
        i += 1
    return None if depth else ''.join(out)


allok = True
for name in sorted(os.listdir(OUT)):
    if not name.endswith('.md'):
        continue
    path = os.path.join(OUT, name)
    txt = open(path, encoding='utf-8').read()
    print('=' * 70)
    print('##', name)

    blocks = re.findall(r'```mermaid\n(.*?)```', txt, re.S)
    if not blocks:
        print('   （无 mermaid 块）')
    for bi, b in enumerate(blocks, 1):
        errs = []
        for ln, raw in enumerate(b.splitlines(), 1):
            s = raw.strip()
            if not s or s.startswith('%%'):
                continue
            s = re.sub(r':::%s' % ID, '', s).strip()
            if KEY.match(s):
                continue
            q = strip_labels(s)
            if q is None:
                errs.append('第%d行 引号不配对: %s' % (ln, s[:70])); continue
            q2 = take_label(q)
            if q2 is None:
                errs.append('第%d行 括号不配对: %s' % (ln, s[:70])); continue
            q3 = re.sub(r'\|\s*Q\s*\|', 'Q', q2.strip())
            if EDGE.match(q3) or NODEDEF.match(q3):
                continue
            errs.append('第%d行 结构不识别: %s' % (ln, s[:70]))
        if errs:
            allok = False
            print('   mermaid 块%d 有问题:' % bi)
            for e in errs:
                print('      [!]', e)
        else:
            print('   mermaid 块%d: OK（%d 行）' % (bi, len(b.strip().splitlines())))

    imgs = re.findall(r'!\[[^\]]*\]\(([^)]+)\)', txt)
    if imgs:
        print('   图片引用:')
        for p in imgs:
            full = os.path.join(OUT, p.replace('/', os.sep))
            ok = os.path.isfile(full)
            if not ok:
                allok = False
            print('      %s  %s' % ('OK ' if ok else '缺失', p))

    fences = txt.count('```')
    print('   代码围栏数: %d %s' % (fences, '（配对）' if fences % 2 == 0 else '（!! 不配对）'))
    if fences % 2:
        allok = False

print('=' * 70)
print('总结论:', '全部通过' if allok else '存在问题')
print()
print('== 交付目录 ==')
for root, dirs, files in os.walk(OUT):
    lvl = root.replace(OUT, '').count(os.sep)
    print('  ' * lvl + os.path.basename(root) + '/')
    for f in sorted(files):
        print('  ' * (lvl + 1) + '%-34s %8d B' % (f, os.path.getsize(os.path.join(root, f))))
