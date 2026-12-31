#!/usr/bin/env python3
"""Five complete design variants for the JARVIS wall panel.

Each variant is a full visual identity, rendered through the same
pixel-accurate framebuffer primitives the firmware uses (real font rasters,
same draw calls), so a PNG here is what the panel would show.

Usage: panel_variants.py <variant 1-5> <state idle|listening> <out.png>
                       [user_text] [reply_text] [level]
"""
import re, sys, math, os
from PIL import Image

W, H = 800, 1280

def load_font(path):
    src = open(path).read()
    ascent = [int(x) for x in re.search(
        r'jf_ascent\[JF_N_SIZES\]\s*[^=]*=\s*\{([^}]*)\}', src).group(1).split(',')]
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
    return ascent, raster, glyphs

_ASP = os.path.dirname(os.path.abspath(__file__))
ASCENT, RASTER, GLYPHS = load_font(
    os.path.join(_ASP, '..', 'firmware', 'src', 'jarvis_font.h'))

def rgb(r, g, b):
    r5 = (r & 0xF8) >> 3; g6 = (g & 0xFC) >> 2; b5 = b >> 3
    return ((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2))

def blend(dst, src, t):
    return tuple(int(dst[k] + (src[k] - dst[k]) * t) for k in range(3))

class FB:
    def __init__(self, bg):
        self.bg = bg
        self.px = [[bg for _ in range(W)] for _ in range(H)]
    def rect(self, x0, y0, x1, y1, c, alpha=255):
        c = rgb(*c) if isinstance(c, tuple) and len(c) == 3 and max(c) <= 255 else c
        t = alpha / 255.0
        for y in range(max(0, y0), min(H, y1)):
            row = self.px[y]
            for x in range(max(0, x0), min(W, x1)):
                row[x] = blend(row[x], c, t)
    def hline(self, x0, x1, y, c, alpha=255):
        self.rect(x0, y, x1, y + 1, c, alpha)
    def vline(self, x, y0, y1, c, alpha=255):
        self.rect(x, y0, x + 1, y1, c, alpha)
    def text(self, x, y, s, c, size=0, tracking=2, alpha=255):
        tab = GLYPHS[size]
        baseline = y + ASCENT[size]
        col = rgb(*c) if max(c) <= 255 else c
        for ch in s:
            g = ord(ch)
            if g < 32 or g > 126:
                g = 32
            xoff, yoff, w, h, adv, off = tab[g - 32]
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
                    self.px[yy][xx] = blend(self.px[yy][xx], col, a / 255.0 * alpha / 255.0)
            x += adv + tracking
    def text_c(self, y, s, c, size=0, tracking=2, alpha=255):
        self.text((W - self.text_w(s, size, tracking)) // 2, y, s, c, size,
                  tracking, alpha)
    def text_w(self, s, size=0, tracking=2):
        if not s:
            return 0
        w = 0
        for ch in s:
            g = ord(ch)
            if g < 32 or g > 126:
                g = 32
            w += GLYPHS[size][g - 32][4] + tracking
        return w - tracking
    def wrap(self, s, size, tracking, maxw, maxlines):
        lines, cur = [], ''
        for w in s.split(' '):
            t = (cur + ' ' + w).strip()
            if self.text_w(t, size, tracking) > maxw and cur:
                lines.append(cur); cur = w
            else:
                cur = t
        lines.append(cur)
        return lines[:maxlines]
    def ring(self, cx, cy, r, thick, c, alpha):
        steps = max(72, int(r * 5))
        col = rgb(*c)
        for i in range(steps):
            a = 2 * math.pi * i / steps
            ca, sa = math.cos(a), math.sin(a)
            for f in (0.0, 0.34, 0.68, 1.0):
                x = int(cx + ca * (r + thick * f))
                y = int(cy + sa * (r + thick * f))
                if 0 <= x < W and 0 <= y < H:
                    self.px[y][x] = blend(self.px[y][x], col, alpha / 255.0)
    def arc(self, cx, cy, r, head, span, thick, c, alpha):
        steps = max(14, int(abs(span) * r / 2))
        col = rgb(*c)
        for i in range(steps + 1):
            a = head + span * i / steps
            ca, sa = math.cos(a), math.sin(a)
            for f in (0.0, 0.5, 1.0):
                x = int(cx + ca * (r + thick * f))
                y = int(cy + sa * (r + thick * f))
                if 0 <= x < W and 0 <= y < H:
                    self.px[y][x] = blend(self.px[y][x], col, alpha / 255.0)
    def save(self, path):
        img = Image.new('RGB', (W, H))
        p = img.load()
        for y in range(H):
            row = self.px[y]
            for x in range(W):
                p[x, y] = row[x]
        img.save(path)

C_LINE   = (34, 48, 74)
ACCENT  = (63, 210, 255)
WHITE   = (235, 240, 245)
AMBER   = (255, 167, 52)
GREEN   = (96, 220, 143)
DIM     = (96, 110, 132)
TXT     = (184, 192, 204)
HI      = (235, 240, 246)

ACCMAP = {'idle': ACCENT, 'listening': WHITE, 'thinking': AMBER,
          'speaking': GREEN}
NAME   = {'idle': 'READY', 'listening': 'LISTENING', 'thinking': 'THINKING',
          'speaking': 'SPEAKING'}

# ============================================================ V1 — HUD ====
def v1(f, state, user, reply, level, t):
    f.px[:] = [[(6, 8, 14) for _ in range(W)] for _ in range(H)]
    for y in range(H):
        d = abs(y - 560) / 640.0
        f.rect(0, y, W, y + 1, (max(3, 10 - int(d * 5)), max(4, 13 - int(d * 6)),
                                 max(8, 22 - int(d * 10))), 255)
    acc = ACCMAP[state]
    cx, cy, R = W // 2, 470, 208
    breathe = 0.5 + 0.5 * math.sin(t * 2.0)
    f.ring(cx, cy, R, 2, acc, 175 + int(50 * breathe))
    f.ring(cx, cy, R + 10, 1, acc, 55)
    n = 24
    for i in range(n):
        a0 = 2 * math.pi * i / n
        f.arc(cx, cy, R - 20, a0, 2 * math.pi / n * 0.5, 1, C_LINE, 190)
    f.arc(cx, cy, R + 20, t * 0.7, math.pi * 0.55, 1, acc, 160)
    if state == 'listening':
        for k in range(2):
            f.arc(cx, cy, R - 42 - k * 15, t * 2.3 + k * 2.2,
                  math.pi * 0.7 * (0.6 + level), 2, acc, 200 - k * 60)
        core = 30 + level * 18
    elif state == 'speaking':
        rr = R - 42 - 8 * math.sin(t * 5.2)
        f.ring(cx, cy, rr, 2, acc, 180)
        core = 34 + 12 * math.sin(t * 6.0)
    elif state == 'thinking':
        f.arc(cx, cy, R - 42, t * 3.1, math.pi * 1.1, 2, acc, 210)
        f.arc(cx, cy, R - 64, -t * 2.2, math.pi * 0.8, 1, acc, 130)
        core = 26
    else:
        f.arc(cx, cy, R - 42, t * 0.8, math.pi * 0.45, 2, acc, 150)
        core = 26 + 7 * math.sin(t * 1.8)
    f.ring(cx, cy, core - 10, core + 4, acc, 120)
    f.ring(cx, cy, core, core + 2, HI, 255)
    f.text_c(28, "21:47", HI, 2, 10)
    f.text_c(104, "WED 31 DEC", DIM, 0, 6)
    f.hline(24, W - 24, 140, C_LINE)
    f.text_c(724, NAME[state], acc, 2, 12)
    f.rect(W // 2 - 56, 802, W // 2 + 56, 803, acc)
    f.text_c(820, "OPENCODE LINK — STABLE", DIM, 0, 4)
    px0, py0, px1, py1 = 56, 886, W - 56, 1174
    acc3 = tuple(int(v * 0.8) for v in acc)
    for (cxx, cyy, dx, dy) in ((px0, py0, 1, 1), (px1, py0, -1, 1),
                               (px0, py1, 1, -1), (px1, py1, -1, -1)):
        f.hline(cxx, cxx + dx * 26, cyy, acc3)
        f.vline(cxx, cyy, cyy + dy * 26, acc3)
    ty = py0 + 30
    if user:
        f.text(px0 + 36, ty, "YOU >", DIM, 0, 4)
        rows = f.wrap(user, 0, 1, px1 - px0 - 400, 2)
        for i, r in enumerate(rows):
            f.text(px0 + 280, ty + i * 30, r, TXT, 0, 1)
        ty += 72
    if reply:
        f.text(px0 + 36, ty, "J.A.R.V.I.S. >", DIM, 0, 4)
        rows = f.wrap(reply, 1, 1, px1 - px0 - 460, 2)
        for i, r in enumerate(rows):
            f.text(px0 + 280, ty + i * 34, r, HI, 1, 1)
    if not user and not reply:
        f.text_c((py0 + py1) // 2 - 12, "AWAITING VOICE INPUT", DIM, 0, 6)
    f.hline(24, W - 24, 1224, C_LINE)
    f.text_c(1238, "J.A.R.V.I.S.  //  OPENCODE  //  LAN-ONLY", DIM, 0, 4)

# ==================================================== V2 — AMBIENT ORB ====
def v2(f, state, user, reply, level, t):
    f.px[:] = [[(5, 6, 10) for _ in range(W)] for _ in range(H)]
    cx, cy, R = W // 2, 560, 210
    # smooth multicolor orb: concentric rings cyan->violet->magenta
    breathe = 0.5 + 0.5 * math.sin(t * 1.6)
    for i in range(46, 0, -1):
        rr = 30 + (R - 30) * i / 46.0
        frac = i / 46.0
        a = int(200 * (1 - frac) * (0.55 + 0.45 * breathe) * (0.7 + 0.6 * level if state == 'listening' else 1))
        if a <= 2:
            continue
        col = (int(63 + 140 * frac), int(210 - 60 * frac), int(255 - 90 * frac))
        f.ring(cx, cy, rr, 3, col, min(255, a))
    for dr in range(0, 30, 3):
        al = max(0, 255 - dr * 9)
        f.ring(cx, cy, dr, 2, (235, 245, 255), al)
    # clock hero
    f.text_c(120, "21:47", HI, 2, 12)
    f.text_c(206, "WED 31 DEC", DIM, 0, 6)
    # state: single word bottom
    f.text_c(1150, NAME[state], ACCMAP[state], 1, 14)
    if state == 'listening' and user:
        rows = f.wrap(user, 0, 2, W - 140, 2)
        for i, r in enumerate(rows):
            f.text_c(1210 + i * 34, r, HI, 0, 2)

# ==================================================== V3 — SWISS MINIMAL ==
def v3(f, state, user, reply, level, t):
    f.px[:] = [[(8, 8, 8) for _ in range(W)] for _ in range(H)]
    # huge tracked clock — the hero
    f.text_c(200, "2 1 : 4 7", HI, 2, 34)
    f.text_c(300, "WEDNESDAY 31 DECEMBER", DIM, 0, 10)
    # one waveform line — the entire voice visual
    y0 = 640
    prev = None
    for x in range(80, W - 80, 4):
        ph = x / 60.0 + t * 2.2
        amp = (0.12 + (level * 0.9 if state == 'listening' else
                       (0.55 if state == 'speaking' else 0.05)))
        h = amp * 120 * math.sin(ph) * math.sin(x / 240.0)
        y = int(y0 - h)
        if prev:
            f.rect(prev[0], min(prev[1], y), prev[0] + 4, max(prev[1], y) + 3,
                   ACCENT, 230)
        prev = (x, y)
    f.hline(80, W - 80, y0 + 130, (30, 30, 30))
    stcol = ACCMAP[state]
    f.text(64, 880, NAME[state], stcol, 0, 16)
    f.vline(48, 856, 912, stcol)
    ty = 980
    if user:
        rows = f.wrap(user, 0, 3, W - 160, 2)
        for i, r in enumerate(rows):
            f.text(64, ty + i * 40, r, TXT, 0, 3)
        ty += len(rows) * 40 + 14
    if reply:
        rows = f.wrap(reply, 0, 3, W - 160, 2)
        for i, r in enumerate(rows):
            f.text(64, ty + i * 40, r, HI, 0, 3)
    f.text(64, 1220, "0.1.18", DIM, 0, 4)
    f.text(W - 64 - f.text_w("READY  //  LAN", 0, 4), 1220, "READY  //  LAN",
           DIM, 0, 4)

# ================================================= V4 — CARD DASHBOARD ====
def v4(f, state, user, reply, level, t):
    for y in range(H):
        f.rect(0, y, W, y + 1, (10 + y * 8 // H, 12 + y * 10 // H,
                                24 + y * 20 // H), 255)
    def card(x0, y0, x1, y1, sel=False):
        bg = (26, 36, 64) if sel else (20, 28, 52)
        f.rect(x0, y0, x1, y1, bg, 255)
        f.hline(x0 + 10, x1 - 10, y0, (70, 90, 140))
        f.hline(x0 + 10, x1 - 10, y1 - 1, (70, 90, 140))
        f.vline(x0, y0 + 10, y1 - 10, (70, 90, 140))
        f.vline(x1 - 1, y0 + 10, y1 - 10, (70, 90, 140))
    acc = ACCMAP[state]
    # clock card
    card(40, 40, W - 40, 260)
    f.text_c(96, "21:47", HI, 2, 10)
    f.text_c(196, "WEDNESDAY 31 DECEMBER", DIM, 0, 6)
    # voice card
    card(40, 300, W - 40, 700, state != 'idle')
    cx, base = W // 2, 480
    for i in range(9):
        bw, gap = 30, 16
        bx = cx - (9 * bw + 8 * gap) // 2 + i * (bw + gap)
        dome = math.sin(3.14159 * i / 8)
        if state == 'listening':
            h = 20 + (level * 180 + 30) * dome
        elif state == 'speaking':
            h = 20 + 150 * dome * (0.5 + 0.5 * abs(math.sin(t * 5.2 + i)))
        elif state == 'thinking':
            h = 16 + 50 * dome * (0.5 + 0.5 * math.sin(t * 1.7 + i))
        else:
            h = 20 + 52 * dome
        bh = max(8, int(h))
        f.rect(bx + 4, base - bh // 2, bx + bw - 4, base + bh // 2, acc, 235)
        f.rect(bx, base - bh // 2 + 4, bx + 4, base + bh // 2 - 4, acc, 235)
        f.rect(bx + bw - 4, base - bh // 2 + 4, bx + bw, base + bh // 2 - 4, acc, 235)
    f.text_c(630, NAME[state], acc, 0, 12)
    # conversation card
    card(40, 740, W - 40, 1200)
    ty = 776
    if user:
        f.text(72, ty, "YOU", DIM, 0, 4)
        rows = f.wrap(user, 0, 1, W - 220, 2)
        for i, r in enumerate(rows):
            f.text(72, ty + 26 + i * 34, r, TXT, 0, 1)
        ty += 26 + len(rows) * 34 + 12
    if reply:
        f.text(72, ty, "J.A.R.V.I.S.", DIM, 0, 4)
        rows = f.wrap(reply, 1, 1, W - 220, 3)
        for i, r in enumerate(rows):
            f.text(72, ty + 26 + i * 38, r, HI, 1, 1)
    if not user and not reply:
        f.text_c(960, "say something — I am listening", DIM, 0, 2)
    f.text(48, 1224, "0.1.18", DIM, 0, 4)
    f.text(W - 48 - f.text_w("LAN-ONLY", 0, 4), 1224, "LAN-ONLY", DIM, 0, 4)

# ============================================== V5 — RETRO TERMINAL CRT ===
def v5(f, state, user, reply, level, t):
    f.px[:] = [[(4, 10, 4) for _ in range(W)] for _ in range(H)]
    PH = (120, 255, 120)      # phosphor green
    PH_DIM = (60, 140, 60)
    acc = PH
    # frame
    f.rect(20, 16, W - 20, 17, PH_DIM, 255)
    f.rect(20, H - 22, W - 20, H - 21, PH_DIM, 255)
    f.text(32, 28, "JARVIS SYSTEM // v0.1.18", PH, 0, 2)
    f.text(W - 32 - f.text_w("SYS ONLINE", 0, 2), 28, "SYS ONLINE", PH, 0, 2)
    f.hline(20, W - 20, 46, PH_DIM)
    # big time
    f.text_c(64, "21:47:03", PH, 2, 8)
    f.text_c(140, "WED 31 DEC 2026 — ALL SYSTEMS NOMINAL", PH_DIM, 0, 2)
    # oscilloscope waveform
    y0 = 300
    prev = None
    for x in range(40, W - 40, 3):
        amp = (0.15 + (level * 0.85 if state == 'listening' else
                       (0.5 if state == 'speaking' else 0.04)))
        h = amp * 90 * math.sin(x / 26.0 + t * 2.5) * (0.6 + 0.4 * math.sin(x / 90.0))
        y = int(y0 - h)
        if prev:
            f.rect(prev[0], min(prev[1], y), prev[0] + 2, max(prev[1], y) + 2,
                   PH, 255)
        prev = (x, y)
    f.hline(40, W - 40, y0 + 100, PH_DIM)
    # readout grid
    rows = [("STATE", NAME[state]), ("UPTIME", "04:12:33"),
            ("LINK", "OPENCODE — STABLE"), ("MIC", "%d %%" % int(level * 100)),
            ("NET", "IOT  -39 DBM"), ("PWR", "88%")]
    ry = 470
    for k, v in rows:
        f.text(60, ry, k.ljust(10), PH_DIM, 0, 2)
        f.text(220, ry, v, PH, 0, 2)
        ry += 36
    f.hline(40, W - 40, ry + 8, PH_DIM)
    # transcript
    ty = ry + 30
    if user:
        f.text(60, ty, "> YOU: " + user[:46], PH, 0, 2)
        ty += 34
    if reply:
        f.text(60, ty, "> JARVIS: " + reply[:46], PH, 0, 2)
        ty += 34
    if not user and not reply:
        blk = "ON" if (int(t * 2) % 2 == 0) else " "
        f.text(60, ty, "> " + blk, PH, 0, 2)
    f.text(60, H - 60, "AWAITING VOICE INPUT_", PH_DIM, 0, 2)
    # scanlines
    for y in range(0, H, 3):
        row = f.px[y]
        for x in range(W):
            row[x] = blend(row[x], (0, 0, 0), 0.28)

VAR = {'1': v1, '2': v2, '3': v3, '4': v4, '5': v5}
if __name__ == '__main__':
    var = sys.argv[1]
    state = sys.argv[2] if len(sys.argv) > 2 else 'idle'
    out = sys.argv[3] if len(sys.argv) > 3 else '/tmp/v.png'
    user = sys.argv[4] if len(sys.argv) > 4 else ""
    reply = sys.argv[5] if len(sys.argv) > 5 else ""
    level = float(sys.argv[6]) if len(sys.argv) > 6 else 0.6
    T = float(sys.argv[7]) if len(sys.argv) > 7 else 1.7
    f = FB({'idle': (8, 8, 8), 'listening': (8, 8, 8)}.get(state, (8, 8, 8)))
    VAR[var](f, state, user, reply, level, T)
    f.save(out)
    print("saved", out)
