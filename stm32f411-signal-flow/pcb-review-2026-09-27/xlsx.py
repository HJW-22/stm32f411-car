# -*- coding: utf-8 -*-
"""Minimal xlsx reader (no deps) - shared strings + first sheet."""
import zipfile, re, os

def col_to_idx(ref):
    m = re.match(r'([A-Z]+)(\d+)', ref)
    c = 0
    for ch in m.group(1):
        c = c * 26 + (ord(ch) - 64)
    return c - 1, int(m.group(2)) - 1

def read_xlsx(path, sheet_idx=0):
    z = zipfile.ZipFile(path)
    shared = []
    if 'xl/sharedStrings.xml' in z.namelist():
        s = z.read('xl/sharedStrings.xml').decode('utf-8', 'replace')
        for si in re.findall(r'<si>(.*?)</si>', s, re.S):
            txt = ''.join(re.findall(r'<t[^>]*>(.*?)</t>', si, re.S))
            txt = txt.replace('&amp;', '&').replace('&lt;', '<').replace('&gt;', '>').replace('&quot;', '"').replace('&#39;', "'")
            shared.append(txt)
    sheets = sorted([n for n in z.namelist() if re.match(r'xl/worksheets/sheet\d+\.xml$', n)],
                    key=lambda n: int(re.search(r'(\d+)', n).group(1)))
    data = z.read(sheets[sheet_idx]).decode('utf-8', 'replace')
    rows = {}
    maxc = 0
    for rm in re.finditer(r'<row[^>]*r="(\d+)"[^>]*>(.*?)</row>', data, re.S):
        rn = int(rm.group(1)) - 1
        cells = {}
        for cm in re.finditer(r'<c([^>]*)>(.*?)</c>|<c([^>]*)/>', rm.group(2), re.S):
            attrs = cm.group(1) or cm.group(3)
            body = cm.group(2) or ''
            ref = re.search(r'r="([A-Z]+\d+)"', attrs)
            if not ref:
                continue
            ci, _ = col_to_idx(ref.group(1))
            t = re.search(r't="([^"]+)"', attrs)
            v = re.search(r'<v>(.*?)</v>', body, re.S)
            isv = re.search(r'<is>(.*?)</is>', body, re.S)
            val = ''
            if t and t.group(1) == 's' and v:
                val = shared[int(v.group(1))]
            elif t and t.group(1) == 'inlineStr' and isv:
                val = ''.join(re.findall(r'<t[^>]*>(.*?)</t>', isv.group(1), re.S))
            elif v:
                val = v.group(1)
            cells[ci] = val
            maxc = max(maxc, ci)
        rows[rn] = cells
    n = (max(rows) + 1) if rows else 0
    return [[rows.get(r, {}).get(c, '') for c in range(maxc + 1)] for r in range(n)]
