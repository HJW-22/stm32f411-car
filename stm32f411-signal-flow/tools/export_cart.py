# -*- coding: utf-8 -*-
"""把立创商城购物车导出（.xls）转成 data/立创购物车_2026-09-26.csv。

依赖：xlrd（读 .xls）。本项目其他脚本只用 openpyxl（.xlsx），.xls 需要 xlrd：
    python -m pip install --target <某目录> xlrd
    然后把该目录加进 sys.path / PYTHONPATH
"""
import io
import os
import sys
import csv

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

SRC = r'C:\Users\16117\Desktop\立创商城购物车详情.xls'
DST = r'C:\Users\16117\Desktop\stm32f411-signal-flow\data\立创购物车_2026-09-26.csv'


def main():
    import xlrd

    wb = xlrd.open_workbook(SRC)
    sh = wb.sheet_by_index(0)
    rows = []
    for r in range(sh.nrows):
        row = [str(sh.cell_value(r, c)).strip() for c in range(sh.ncols)]
        if r == 0:
            rows.append(row)
            continue
        if not row[1]:          # 商品编号为空 = 空行
            continue
        # 数量 / 单价 / 金额 去掉多余的 .0
        for i in (9, 10, 11):
            try:
                f = float(row[i])
                row[i] = ('%g' % f)
            except ValueError:
                pass
        rows.append(row)

    total = sum(float(r[11] or 0) for r in rows[1:])
    os.makedirs(os.path.dirname(DST), exist_ok=True)
    # utf-8-sig：Excel 直接双击不乱码
    with open(DST, 'w', encoding='utf-8-sig', newline='') as f:
        w = csv.writer(f)
        w.writerows(rows)
        w.writerow([])
        w.writerow(['合计', '', '', '', '', '', '', '', '', '', '', '%.2f' % total])

    print('sheet   :', sh.name)
    print('明细行   :', len(rows) - 1)
    print('合计金额 : ¥%.2f' % total)
    print('已写出   :', DST)


if __name__ == '__main__':
    main()
