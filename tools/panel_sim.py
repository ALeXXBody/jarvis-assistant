#!/usr/bin/env python3
"""JARVIS panel UI — HUD identity simulator (pixel-accurate framebuffer).

Visual language: Iron-Man HUD. Arc-reactor centerpiece, thin technical
lines, corner brackets, spaced-caps readouts, one luminous accent on deep
space. Everything symmetric around the vertical axis.
"""
import re, sys, math, os
from PIL import Image

W, H = 800, 1280

def load_font(path):
    src = open(path).read()
    ascent = [int(x) for x in re.search(
        r'jf_ascent\[JF_N_SIZES\]\s*[^=]*=\s*\{([^}]*)\}', src).group(1).split(',')]
    descent = [int(x) for x in re.search(
        r'jf_descent\[JF_N_SIZES\]\s*[^=]*=\s*\{([^}]*)\}', src).group(1).split(',')]
    blk = re.search(r'jf_raster_data\[[0-9]+\][^=]*=\s*\{(.*?)\};', src, re.S).group(1)
    raster = [int(x) for x in blk.replace('\n', ' ').split(',') if x.strip()]
    gm = re.search(r'jf_glyphs\[JF_N_SIZES\]\[JF_N_GLYPHS\][^=]*=\s*\{(.*?)\n\};',
                   src, re.S)
    allrows = re.findall(
        r'\{\s*(-?\d+),\s*(-?\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\s*\}',
        gm.group(1))
    per = len(allrows) // len(ascent)
    glyphs = [[tuple(int(v) for v in allrows[i * per + k]) for k in range(per)]
              for i in range(len(ascent))]
    return ascent, descent, raster, glyphs

_ASP = os.path.dirname(os.path.abspath(__file__))
ASCENT, DESCENT, RASTER, GLYPHS = load_font(
    os.path.join(_ASP, '..', 'firmware', 'src', 'jarvis_font.h'))

fb = [[(6, 8, 14) for _ in range(W)] for _ in range(H)]

def rgb565(r, g, b):
    r5 = (r & 0xF8) >> 3; g6 = (g & 0xFC) >> 2; b5 = b >> 3
    return ((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2))

def fill_rect(x0, y0, x1, y1, c):
    c = rgb565(*c)
    for y in range(max(0, y0), min(H, y1)):
        row = fb[y]
        for x in range(max(0, x0), min(W, x1)):
            row[x] = c

def fill_thin(x0, y0, x1, y1, c):
    fill_rect(x0, y0, x1, y0 + 1, c)
    if y1 - 1 > y0:
        fill_rect(x0, y1 - 1, x1, y1, c)

def text_w(s, size_idx, tracking):
    if not s:
        return 0
    w = 0
    for ch in s:
        g = ord(ch)
        if g < 32 or g > 126:
            g = 32
        w += GLYPHS[size_idx][g - 32][4] + tracking
    return w - tracking

def draw_text_aa(x, y, s, color, size_idx, tracking):
    tab = GLYPHS[size_idx]
    baseline = y + ASCENT[size_idx]
    col = rgb565(*color)
    for ch in s:
        g = ord(ch)
        if g < 32 or g > 126:
            g = 32
        xoff, yoff, w, h, adv, off = tab[g - 32]
        if w and h:
            for j in range(h):
                yy = baseline + yoff + j
                if not (0 <= yy < H):
                    continue
                base = off + j * w
                for i in range(w):
                    a = RASTER[base + i]
                    if a < 6:
                        continue
                    xx = x + xoff + i
                    if not (0 <= xx < W):
                        continue
                    dst = fb[yy][xx]
                    t = a / 255.0
                    fb[yy][xx] = tuple(int(dst[k] + (col[k] - dst[k]) * t)
                                       for k in range(3))
        x += adv + tracking

def draw_text_centered(y, s, color, size_idx, tracking):
    draw_text_aa((W - text_w(s, size_idx, tracking)) // 2, y, s, color,
                 size_idx, tracking)

def draw_label_centered(y, s, color, size_idx, tracking):
    draw_text_centered(y, s.upper(), color, size_idx, tracking)

def wrap_text(s, size_idx, tracking, maxw, maxlines):
    words = s.split(' ')
    lines, cur = [], ''
    for w in words:
        t = (cur + ' ' + w).strip()
        if text_w(t, size_idx, tracking) > maxw and cur:
            lines.append(cur)
            cur = w
        else:
            cur = t
    lines.append(cur)
    return lines[:maxlines]

def ring_aa(cx, cy, Ri, Ro, c, alpha, t=1.0):
    col = rgb565(*c)
    steps = max(64, int(Ro * 6))
    for i in range(steps):
        a = 2 * math.pi * i / steps
        for rr in (Ri + (Ro - Ri) * f for f in
                   (0.0, 0.25, 0.5, 0.75, 1.0)):
            x = cx + math.cos(a) * rr
            y = cy + math.sin(a) * rr
            if 0 <= x < W and 0 <= y < H:
                dst = fb[int(y)][int(x)]
                f = alpha / 255.0
                fb[int(y)][int(x)] = tuple(int(dst[k] + (col[k] - dst[k]) * f)
                                           for k in range(3))

def arc(cx, cy, r, head, span, c, alpha, t=1.0):
    steps = max(12, int(span * r / 2))
    col = rgb565(*c)
    for i in range(steps + 1):
        a = head + span * i / steps
        x = cx + math.cos(a) * r
        y = cy + math.sin(a) * r
        if 0 <= x < W and 0 <= y < H:
            dst = fb[int(y)][int(x)]
            f = alpha / 255.0
            fb[int(y)][int(x)] = tuple(int(dst[k] + (col[k] - dst[k]) * f)
                                       for k in range(3))

def corner_brackets(x0, y0, x1, y1, c, arm=26):
    for (cx, cy, dx, dy) in ((x0, y0, 1, 1), (x1, y0, -1, 1),
                             (x0, y1, 1, -1), (x1, y1, -1, -1)):
        fill_thin(cx, cy, cx + dx * arm, cy, c)
        fill_thin(cx, cy, cx, cy + dy * arm, c)

# ------------------------------------------------------------------ state --
C_ACC   = rgb565(63, 210, 255)
C_LISTEN = rgb565(235, 240, 245)
C_THINK  = rgb565(255, 167, 52)
C_SPEAK  = rgb565(96, 220, 143)
C_ERR    = rgb565(255, 84, 84)
C_TEXT_DIM = rgb565(96, 110, 132)
C_TEXT   = rgb565(170, 182, 200)
C_TEXT_HI = rgb565(230, 238, 248)
C_LINE   = rgb565(34, 48, 74)

state = sys.argv[1] if len(sys.argv) > 1 else 'idle'
out = sys.argv[2] if len(sys.argv) > 2 else '/tmp/sim.png'
user_text = sys.argv[3] if len(sys.argv) > 3 else ""
reply_text = sys.argv[4] if len(sys.argv) > 4 else ""
level = float(sys.argv[5]) if len(sys.argv) > 5 else 0.6
T = float(sys.argv[6]) if len(sys.argv) > 6 else 1.7

accent = {'idle': C_ACC, 'listening': C_LISTEN, 'thinking': C_THINK,
          'speaking': C_SPEAK}[state]
stname = {'idle': 'READY', 'listening': 'LISTENING', 'thinking': 'THINKING',
          'speaking': 'SPEAKING'}[state]

# ---- background: deep space with a lifted center vignette -----------------
for y in range(H):
    dy = (y - H / 2) / (H / 2)
    base = 6 + abs(dy) * 3
    row = [tuple(int(base + (x - W / 2) / (W / 2) * 2 + 2) for x in range(0))] \
        if False else None
    r = int(7 + abs(dy) * 2)
    g = int(9 + abs(dy) * 3)
    b = int(15 + abs(dy) * 5)
    for x in range(W):
        dx = (x - W / 2) / (W / 2)
        d = (dx * dx + dy * dy) / 2
        fb[y][x] = (int(max(2, 10 - d * 6)), int(max(3, 13 - d * 8)),
                    int(max(6, 22 - d * 12)))

CX, CY = W // 2, 500
R = 210

# ---- arc reactor ----------------------------------------------------------
ring_aa(CX, CY, R - 1.5, R + 1.5, accent, 190)                 # main ring
ring_aa(CX, CY, R + 14, R + 15.5, accent, 60)                  # halo
seg_n = 24                                                     # segmented ring
for i in range(seg_n):
    a0 = 2 * math.pi * i / seg_n
    arc(CX, CY, R - 22, a0, 2 * math.pi / seg_n * 0.55, C_LINE, 200)
arc(CX, CY, R + 22, T * 0.9, math.pi * 0.5, accent, 170)       # slow orbital
# inner motion per state
if state == 'listening':
    lv = level
    for k in range(2):
        for off in (0, 2):
            arc(CX, CY, R - 48 - k * 16 + off, T * 2.2 + k * 2.1,
                math.pi * 0.8, accent, 210 - k * 60)
    core = 34 + lv * 20
elif state == 'speaking':
    for k in range(3):
        rr = R - 48 - k * 14 + 10 * math.sin(T * 5.2 + k)
        ring_aa(CX, CY, rr - 1, rr + 1, accent, 170 - k * 50)
    core = 38 + 14 * math.sin(T * 6.0)
elif state == 'thinking':
    arc(CX, CY, R - 48, T * 3.0, math.pi * 1.2, accent, 220)
    arc(CX, CY, R - 70, -T * 2.1, math.pi * 0.9, accent, 130)
    core = 30
else:
    arc(CX, CY, R - 48, T * 0.85, math.pi * 0.5, accent, 150)
    core = 28 + 8 * math.sin(T * 2.0)
# glowing core
ring_aa(CX, CY, core - 20, core - 8, accent, 60)
ring_aa(CX, CY, core - 7, core + 7, accent, 160)
ring_aa(CX, CY, core - 2, core + 2, C_TEXT_HI, 255)

# ---- layout: clock hero / reactor / live words. NO clutter. ---------------

# hero: the clock, alone
draw_text_centered(96, "21:47", C_TEXT_HI, 2, 14)
draw_text_centered(172, "WED 31 DEC", C_TEXT_DIM, 0, 8)

CX, CY = W // 2, 560
R = 235

# arc reactor
ring_aa(CX, CY, R - 1.5, R + 1.5, accent, 170)
seg_n = 36
for i in range(seg_n):
    a0 = 2 * math.pi * i / seg_n
    arc(CX, CY, R + 16, a0, 2 * math.pi / seg_n * 0.5, accent, 90)
arc(CX, CY, R + 30, T * 0.7, math.pi * 0.6, accent, 140)

if state == 'listening':
    lv = level
    for k in range(2):
        for off in (0, 2):
            arc(CX, CY, R - 46 - k * 16 + off, T * 2.4 + k * 2.2,
                math.pi * 0.7 * (0.6 + lv), accent, 210 - k * 60)
    core = 30 + lv * 26
elif state == 'speaking':
    ring_aa(CX, CY, R - 46 - 8 * math.sin(T * 5.2), R - 42 - 8 * math.sin(T * 5.2),
            accent, 180)
    arc(CX, CY, R - 64, T * 1.4, math.pi * 0.4, accent, 150)
    core = 36 + 16 * math.sin(T * 6.0)
elif state == 'thinking':
    arc(CX, CY, R - 46, T * 3.2, math.pi * 1.1, accent, 220)
    arc(CX, CY, R - 72, -T * 2.2, math.pi * 0.8, accent, 140)
    core = 28
else:
    arc(CX, CY, R - 46, T * 0.8, math.pi * 0.45, accent, 150)
    core = 26 + 8 * math.sin(T * 1.8)

ring_aa(CX, CY, core - 18, core - 7, accent, 55)
ring_aa(CX, CY, core - 6, core + 6, accent, 170)
ring_aa(CX, CY, core - 1, core + 1, C_TEXT_HI, 255)

# ---- live words: the ONLY text when active ---------------------------------
if state == 'listening' and user_text:
    rows = wrap_text(user_text, 0, 2, W - 160, 2)
    for i, r in enumerate(rows):
        draw_text_centered(880 + i * 40, r, C_TEXT_HI, 0, 2)
elif state == 'speaking' and reply_text:
    rows = wrap_text(reply_text, 1, 1, W - 160, 3)
    for i, r in enumerate(rows):
        draw_text_centered(860 + i * 44, r, C_TEXT_HI, 1, 1)

# ---- bottom: a single quiet line ------------------------------------------
fill_thin(W // 2 - 90, 1188, W // 2 + 90, 1189, C_LINE)
fill_rect(W // 2 - 100, 1186, W // 2 - 96, 1191, C_ACC)
draw_text_centered(1210, "READY  //  LAN-ONLY", C_TEXT_DIM, 0, 6)

# ------------------------------------------------------------------ save ---
img = Image.new('RGB', (W, H))
px = img.load()
for y in range(H):
    row = fb[y]
    for x in range(W):
        px[x, y] = row[x]
img.save(out)
print("saved", out)
