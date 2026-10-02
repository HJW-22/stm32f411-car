# -*- coding: utf-8 -*-
"""Minimal but strict RS-274X (Gerber) + Excellon parser for EasyEDA Pro output."""
import re, math, os

class Ap:
    __slots__ = ('code', 'shape', 'params', 'w', 'h', 'hole')
    def __init__(self, code, shape, params):
        self.code = code
        self.shape = shape
        self.params = params
        if shape == 'C':
            self.w = self.h = params[0]
        elif shape in ('R', 'O'):
            self.w, self.h = params[0], params[1]
        elif shape == 'P':
            self.w = self.h = 2 * params[0]
        else:
            self.w = self.h = params[0] if params else 0.0
        self.hole = params[-1] if (shape == 'C' and len(params) > 1) else 0.0

    def bbox(self, x, y):
        return (x - self.w / 2.0, y - self.h / 2.0, x + self.w / 2.0, y + self.h / 2.0)

    def __repr__(self):
        return "<Ap %s %s>" % (self.code, self.params)


class Gerber:
    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(path)
        self.timestamp = None
        self.copper_areas = None
        self.layer = None
        self.apertures = {}
        self.flashes = []          # (x, y, apcode)
        self.draws = []            # (x1,y1,x2,y2,width)
        self.arcs = []             # (x1,y1,x2,y2,cx,cy,ccw,width)
        self.regions = []          # list of vertex lists (closed polygons)
        self.bbox = None
        self._parse()

    # ---------- helpers ----------
    @staticmethod
    def _coord(tok, div):
        sign = -1 if tok.startswith('-') else 1
        t = tok.lstrip('+-')
        return sign * int(t) / div

    def _parse(self):
        with open(self.path, 'r', encoding='utf-8', errors='replace') as f:
            data = f.read()
        # header comments
        m = re.search(r'G04 Layer:\s*([^*]*)\*', data)
        if m: self.layer = m.group(1).strip()
        m = re.search(r'G04 EasyEDA Pro v[\d.]+,([^*]*)\*', data)
        if m: self.timestamp = m.group(1).strip()
        m = re.search(r'G04 Copper Areas:\s*(\d+)', data)
        if m: self.copper_areas = int(m.group(1))

        div = 100000.0
        m = re.search(r'%FSLAX(\d)(\d)Y(\d)(\d)\*%', data)
        if m:
            div = float(10 ** int(m.group(2)))

        # aperture definitions
        for am in re.finditer(r'%ADD(\d+)([A-Z]+),([^*%]*)\*%', data):
            code = 'D' + am.group(1)
            shape = am.group(2)
            params = [float(p) for p in am.group(3).split('X') if p.strip() != '']
            self.apertures[code] = Ap(code, shape, params)

        # strip extended commands and comments, then walk the command stream
        body = re.sub(r'%[^%]*%', '\n', data)
        body = re.sub(r'G04[^*]*\*', '\n', body)

        cur_ap = None
        x = y = 0.0
        interp = 1
        in_region = False
        region_pts = []
        cur_arc = None

        toks = re.findall(r'([A-Za-z])([^A-Za-z%*]*)\*|\*', body)
        # simpler: split into statements
        stmts = [s.strip() for s in body.split('*') if s.strip()]
        for s in stmts:
            s = s.strip()
            if not s:
                continue
            # possibly multiple commands jammed: handle G-codes / D-codes / coords
            for cmd in re.findall(r'(?:G\d+|[XYIJ]\-?\d+|D0[123]|M\d+)+', s):
                pass
            # tokenise
            parts = re.findall(r'G\d{1,2}|M\d{1,2}|D\d{1,3}|[XYIJ]-?\d+', s)
            gs = [p for p in parts if p.startswith('G')]
            ds = [p for p in parts if p.startswith('D') and len(p) >= 2 and not p.startswith('D0')]
            dops = [p for p in parts if p in ('D01', 'D02', 'D03')]
            coords = {}
            for p in parts:
                if p[0] in 'XYIJ':
                    coords[p[0]] = self._coord(p[1:], div)
            for g in gs:
                gi = int(g[1:])
                if gi == 1: interp = 1
                elif gi == 2: interp = 2
                elif gi == 3: interp = 3
                elif gi == 36:
                    in_region = True; region_pts = []
                elif gi == 37:
                    in_region = False
                    if len(region_pts) >= 3:
                        self.regions.append(region_pts)
                    region_pts = []
                elif gi == 74: pass
                elif gi == 75: pass
            if ds:
                cur_ap = ds[-1]
                continue
            nx = coords.get('X', x)
            ny = coords.get('Y', y)
            i = coords.get('I', 0.0)
            j = coords.get('J', 0.0)
            op = dops[-1] if dops else None

            if op == 'D03':
                self.flashes.append((nx, ny, cur_ap))
                if in_region:
                    region_pts.append((nx, ny))
            elif op == 'D02':
                if in_region and len(region_pts) >= 3:
                    self.regions.append(region_pts)
                region_pts = [(nx, ny)] if in_region else []
                if in_region: region_pts = []
            elif op == 'D01':
                w = self.apertures[cur_ap].w if cur_ap in self.apertures else 0.0
                if interp == 1:
                    self.draws.append((x, y, nx, ny, w))
                    if in_region:
                        if not region_pts: region_pts.append((x, y))
                        region_pts.append((nx, ny))
                else:
                    cx, cy = x + i, y + j
                    self.arcs.append((x, y, nx, ny, cx, cy, interp == 3, w))
                    if in_region:
                        if not region_pts: region_pts.append((x, y))
                        region_pts.append((nx, ny))
            x, y = nx, ny

        xs = []; ys = []
        for (fx, fy, ac) in self.flashes:
            ap = self.apertures.get(ac)
            if not ap: continue
            b = ap.bbox(fx, fy)
            xs += [b[0], b[2]]; ys += [b[1], b[3]]
        for (x1, y1, x2, y2, w) in self.draws:
            xs += [x1 - w / 2, x2 + w / 2]; ys += [y1 - w / 2, y2 + w / 2]
        for poly in self.regions:
            for (px, py) in poly:
                xs.append(px); ys.append(py)
        if xs:
            self.bbox = (min(xs), min(ys), max(xs), max(ys))

    # ---------- queries ----------
    def flash_at(self, x, y, tol=0.01):
        out = []
        for (fx, fy, ac) in self.flashes:
            if abs(fx - x) <= tol and abs(fy - y) <= tol:
                out.append((fx, fy, ac, self.apertures.get(ac)))
        return out

    def trace_stats(self):
        """returns dict width_mm -> (count, total_len_mm)"""
        st = {}
        for (x1, y1, x2, y2, w) in self.draws:
            L = math.hypot(x2 - x1, y2 - y1)
            k = round(w, 4)
            c, t = st.get(k, (0, 0.0))
            st[k] = (c + 1, t + L)
        return st


class Drill:
    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(path)
        self.tools = {}     # code -> diameter mm
        self.holes = []     # (x, y, dia, tool)
        self.timestamp = None
        self._parse()

    def _parse(self):
        with open(self.path, 'r', encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
        for ln in lines:
            m = re.match(r';EasyEDA Pro v[\d.]+,([\d\- :]+)', ln)
            if m: self.timestamp = m.group(1).strip()
        cur = None
        div = 100000.0
        in_header = False
        for ln in lines:
            s = ln.strip()
            if s.startswith('M48'):
                in_header = True; continue
            if s.startswith('METRIC'):
                m = re.search(r'(\d+)\.(\d+)', s)
                if m: div = float('1' + '0' * int(m.group(2)))
                continue
            if s.startswith('%') or s == 'M30':
                in_header = False; continue
            if s.startswith(';') or not s:
                continue
            m = re.match(r'^T(\d+)C([\d.]+)$', s)
            if m:
                self.tools['T' + m.group(1)] = float(m.group(2)); continue
            m = re.match(r'^T(\d+)$', s)
            if m:
                cur = 'T' + m.group(1); continue
            m = re.match(r'^X(-?[\d.]+)Y(-?[\d.]+)', s)
            if m and cur:
                # EasyEDA writes explicit decimal points -> parse as float directly
                x = float(m.group(1))
                y = float(m.group(2))
                self.holes.append((x, y, self.tools.get(cur, 0.0), cur))
        return

    def by_tool(self):
        d = {}
        for (x, y, dia, t) in self.holes:
            d.setdefault(t, []).append((x, y, dia))
        return d
