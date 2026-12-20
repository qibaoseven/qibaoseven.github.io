#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""由 KiCad 板文本直接导出 JLCPCB 可上传的 Gerber RS-274X + Excellon 钻孔与 zip。"""
import os, math, zipfile, shutil
import board_text as bt

BOARD = 'OpenStu_v11_revAH_extreme30.kicad_pcb'
PREFIX = 'OpenStu_RevAH_extreme30'
OUTDIR = 'jlcpcb_' + PREFIX
ZIP = PREFIX + '_JLCPCB.zip'
BH = 100.0  # board height; Gerber Y 向上：Yg = 100 - y

b = bt.Board(BOARD)

def F(lst, key):
    return [x for x in lst if isinstance(x, list) and x and x[0] == key]
def F1(lst, key):
    r = F(lst, key); return r[0] if r else None
def n(s): return float(s)

def C(v):
    return int(round(v * 1e6))

def rot_pt(x, y, deg):
    a = math.radians(deg % 360.0)
    c, s = math.cos(a), math.sin(a)
    return (x * c + y * s, -x * s + y * c)

def fp_transform(fx, fy, frot, lx, ly):
    dx, dy = rot_pt(lx, ly, frot)
    return fx + dx, fy + dy

class Gerber:
    def __init__(self, filefunc, polarity='Positive'):
        self.filefunc = filefunc
        self.polarity = polarity
        self.ops = []
        self.aps = {}
        self.next_d = 11
        self.cur_ap = None
        self.ensure_ap(0.10)  # D10 dummy / hairline

    def ensure_ap(self, width):
        key = ('C', round(width, 4))
        if key not in self.aps:
            self.aps[key] = self.next_d; self.next_d += 1
        return self.aps[key]

    def sel(self, d):
        if self.cur_ap != d:
            self.ops.append('D%d*' % d); self.cur_ap = d

    def line(self, x1, y1, x2, y2, width):
        d = self.ensure_ap(width)
        self.sel(d)
        self.ops.append('X%dY%dD02*' % (C(x1), C(BH - y1)))
        self.ops.append('X%dY%dD01*' % (C(x2), C(BH - y2)))

    def flash(self, x, y, diam):
        d = self.ensure_ap(diam)
        self.sel(d)
        self.ops.append('X%dY%dD03*' % (C(x), C(BH - y)))

    def region(self, pts):
        if len(pts) < 3: return
        self.ops.append('G36*')
        x0, y0 = pts[0]
        self.ops.append('X%dY%dD02*' % (C(x0), C(BH - y0)))
        for x, y in pts[1:]:
            self.ops.append('X%dY%dD01*' % (C(x), C(BH - y)))
        self.ops.append('X%dY%dD01*' % (C(x0), C(BH - y0)))
        self.ops.append('G37*')

    def write(self, path):
        # ensure D10 exists even if no drawing
        lines = [
            'G04 OpenStu v11 RevAH extreme30 Gerber*',
            'G04 Generated for JLCPCB upload*',
            '%FSLAX46Y46*%',
            '%MOMM*%',
            '%TF.GenerationSoftware,OpenStu,export_jlcpcb,1.0*%',
            '%%TF.FileFunction,%s*%%' % self.filefunc,
            '%%TF.FilePolarity,%s*%%' % self.polarity,
        ]
        # aperture defs sorted by D code
        for key, d in sorted(self.aps.items(), key=lambda kv: kv[1]):
            tp, w = key
            lines.append('%%ADD%dC,%.4f*%%' % (d, w))
        lines += ['%LPD*%', 'G01*']
        # 选一个默认光圈，保证所有区域 D01 都处在已选光圈状态下
        dummy_d = self.aps[sorted(self.aps.items(), key=lambda kv: kv[1])[0][0]]
        lines.append('D%d*' % dummy_d)
        lines += self.ops
        lines.append('M02*')
        open(path, 'w', encoding='ascii', errors='replace').write('\n'.join(lines) + '\n')

# 焊盘多边形
def circle_pts(r, seg=32):
    return [(r*math.cos(2*math.pi*i/seg), r*math.sin(2*math.pi*i/seg)) for i in range(seg)]

def rounded_rect_pts(w, h, r, seg=6):
    r = max(0.0, min(r, w/2.0, h/2.0))
    if r < 1e-6:
        return [(-w/2,-h/2),(w/2,-h/2),(w/2,h/2),(-w/2,h/2)]
    pts = []
    # 从右上角开始，顺时针；y 向下
    for cx, cy, a0, a1 in [
        ( w/2-r, -h/2+r, -90, 0),
        ( w/2-r,  h/2-r, 0, 90),
        (-w/2+r,  h/2-r, 90, 180),
        (-w/2+r, -h/2+r, 180, 270),
    ]:
        for i in range(seg+1):
            a = math.radians(a0 + (a1-a0)*i/seg)
            pts.append((cx + r*math.cos(a), cy + r*math.sin(a)))
    return pts

def oval_pts(w, h, seg=12):
    if w == h: return circle_pts(w/2, 32)
    if w < h:
        pts = oval_pts(h, w, seg)
        return [(y, x) for x, y in pts]
    r = h/2.0; a = w/2.0 - r
    pts = []
    # 右侧半圆 -90..90，左侧 90..270
    for i in range(seg+1):
        ang = math.radians(-90 + 180*i/seg)
        pts.append((a + r*math.cos(ang), r*math.sin(ang)))
    for i in range(seg+1):
        ang = math.radians(90 + 180*i/seg)
        pts.append((-a + r*math.cos(ang), r*math.sin(ang)))
    return pts

def pad_pts(shape, w, h, rratio, cx, cy, deg):
    if shape == 'circle':
        local = circle_pts(w/2.0, 32)
    elif shape == 'oval':
        local = oval_pts(w, h)
    elif shape == 'roundrect':
        local = rounded_rect_pts(w, h, rratio * min(w, h))
    else:
        local = [(-w/2,-h/2),(w/2,-h/2),(w/2,h/2),(-w/2,h/2)]
    out = []
    a = math.radians(deg % 360.0)
    c, s = math.cos(a), math.sin(a)
    for x, y in local:
        dx = x*c + y*s; dy = -x*s + y*c
        out.append((cx + dx, cy + dy))
    return out

# ---------- 层 Gerber 初始化 ----------
layers = {
    'F.Cu': Gerber('Copper,L1,Top'),
    'In1.Cu': Gerber('Copper,L2,Inr'),
    'In2.Cu': Gerber('Copper,L3,Inr'),
    'B.Cu': Gerber('Copper,L4,Bot'),
    'F.Mask': Gerber('Soldermask,Top'),
    'B.Mask': Gerber('Soldermask,Bot'),
    'F.Paste': Gerber('Paste,Top'),
    'B.Paste': Gerber('Paste,Bot'),
    'F.SilkS': Gerber('Legend,Top'),
    'B.SilkS': Gerber('Legend,Bot'),
    'Edge.Cuts': Gerber('Profile,NP'),
}

# 走线
for t in b.tracks:
    layers[t['layer']].line(t['x1'], t['y1'], t['x2'], t['y2'], t['width'])

# 过孔（四层铜，盖油；孔在 PTH 钻孔文件）
for v in b.vias:
    for ln in ('F.Cu', 'In1.Cu', 'In2.Cu', 'B.Cu'):
        layers[ln].flash(v['x'], v['y'], v['size'])

# 顶层/底层铜图形线（NFC 大线圈等）
for it in F(b.root, 'gr_line'):
    lay = F1(it, 'layer'); lay = lay[1] if lay else ''
    if lay in ('F.Cu', 'B.Cu'):
        st = F1(it, 'start'); en = F1(it, 'end'); w = F1(it, 'width')
        layers[lay].line(n(st[1]), n(st[2]), n(en[1]), n(en[2]), n(w[1]))

# 焊盘、阻焊开窗、钢网；同时收集钻孔
pth_round = []; pth_slots = []
npth_round = []; npth_slots = []

for fp in F(b.root, 'footprint'):
    at = F1(fp, 'at'); fx, fy = n(at[1]), n(at[2]); frot = n(at[3]) if len(at) > 3 else 0.0
    ref = ''
    for ft in F(fp, 'fp_text'):
        if ft[1] == 'reference': ref = str(ft[2])
    for pad in F(fp, 'pad'):
        pnum = pad[1]; ptype = pad[2]; pshape = pad[3]
        pat = F1(pad, 'at'); lx, ly = n(pat[1]), n(pat[2]); prot = n(pat[3]) if len(pat) > 3 else 0.0
        cx, cy = fp_transform(fx, fy, frot, lx, ly)
        deg = (prot + frot) % 360.0
        sz = F1(pad, 'size'); w, h = n(sz[1]), n(sz[2])
        rr = F1(pad, 'roundrect_rratio'); rratio = n(rr[1]) if rr else 0.25
        laylst = F1(pad, 'layers'); laylst = laylst[1:] if laylst else []
        cu = ['F.Cu','In1.Cu','In2.Cu','B.Cu'] if '*.Cu' in laylst else [l for l in laylst if l in ('F.Cu','In1.Cu','In2.Cu','B.Cu')]
        msk = ['F.Mask','B.Mask'] if '*.Mask' in laylst else [l for l in laylst if l in ('F.Mask','B.Mask')]
        paste = [l for l in laylst if l in ('F.Paste','B.Paste')]
        pts = pad_pts(pshape, w, h, rratio, cx, cy, deg)
        is_np = (ptype == 'np_thru_hole')
        is_th = ptype in ('thru_hole', 'np_thru_hole')
        if not is_np:
            for ln in cu: layers[ln].region(pts)
        # NPTH 只有孔及阻焊开窗，无铜
        for ln in msk: layers[ln].region(pts)
        for ln in paste: layers[ln].region(pts)
        # 钻孔
        d = F1(pad, 'drill')
        if not d: continue
        if len(d) >= 4 and d[1] == 'oval':
            d1, d2 = n(d[2]), n(d[3])
            dia = min(d1, d2); length = max(d1, d2); travel = max(0.0, length - dia)
            # 长轴在局部 X 或 Y
            ux, uy = (1.0, 0.0) if d1 >= d2 else (0.0, 1.0)
            a = math.radians(deg)
            vx = ux*math.cos(a) + uy*math.sin(a)
            vy = -ux*math.sin(a) + uy*math.cos(a)
            p1 = (cx - vx*travel/2.0, cy - vy*travel/2.0)
            p2 = (cx + vx*travel/2.0, cy + vy*travel/2.0)
            entry = (p1[0], p1[1], p2[0], p2[1], dia)
            if is_np: npth_slots.append(entry)
            else: pth_slots.append(entry)
        else:
            dia = n(d[1]) if len(d) > 1 else 0.0
            if dia <= 0: continue
            if is_np: npth_round.append((cx, cy, dia))
            else: pth_round.append((cx, cy, dia))

# 过孔钻孔
for v in b.vias:
    pth_round.append((v['x'], v['y'], v['drill']))

# 板边
for it in F(b.root, 'gr_line'):
    lay = F1(it, 'layer'); lay = lay[1] if lay else ''
    if lay == 'Edge.Cuts':
        st = F1(it, 'start'); en = F1(it, 'end')
        layers['Edge.Cuts'].line(n(st[1]), n(st[2]), n(en[1]), n(en[2]), 0.10)

# ---------- 丝印 ----------
# 简易矢量字体（x 0..0.6，y 0..1，y 向下）
FONT = {
' ': [],
'0': [[(0,0),(.6,0),(.6,1),(0,1),(0,0)]],
'1': [[(.3,0),(.3,1)],[(.1,.2),(.3,0)]],
'2': [[(0,0),(.6,0),(.6,.5),(0,.5),(0,1),(.6,1)]],
'3': [[(0,0),(.6,0),(.6,1),(0,1)],[(0,.5),(.6,.5)]],
'4': [[(0,0),(0,.5),(.6,.5)],[(.6,0),(.6,1)]],
'5': [[(.6,0),(0,0),(0,.5),(.6,.5),(.6,1),(0,1)]],
'6': [[(0,0),(0,1),(.6,1),(.6,.5),(0,.5)]],
'7': [[(0,0),(.6,0),(.6,1)]],
'8': [[(0,0),(.6,0),(.6,1),(0,1),(0,0)],[(0,.5),(.6,.5)]],
'9': [[(.6,0),(0,0),(0,.5),(.6,.5),(.6,1)]],
'A': [[(0,1),(0,0),(.6,0),(.6,1)],[(0,.5),(.6,.5)]],
'B': [[(0,0),(0,1),(.45,1),(.6,.8),(.6,.6),(.45,.5),(0,.5)],[(.45,.5),(.6,.35),(.6,.2),(.45,0),(0,0)]],
'C': [[(.6,0),(0,0),(0,1),(.6,1)]],
'D': [[(0,0),(0,1),(.4,1),(.6,.75),(.6,.25),(.4,0),(0,0)]],
'E': [[(.6,0),(0,0),(0,1),(.6,1)],[(0,.5),(.45,.5)]],
'F': [[(.6,0),(0,0),(0,1)],[(0,.5),(.45,.5)]],
'G': [[(.6,0),(0,0),(0,1),(.6,1),(.6,.5),(.3,.5)]],
'H': [[(0,0),(0,1)],[(.6,0),(.6,1)],[(0,.5),(.6,.5)]],
'I': [[(.3,0),(.3,1)],[(.1,0),(.5,0)],[(.1,1),(.5,1)]],
'J': [[(.6,0),(.6,1),(.45,1),(.3,.85)],[(.4,0),(.6,0)]],
'K': [[(0,0),(0,1)],[(.6,0),(0,.5),(.6,1)]],
'L': [[(0,0),(0,1),(.6,1)]],
'M': [[(0,1),(0,0),(.3,.55),(.6,0),(.6,1)]],
'N': [[(0,1),(0,0),(.6,1),(.6,0)]],
'O': [[(0,0),(.6,0),(.6,1),(0,1),(0,0)]],
'P': [[(0,1),(0,0),(.6,0),(.6,.5),(0,.5)]],
'Q': [[(0,0),(.6,0),(.6,1),(0,1),(0,0)],[(.35,.65),(.65,1.05)]],
'R': [[(0,1),(0,0),(.6,0),(.6,.5),(0,.5)],[(.3,.5),(.6,1)]],
'S': [[(.6,0),(0,0),(0,.5),(.6,.5),(.6,1),(0,1)]],
'T': [[(0,0),(.6,0)],[(.3,0),(.3,1)]],
'U': [[(0,0),(0,1),(.6,1),(.6,0)]],
'V': [[(0,0),(.3,1),(.6,0)]],
'W': [[(0,0),(0,1),(.3,.45),(.6,1),(.6,0)]],
'X': [[(0,0),(.6,1)],[(.6,0),(0,1)]],
'Y': [[(0,0),(.3,.5),(.6,0)],[(.3,.5),(.3,1)]],
'Z': [[(0,0),(.6,0),(0,1),(.6,1)]],
'-': [[(0,.5),(.6,.5)]],
'.': [[(.25,.95),(.35,.95)]],
':': [[(.25,.25),(.35,.25)],[(.25,.8),(.35,.8)]],
'+': [[(0,.5),(.6,.5)],[(.3,.2),(.3,.8)]],
'/': [[(0,1),(.6,0)]],
}
def clean_text(s):
    s = s.replace('Â·', '-').replace('·', '-')
    out = []
    for ch in s.upper():
        out.append(ch if ch in FONT else ' ')
    return ''.join(out)

def draw_text(g, text, x, y, size, thickness, deg=0.0):
    txt = clean_text(text)
    if not txt.strip(): return
    adv = 0.78 * size
    widths = [0.60 * size for ch in txt]
    total = sum(widths) + adv * max(0, len(txt)-1)
    cx = -total / 2.0
    a = math.radians(deg % 360.0)
    c, s = math.cos(a), math.sin(a)
    def put(u, v):
        dx = u*c + v*s; dy = -u*s + v*c
        return x + dx, y + dy
    for ch, wch in zip(txt, widths):
        for poly in FONT.get(ch, []):
            # 字形 y 0..1（向下），按 size 缩放
            pts = [put(cx + px*size, (py - 0.5)*size) for px, py in poly]
            for i in range(len(pts)-1):
                g.line(pts[i][0], pts[i][1], pts[i+1][0], pts[i+1][1], thickness)
        cx += wch + adv

# 顶层丝印图形与文字
for it in F(b.root, 'gr_line'):
    lay = F1(it, 'layer'); lay = lay[1] if lay else ''
    if lay == 'F.SilkS':
        st = F1(it, 'start'); en = F1(it, 'end'); w = F1(it, 'width')
        layers['F.SilkS'].line(n(st[1]), n(st[2]), n(en[1]), n(en[2]), n(w[1]))
for it in F(b.root, 'gr_circle'):
    lay = F1(it, 'layer'); lay = lay[1] if lay else ''
    if lay == 'F.SilkS':
        ce = F1(it, 'center'); en = F1(it, 'end'); w = F1(it, 'width')
        cx, cy = n(ce[1]), n(ce[2]); r = math.hypot(n(en[1])-cx, n(en[2])-cy)
        fill = F1(it, 'fill'); solid = (fill and len(fill) > 1 and fill[1] == 'solid')
        if solid:
            pts = [(cx + px, cy + py) for px, py in circle_pts(r, 24)]
            layers['F.SilkS'].region(pts)
        else:
            pts = [(cx + px, cy + py) for px, py in circle_pts(r, 48)]
            for i in range(len(pts)):
                p1, p2 = pts[i], pts[(i+1) % len(pts)]
                layers['F.SilkS'].line(p1[0], p1[1], p2[0], p2[1], n(w[1]))
for it in F(b.root, 'gr_text'):
    lay = F1(it, 'layer'); lay = lay[1] if lay else ''
    if lay != 'F.SilkS': continue
    txt = it[1]; at = F1(it, 'at'); x, y = n(at[1]), n(at[2]); deg = n(at[3]) if len(at) > 3 else 0.0
    ef = F1(it, 'effects'); fo = F1(ef, 'font') if ef else None
    sz = F1(fo, 'size') if fo else None; th = F1(fo, 'thickness') if fo else None
    size = n(sz[1]) if sz else 0.8; thickness = n(th[1]) if th else 0.15
    draw_text(layers['F.SilkS'], txt, x, y, size, thickness, deg)

# 封装丝印：fp_line / fp_circle / reference text
for fp in F(b.root, 'footprint'):
    at = F1(fp, 'at'); fx, fy = n(at[1]), n(at[2]); frot = n(at[3]) if len(at) > 3 else 0.0
    for it in F(fp, 'fp_line'):
        lay = F1(it, 'layer'); lay = lay[1] if lay else ''
        if lay not in ('F.SilkS', 'B.SilkS'): continue
        st = F1(it, 'start'); en = F1(it, 'end'); w = F1(it, 'width')
        x1, y1 = fp_transform(fx, fy, frot, n(st[1]), n(st[2]))
        x2, y2 = fp_transform(fx, fy, frot, n(en[1]), n(en[2]))
        layers[lay].line(x1, y1, x2, y2, n(w[1]))
    for it in F(fp, 'fp_circle'):
        lay = F1(it, 'layer'); lay = lay[1] if lay else ''
        if lay not in ('F.SilkS', 'B.SilkS'): continue
        ce = F1(it, 'center'); en = F1(it, 'end'); w = F1(it, 'width')
        cx, cy = fp_transform(fx, fy, frot, n(ce[1]), n(ce[2]))
        ex, ey = fp_transform(fx, fy, frot, n(en[1]), n(en[2]))
        r = math.hypot(ex-cx, ey-cy)
        pts = [(cx + px, cy + py) for px, py in circle_pts(r, 36)]
        for i in range(len(pts)):
            p1, p2 = pts[i], pts[(i+1) % len(pts)]
            layers[lay].line(p1[0], p1[1], p2[0], p2[1], n(w[1]))
    for it in F(fp, 'fp_text'):
        if len(it) < 3 or it[1] != 'reference': continue
        lay = F1(it, 'layer'); lay = lay[1] if lay else ''
        if lay not in ('F.SilkS', 'B.SilkS'): continue
        txt = str(it[2]); tat = F1(it, 'at'); lx, ly = n(tat[1]), n(tat[2]); trot = n(tat[3]) if len(tat) > 3 else 0.0
        x, y = fp_transform(fx, fy, frot, lx, ly)
        ef = F1(it, 'effects'); fo = F1(ef, 'font') if ef else None
        sz = F1(fo, 'size') if fo else None; th = F1(fo, 'thickness') if fo else None
        size = n(sz[1]) if sz else 1.0; thickness = n(th[1]) if th else 0.15
        draw_text(layers[lay], txt, x, y, size, thickness, frot + trot)

# ---------- 输出 Gerber ----------
if os.path.exists(OUTDIR): shutil.rmtree(OUTDIR)
os.makedirs(OUTDIR)
name_map = {
    'F.Cu': 'F_Cu.gbr', 'In1.Cu': 'In1_Cu.gbr', 'In2.Cu': 'In2_Cu.gbr', 'B.Cu': 'B_Cu.gbr',
    'F.Mask': 'F_Mask.gbr', 'B.Mask': 'B_Mask.gbr',
    'F.Paste': 'F_Paste.gbr', 'B.Paste': 'B_Paste.gbr',
    'F.SilkS': 'F_Silkscreen.gbr', 'B.SilkS': 'B_Silkscreen.gbr',
    'Edge.Cuts': 'Edge_Cuts.gbr',
}
for ln, fn in name_map.items():
    layers[ln].write(os.path.join(OUTDIR, PREFIX + '-' + fn))

# ---------- Excellon 钻孔 ----------
def write_drill(path, round_holes, slots, plated=True):
    all_d = set(round(h[2], 4) for h in round_holes) | set(round(s[4], 4) for s in slots)
    tools = sorted(all_d)
    tid = {d: i+1 for i, d in enumerate(tools)}
    lines = ['M48']
    lines.append(';DRILL file {%s}' % PREFIX)
    lines.append(';FORMAT={-:-/ absolute / metric / decimal}')
    lines.append(';TYPE=' + ('PLATED' if plated else 'NON_PLATED'))
    lines.append('FMAT,2')
    lines.append('METRIC')
    for d in tools:
        lines.append('T%dC%.3f' % (tid[d], d))
    lines.append('%')
    lines.append('G90')
    lines.append('G05')
    for d in tools:
        lines.append('T%d' % tid[d])
        for x, y, dd in round_holes:
            if abs(dd - d) < 1e-6:
                lines.append('X%.3fY%.3f' % (x, BH - y))
        for x1, y1, x2, y2, dd in slots:
            if abs(dd - d) < 1e-6:
                lines.append('X%.3fY%.3fG85X%.3fY%.3f' % (x1, BH - y1, x2, BH - y2))
    lines.append('T0')
    lines.append('M30')
    open(path, 'w', encoding='ascii').write('\n'.join(lines) + '\n')

write_drill(os.path.join(OUTDIR, PREFIX + '-PTH.drl'), pth_round, pth_slots, plated=True)
write_drill(os.path.join(OUTDIR, PREFIX + '-NPTH.drl'), npth_round, npth_slots, plated=False)

# 简单订单说明（不参与制造，仅供核对）
readme = f'''OpenStu v11 RevAE battery-sense — JLCPCB Gerber package
Board size: 100 x 100 mm, 4 layers (F.Cu / In1.Cu / In2.Cu / B.Cu), FR-4 1.6 mm.
Layers included:
  {PREFIX}-F_Cu.gbr, In1_Cu.gbr, In2_Cu.gbr, B_Cu.gbr
  {PREFIX}-F_Mask.gbr, B_Mask.gbr
  {PREFIX}-F_Paste.gbr, B_Paste.gbr
  {PREFIX}-F_Silkscreen.gbr, B_Silkscreen.gbr
  {PREFIX}-Edge_Cuts.gbr
  {PREFIX}-PTH.drl, NPTH.drl
Notes:
  - PTH: {len(pth_round)} round holes, {len(pth_slots)} plated slots; NPTH: {len(npth_round)} round holes, {len(npth_slots)} slots.
  - Contains 0.30/0.20 mm via-in-pad at U1.4/U1.5 and U2 fanout (0.20 mm drill); confirm process capability if required.
  - Upload this zip to JLCPCB; select 4-layer, 100x100 mm, PCB only.
'''
open(os.path.join(OUTDIR, 'README_JLCPCB.txt'), 'w', encoding='utf-8').write(readme)

# 打包 zip（根目录放全部 Gerber 与 drl；JLCPCB 自动识别）
with zipfile.ZipFile(ZIP, 'w', zipfile.ZIP_DEFLATED) as z:
    for fn in sorted(os.listdir(OUTDIR)):
        if fn == 'README_JLCPCB.txt': continue
        z.write(os.path.join(OUTDIR, fn), arcname=fn)
print('WROTE', ZIP)
print('PTH round', len(pth_round), 'slots', len(pth_slots), 'NPTH round', len(npth_round), 'slots', len(npth_slots))
