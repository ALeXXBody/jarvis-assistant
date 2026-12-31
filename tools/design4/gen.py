#!/usr/bin/env python3
"""Five MINIMAL voice-assistant designs: rich graphics, almost no information.
Clock + state + one line of speech. No tiles, no toggles, no charts.
800x1280 mockups. Firmware untouched."""
import math, os
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter, ImageChops

W, H = 800, 1280
OUT = "/tmp/opencode/design4"
FB = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
FR = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"

def F(p, s):
    return ImageFont.truetype(p, s)

def tracked_width(d, s, f, tr):
    tot = 0
    for ch in s:
        b = d.textbbox((0, 0), ch, font=f)
        tot += (b[2] - b[0]) + tr
    return tot - tr

def tracked(d, x, y, s, f, fill, tr=4):
    cx = x
    for ch in s:
        d.text((cx, y), ch, font=f, fill=fill)
        b = d.textbbox((0, 0), ch, font=f)
        cx += (b[2] - b[0]) + tr
    return cx

def tracked_center(d, y, s, f, fill, tr=5):
    tw = tracked_width(d, s, f, tr)
    return tracked(d, (W - tw) // 2, y, s, f, fill, tr)

def center_text(d, y, s, f, fill):
    b = d.textbbox((0, 0), s, font=f)
    d.text(((W - (b[2] - b[0])) // 2 - b[0], y), s, font=f, fill=fill)

def aurora_bg(base, blobs, grain=2.5, seed=7):
    arr = np.full((H, W, 3), base, dtype=np.float64)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float64)
    for (cx, cy, r, color, power) in blobs:
        d2 = ((xx - cx) ** 2 + (yy - cy) ** 2) / (r * r)
        a = np.exp(-d2 * 1.7) * power
        for k in range(3):
            arr[..., k] += a * color[k]
    rng = np.random.default_rng(seed)
    arr += rng.normal(0, grain, (H, W, 3))
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8)).convert("RGBA")

def bokeh(img, rng, n, y0, y1, colors, rmin=6, rmax=26, alpha=40):
    lay = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dl = ImageDraw.Draw(lay)
    for _ in range(n):
        x = int(rng.integers(0, W)); y = int(rng.integers(y0, y1))
        r = int(rng.integers(rmin, rmax))
        c = colors[int(rng.integers(0, len(colors)))]
        a = int(rng.uniform(alpha * 0.4, alpha))
        dl.ellipse([x - r, y - r, x + r, y + r], fill=c + (a,))
    lay = lay.filter(ImageFilter.GaussianBlur(7))
    return Image.alpha_composite(img, lay)

def glass(img, box, radius=24, tint=(255, 255, 255, 14), border=(255, 255, 255, 80),
          blur=18, shadow=True):
    x0, y0, x1, y1 = box
    base = img.convert("RGB")
    region = base.crop(box).filter(ImageFilter.GaussianBlur(blur))
    rarr = np.array(region).astype(np.float64) * 1.06 + 6
    region = Image.fromarray(np.clip(rarr, 0, 255).astype(np.uint8))
    if shadow:
        sh = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        ds = ImageDraw.Draw(sh)
        ds.rounded_rectangle([x0 + 4, y0 + 14, x1 + 4, y1 + 14], radius, fill=(0, 0, 0, 130))
        sh = sh.filter(ImageFilter.GaussianBlur(12))
        img = Image.alpha_composite(img, sh)
    mask = Image.new("L", (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle(box, radius, fill=255)
    frost = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    frost.paste(region, (x0, y0))
    frost.putalpha(ImageChops.multiply(frost.split()[3], mask))
    img = Image.alpha_composite(img, frost)
    ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    do = ImageDraw.Draw(ov)
    do.rounded_rectangle(box, radius, fill=tint)
    do.rounded_rectangle(box, radius, outline=border, width=1)
    return Image.alpha_composite(img, ov)

def sphere(img, cx, cy, R, core, lit=1.0):
    """Lambert-shaded luminous sphere with halo."""
    # halo
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float64)
    dd = np.sqrt((xx - cx) ** 2 + (yy - cy) ** 2) / (R * 1.7)
    a = np.clip(np.exp(-(dd * dd) * 1.9) * 0.42 * lit, 0, 1)
    gl = np.zeros((H, W, 4), np.uint8)
    gl[..., 0] = core[0]; gl[..., 1] = core[1]; gl[..., 2] = core[2]
    gl[..., 3] = (a * 255).astype(np.uint8)
    glimg = Image.fromarray(gl, "RGBA").filter(ImageFilter.GaussianBlur(8))
    img = Image.alpha_composite(img, glimg)
    # body
    size = 2 * R + 8; half = size // 2
    yy2, xx2 = np.mgrid[0:size, 0:size].astype(np.float64)
    dx = (xx2 - half) / R; dy = (yy2 - half) / R
    r2 = dx * dx + dy * dy
    inside = r2 <= 1.0
    z = np.sqrt(np.clip(1 - r2, 0, 1))
    L = (-0.45, -0.5, 0.74)
    inten = np.clip(dx * L[0] + dy * L[1] + z * L[2], 0, 1)
    edge = np.clip((np.sqrt(r2) - 0.82) / 0.18, 0, 1) ** 2
    basec = np.array([14, 20, 34]); hic = np.array([44, 70, 104]) * lit
    rimc = np.array(core) * 0.6
    colr = (basec[None, None, :] + inten[..., None] * hic[None, None, :]
            + edge[..., None] * rimc[None, None, :])
    sph = np.zeros((size, size, 4), np.uint8)
    sph[..., 0] = np.clip(colr[..., 0], 0, 255)
    sph[..., 1] = np.clip(colr[..., 1], 0, 255)
    sph[..., 2] = np.clip(colr[..., 2], 0, 255)
    sph[..., 3] = np.where(inside, 255, 0)
    sphimg = Image.fromarray(sph, "RGBA").filter(ImageFilter.GaussianBlur(1.2))
    img.paste(sphimg, (cx - half, cy - half), sphimg)
    return img

def core_glow(img, cx, cy, core_r, core, power=1.0):
    gl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(gl).ellipse([cx - core_r * 2, cy - core_r * 2, cx + core_r * 2, cy + core_r * 2],
                               fill=core + (int(120 * power),))
    gl = gl.filter(ImageFilter.GaussianBlur(int(core_r * 0.7)))
    img = Image.alpha_composite(img, gl)
    d = ImageDraw.Draw(img, "RGBA")
    for k in range(core_r, 0, -2):
        t = k / core_r
        c = tuple(int(core[j] + (255 - core[j]) * (1 - t) * 0.75) for j in range(3))
        d.ellipse([cx - k, cy - k, cx + k, cy + k], fill=c + (255,))
    return img

def ripples(img, cx, cy, R, color):
    ring = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dr = ImageDraw.Draw(ring)
    for i, rr in enumerate((R + 26, R + 56, R + 86)):
        dr.ellipse([cx - rr, cy - rr, cx + rr, cy + rr],
                   outline=color + (150 - i * 45,), width=3)
    ring = ring.filter(ImageFilter.GaussianBlur(3))
    return Image.alpha_composite(img, ring)

def stars(img, rng, n, y0, y1):
    d = ImageDraw.Draw(img, "RGBA")
    for _ in range(n):
        x = int(rng.integers(0, W)); y = int(rng.integers(y0, y1))
        br = rng.uniform(0.15, 0.7)
        d.rectangle([x, y, x + 1, y + 1],
                    fill=(int(50 + 180 * br), int(60 + 175 * br), int(90 + 165 * br), 255))
    return img

IDLE_LINE = "the house is quiet · ready when you are"
SPOKEN = "what is the weather tomorrow"

# ============================================================
# M1 · ORB FOCUS — one lit sphere, a clock, one line
# ============================================================
def m1(listening):
    core = (255, 195, 100) if listening else (110, 200, 250)
    img = aurora_bg((8, 10, 18), [
        (400, 640, 520, core, 0.16),
        (150, 200, 380, (70, 120, 220), 0.12),
        (680, 1100, 380, (120, 90, 220), 0.10),
    ])
    rng = np.random.default_rng(21)
    img = bokeh(img, rng, 26, 60, 1220, [(90, 160, 240), (150, 120, 230), core], alpha=34)
    cx, cy, R = 400, 620, 205
    img = sphere(img, cx, cy, R, core, 1.15 if listening else 0.9)
    d = ImageDraw.Draw(img, "RGBA")
    d.ellipse([cx - R, cy - R, cx + R, cy + R], outline=core + (140,), width=2)
    core_r = 52 if listening else 34
    img = core_glow(img, cx, cy, core_r, core, 1.1 if listening else 0.8)
    if listening:
        img = ripples(img, cx, cy, R, core)
        d = ImageDraw.Draw(img, "RGBA")
    # clock above
    cl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    center_text(ImageDraw.Draw(cl), 128, "21:47", F(FB, 64), (0, 0, 0, 160))
    cl = cl.filter(ImageFilter.GaussianBlur(6))
    img = Image.alpha_composite(img, cl)
    d = ImageDraw.Draw(img, "RGBA")
    center_text(d, 124, "21:47", F(FB, 64), (240, 245, 252, 255))
    tracked_center(d, 210, "THU 31 DEC", F(FR, 14), (140, 152, 178, 255), 5)
    # state + one line below
    if not listening:
        tracked_center(d, 1010, "R E A D Y", F(FB, 18), core, 10)
        center_text(d, 1052, IDLE_LINE, F(FR, 18), (150, 162, 188, 255))
    else:
        tracked_center(d, 1010, "L I S T E N I N G", F(FB, 18), core, 10)
        center_text(d, 1052, SPOKEN, F(FB, 22), (240, 245, 252, 255))
    # bottom glow line
    line = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(line).line([140, 1216, 660, 1216], fill=core + (140,), width=3)
    line = line.filter(ImageFilter.GaussianBlur(5))
    img = Image.alpha_composite(img, line)
    return img

# ============================================================
# M2 · AURORA CANVAS — full scene art, colossal clock, one pill
# ============================================================
def voice_env(rng, level, n_syl):
    """Per-column speech envelope: syllable bursts across the screen width."""
    xs = list(range(0, W + 1, 6))
    env = [0.10 * level] * len(xs)
    for _ in range(n_syl):
        c = int(rng.integers(60, W - 60))
        wdt = rng.uniform(35, 95)
        wt = rng.uniform(0.45, 1.0) * level
        for i, x in enumerate(xs):
            env[i] += wt * math.exp(-((x - c) / wdt) ** 2)
    return [min(1.0, e) for e in env]


def m2(listening, voice=None, seed=13):
    stops = [(0, (7, 9, 22)), (430, (20, 20, 48)), (760, (48, 38, 66)), (1000, (26, 22, 44)),
             (1280, (10, 10, 22))]
    arr = np.zeros((H, W, 3), np.float64)
    yy = np.arange(H, dtype=np.float64)
    for k in range(3):
        xs = [s[0] for s in stops]; ys = [s[1][k] for s in stops]
        arr[..., k] = np.interp(yy, xs, ys)[:, None]
    img = Image.fromarray(arr.astype(np.uint8)).convert("RGBA")
    rng = np.random.default_rng(13)
    img = stars(img, rng, 150, 20, 420)
    # aurora ribbons
    aur = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    da = ImageDraw.Draw(aur)
    cols = [(255, 190, 100), (255, 140, 90), (150, 110, 255)] if listening else \
           [(90, 215, 215), (140, 115, 255), (70, 155, 255)]
    for k, colr in enumerate(cols):
        pts = []
        for i, x in enumerate(range(0, W + 1, 6)):
            if voice is not None:
                # ribbons ARE the VU meter: waveform harmonics scaled by level
                e = voice[i]
                y = (560 + k * 110
                     + (30 + 115 * e) * math.sin(x * 0.0125 + k * 1.9)
                     + 42 * e * math.sin(x * 0.052 + k * 0.7)
                     + 26 * e * math.sin(x * 0.115 + k * 2.6))
            else:
                t = x / W
                y = 560 + k * 110 + 90 * math.sin(t * math.pi * 2 + k * 1.9)
            pts.append((x, y))
        if voice is not None:
            # per-segment brightness and thickness follow the voice envelope
            for i in range(len(pts) - 1):
                e = voice[i]
                a_wide = 35 + int(70 * e)
                a_core = 60 + int(140 * e)
                da.line([pts[i], pts[i + 1]], fill=colr + (a_wide,),
                        width=40 + int(45 * e))
                da.line([pts[i], pts[i + 1]], fill=colr + (a_core,),
                        width=14 + int(14 * e))
        else:
            da.line(pts, fill=colr + (60,), width=60)
            da.line(pts, fill=colr + (95,), width=22)
    aur = aur.filter(ImageFilter.GaussianBlur(28))
    img = Image.alpha_composite(img, aur)
    # colossal clock
    cl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    center_text(ImageDraw.Draw(cl), 150, "21:47", F(FR, 170), (0, 0, 0, 180))
    cl = cl.filter(ImageFilter.GaussianBlur(8))
    img = Image.alpha_composite(img, cl)
    d = ImageDraw.Draw(img, "RGBA")
    center_text(d, 146, "21:47", F(FR, 170), (245, 248, 255, 255))
    tracked_center(d, 356, "THU 31 DEC", F(FR, 18), (200, 210, 235, 255), 7)
    # one glass pill at the bottom — the only UI element
    img = glass(img, (120, 1080, 680, 1180), 50)
    d = ImageDraw.Draw(img, "RGBA")
    mic_c = (255, 195, 100) if listening else (140, 215, 255)
    d.ellipse([156, 1112, 180, 1136], fill=mic_c + (255,))
    gl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(gl).ellipse([148, 1104, 188, 1144], fill=mic_c + (90,))
    gl = gl.filter(ImageFilter.GaussianBlur(8))
    img = Image.alpha_composite(img, gl)
    d = ImageDraw.Draw(img, "RGBA")
    if not listening:
        d.text((204, 1108), "ask me anything…", font=F(FR, 22), fill=(205, 215, 238, 255))
    else:
        d.text((204, 1108), SPOKEN, font=F(FB, 21), fill=(245, 248, 255, 255))
    return img

# ============================================================
# M3 · GLASS MONOLITH — one tall glass slab in open space
# ============================================================
def m3(listening):
    core = (255, 195, 100) if listening else (120, 205, 250)
    img = aurora_bg((10, 12, 22), [
        (200, 300, 480, (70, 130, 230), 0.20),
        (640, 900, 480, (140, 100, 230), 0.18),
        (400, 1250, 420, core, 0.10),
    ])
    rng = np.random.default_rng(31)
    img = bokeh(img, rng, 30, 40, 1240, [(90, 160, 240), (160, 120, 235), core], alpha=30)
    img = glass(img, (190, 260, 610, 1020), 34)
    d = ImageDraw.Draw(img, "RGBA")
    tracked_center(d, 310, "J.A.R.V.I.S.", F(FR, 15), (170, 182, 208, 255), 8)
    d.line([250, 356, 550, 356], fill=(255, 255, 255, 60), width=1)
    # clock inside the slab
    center_text(d, 420, "21:47", F(FB, 88), (245, 248, 255, 255))
    tracked_center(d, 540, "THU 31 DEC", F(FR, 14), (150, 162, 188, 255), 5)
    # small glowing orb marker
    ocx, ocy = 400, 690
    img = core_glow(img, ocx, ocy, 16 if not listening else 24, core, 0.9)
    d = ImageDraw.Draw(img, "RGBA")
    d.ellipse([ocx - 34, ocy - 34, ocx + 34, ocy + 34], outline=core + (120,), width=2)
    if listening:
        img = ripples(img, ocx, ocy, 34, core)
        d = ImageDraw.Draw(img, "RGBA")
    # state + one line
    if not listening:
        tracked_center(d, 760, "R E A D Y", F(FB, 16), core, 9)
        center_text(d, 830, "the house is quiet", F(FR, 19), (160, 172, 198, 255))
    else:
        tracked_center(d, 760, "L I S T E N I N G", F(FB, 16), core, 9)
        center_text(d, 826, SPOKEN, F(FB, 20), (240, 245, 252, 255))
    return img

# ============================================================
# M4 · HORIZON — luminous horizon line, clock riding it
# ============================================================
def m4(listening):
    core = (255, 200, 110) if listening else (110, 210, 250)
    img = aurora_bg((5, 6, 12), [
        (400, 700, 560, core, 0.14),
        (400, 1100, 420, (60, 90, 180), 0.08),
    ], grain=1.8)
    rng = np.random.default_rng(41)
    img = stars(img, rng, 110, 20, 520)
    band_cy = 700
    band = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    db = ImageDraw.Draw(band)
    for k in range(6):
        a = 80 - k * 12
        hgt = 22 + k * 30
        db.rectangle([60, band_cy - hgt, 740, band_cy + hgt], fill=core + (a,))
    band = band.filter(ImageFilter.GaussianBlur(30))
    img = Image.alpha_composite(img, band)
    # waveform riding the horizon
    amp = 36 if listening else 10
    pts = []
    for x in range(60, 741, 4):
        env = math.exp(-((x - 400) / 260.0) ** 2)
        pts.append((x, band_cy + amp * env * math.sin(x * 0.017)
                    + 5 * env * math.sin(x * 0.041 + 1.4)))
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(glow).line(pts, fill=core + (180,), width=6)
    glow = glow.filter(ImageFilter.GaussianBlur(5))
    img = Image.alpha_composite(img, glow)
    d = ImageDraw.Draw(img, "RGBA")
    d.line(pts, fill=core + (255,), width=2)
    # reflection under the horizon
    refl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dr = ImageDraw.Draw(refl)
    dr.line([(x, band_cy + (band_cy - y) * 0.4 + 60) for x, y in pts], fill=core + (60,), width=2)
    refl = refl.filter(ImageFilter.GaussianBlur(6))
    img = Image.alpha_composite(img, refl)
    # clock above the band
    cl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    center_text(ImageDraw.Draw(cl), 300, "21:47", F(FB, 96), (0, 0, 0, 170))
    cl = cl.filter(ImageFilter.GaussianBlur(7))
    img = Image.alpha_composite(img, cl)
    d = ImageDraw.Draw(img, "RGBA")
    center_text(d, 296, "21:47", F(FB, 96), (245, 248, 255, 255))
    tracked_center(d, 420, "THU 31 DEC", F(FR, 14), (150, 165, 195, 255), 6)
    # state + one line under
    if not listening:
        tracked_center(d, 980, "R E A D Y", F(FB, 17), core, 10)
        center_text(d, 1024, IDLE_LINE, F(FR, 18), (150, 165, 195, 255))
    else:
        tracked_center(d, 980, "L I S T E N I N G", F(FB, 17), core, 10)
        center_text(d, 1024, SPOKEN, F(FB, 22), (240, 246, 252, 255))
    return img

# ============================================================
# M5 · MONO LUXE — hairline ring, glowing core, typography overlap
# ============================================================
def m5(listening):
    core = (255, 195, 100) if listening else (150, 215, 255)
    arr = np.zeros((H, W, 3), np.float64)
    yy = np.arange(H, dtype=np.float64)
    arr[..., 0] = np.interp(yy, [0, 700, 1280], [16, 13, 10])[:, None]
    arr[..., 1] = np.interp(yy, [0, 700, 1280], [17, 14, 11])[:, None]
    arr[..., 2] = np.interp(yy, [0, 700, 1280], [21, 18, 15])[:, None]
    rng = np.random.default_rng(51)
    arr += rng.normal(0, 2.0, (H, W, 3))
    img = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8)).convert("RGBA")
    cx, cy, R = 400, 690, 250
    # halo behind ring
    img = core_glow(img, cx, cy, 26 if not listening else 40, core, 0.8)
    d = ImageDraw.Draw(img, "RGBA")
    # hairline ring with a bright arc segment
    d.ellipse([cx - R, cy - R, cx + R, cy + R], outline=(70, 78, 96, 255), width=2)
    arc_start = 200 if not listening else 120
    d.arc([cx - R, cy - R, cx + R, cy + R], arc_start, arc_start + 120, fill=core + (255,), width=4)
    d.arc([cx - R, cy - R, cx + R, cy + R], arc_start + 120, arc_start + 150,
          fill=core + (140,), width=3)
    # inner faint ring
    d.ellipse([cx - R + 22, cy - R + 22, cx + R - 22, cy + R - 22],
              outline=(45, 52, 68, 255), width=1)
    if listening:
        img = ripples(img, cx, cy, R, core)
        d = ImageDraw.Draw(img, "RGBA")
    # clock overlapping the ring top — typography meets graphic
    cl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    center_text(ImageDraw.Draw(cl), 470, "21:47", F(FR, 120), (0, 0, 0, 150))
    cl = cl.filter(ImageFilter.GaussianBlur(7))
    img = Image.alpha_composite(img, cl)
    d = ImageDraw.Draw(img, "RGBA")
    center_text(d, 466, "21:47", F(FR, 120), (240, 244, 252, 255))
    tracked_center(d, 610, "THU 31 DEC", F(FR, 14), (140, 150, 172, 255), 6)
    # state + one line below the ring
    if not listening:
        tracked_center(d, 1010, "R E A D Y", F(FB, 16), core, 10)
        center_text(d, 1052, IDLE_LINE, F(FR, 18), (145, 155, 180, 255))
    else:
        tracked_center(d, 1010, "L I S T E N I N G", F(FB, 16), core, 10)
        center_text(d, 1052, SPOKEN, F(FB, 21), (240, 245, 252, 255))
    # thin footer rule
    d.line([300, 1210, 500, 1210], fill=(60, 68, 86, 255), width=1)
    return img

def main():
    os.makedirs(OUT, exist_ok=True)
    designs = {"m1_orb": m1, "m2_canvas": m2, "m3_monolith": m3, "m4_horizon": m4, "m5_mono": m5}
    for name, fn in designs.items():
        fn(False).save(f"{OUT}/{name}_idle.png")
        if name == "m2_canvas":
            env = voice_env(np.random.default_rng(202), 0.72, 7)
            m2(True, voice=env, seed=13).save(f"{OUT}/{name}_listening.png")
        else:
            fn(True).save(f"{OUT}/{name}_listening.png")
        print("rendered", name)
    # M2 dynamic-voice frames: ribbons driven by a speech envelope
    for tag, lvl, nsyl, seed in (("soft", 0.45, 5, 101), ("mid", 0.72, 7, 202),
                                 ("loud", 1.0, 9, 303)):
        env = voice_env(np.random.default_rng(seed), lvl, nsyl)
        m2(True, voice=env, seed=13).save(f"{OUT}/m2_voice_{tag}.png")
        print("rendered m2_voice_" + tag)

if __name__ == "__main__":
    main()
