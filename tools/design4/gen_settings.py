#!/usr/bin/env python3
"""Settings pages for M2 AURORA CANVAS — same visual language:
starfield + aurora ribbons + frosted glass sheet + minimal typography.
800x1280 mockups."""
import math, os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from gen import W, H, FB, FR, F, tracked, tracked_center, center_text, stars, glass

FM = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
if not os.path.exists(FM):
    FM = FR
OUT = "/tmp/opencode/design4"

BLUE = (120, 200, 250)
AMBER = (255, 195, 100)
GREEN = (110, 225, 150)
VIOLET = (170, 140, 255)
RED = (240, 110, 110)
TXT = (235, 240, 250, 255)
MUT = (150, 162, 188, 255)
FAINT = (110, 122, 148, 255)
DIV = (48, 56, 74, 255)


def scene(seed=13):
    """M2 background: vertical night gradient, stars, calm cool ribbons."""
    stops = [(0, (7, 9, 22)), (430, (20, 20, 48)), (760, (48, 38, 66)),
             (1000, (26, 22, 44)), (1280, (10, 10, 22))]
    arr = np.zeros((H, W, 3), np.float64)
    yy = np.arange(H, dtype=np.float64)
    for k in range(3):
        xs = [s[0] for s in stops]
        ys = [s[1][k] for s in stops]
        arr[..., k] = np.interp(yy, xs, ys)[:, None]
    img = Image.fromarray(arr.astype(np.uint8)).convert("RGBA")
    rng = np.random.default_rng(seed)
    img = stars(img, rng, 150, 20, 420)
    aur = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    da = ImageDraw.Draw(aur)
    cols = [(90, 215, 215), (140, 115, 255), (70, 155, 255)]
    for k, colr in enumerate(cols):
        pts = []
        for x in range(0, W + 1, 6):
            t = x / W
            y = 620 + k * 120 + 80 * math.sin(t * math.pi * 2 + k * 1.9)
            pts.append((x, y))
        da.line(pts, fill=colr + (50,), width=55)
        da.line(pts, fill=colr + (80,), width=20)
    aur = aur.filter(ImageFilter.GaussianBlur(30))
    return Image.alpha_composite(img, aur)


def header(img, title):
    d = ImageDraw.Draw(img, "RGBA")
    # back pill
    d.rounded_rectangle([48, 52, 104, 88], 18, fill=(24, 30, 44, 255),
                        outline=(95, 105, 128, 255), width=1)
    d.text((68, 56), "‹", font=F(FB, 26), fill=MUT)
    tracked_center(d, 58, title, F(FR, 16), (185, 197, 222, 255), 8)
    # small clock, continuity with the main screen
    b = d.textbbox((0, 0), "21:47", font=F(FR, 20))
    d.text((W - 48 - (b[2] - b[0]), 58), "21:47", font=F(FR, 20), fill=FAINT)
    return img


def sheet(img, y0=240, y1=1060):
    return glass(img, (96, y0, 704, y1), 30)


def row(d, x0, x1, y, label, value, dot, mono=False, glyph=None):
    # icon chip
    d.rounded_rectangle([x0 + 24, y + 14, x0 + 60, y + 50], 14, fill=dot + (255,))
    if glyph:
        bb = d.textbbox((0, 0), glyph, font=F(FB, 20))
        gx = x0 + 42 - (bb[2] - bb[0]) / 2 - bb[0]
        gy = y + 32 - (bb[3] - bb[1]) / 2 - bb[1]
        d.text((gx, gy), glyph, font=F(FB, 20), fill=(16, 22, 34, 255))
    d.text((x0 + 80, y + 20), label, font=F(FB, 22), fill=TXT)
    f = F(FM, 17) if mono else F(FR, 18)
    b = d.textbbox((0, 0), value, font=f)
    d.text((x1 - 24 - (b[2] - b[0]), y + 24), value, font=f, fill=MUT)
    d.line([x0 + 24, y + 76, x1 - 24, y + 76], fill=DIV, width=1)


def toggle(d, x, y, on, color):
    if on:
        d.rounded_rectangle([x, y, x + 66, y + 34], 17, fill=(28, 40, 34, 255),
                            outline=color + (255,), width=2)
        d.ellipse([x + 38, y + 5, x + 61, y + 29], fill=color + (255,))
    else:
        d.rounded_rectangle([x, y, x + 66, y + 34], 17, fill=(22, 27, 40, 255),
                            outline=(80, 90, 112, 255), width=1)
        d.ellipse([x + 5, y + 5, x + 28, y + 29], fill=(120, 132, 155, 255))


def slider(img, d, x0, x1, y, frac, color):
    d.rounded_rectangle([x0, y, x1, y + 12], 6, fill=(22, 27, 40, 255))
    d.rounded_rectangle([x0, y, x0 + int((x1 - x0) * frac), y + 12], 6,
                        fill=color + (255,))
    kx = x0 + int((x1 - x0) * frac)
    gl = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(gl).ellipse([kx - 22, y - 10, kx + 22, y + 34], fill=color + (120,))
    gl = gl.filter(ImageFilter.GaussianBlur(9))
    img = Image.alpha_composite(img, gl)
    d = ImageDraw.Draw(img, "RGBA")
    d.ellipse([kx - 11, y - 5, kx + 11, y + 17], fill=(245, 248, 255, 255))
    return img, d


def pill_button(d, x0, y0, x1, y1, label, color, filled=False):
    if filled:
        d.rounded_rectangle([x0, y0, x1, y1], (y1 - y0) // 2,
                            fill=(int(color[0] * 0.32), int(color[1] * 0.32),
                                  int(color[2] * 0.30), 255),
                            outline=color + (255,), width=2)
    else:
        d.rounded_rectangle([x0, y0, x1, y1], (y1 - y0) // 2,
                            fill=(22, 27, 40, 255), outline=color + (200,), width=1)
    f = F(FB, 18)
    b = d.textbbox((0, 0), label, font=f)
    d.text(((x0 + x1 - (b[2] - b[0])) / 2 - b[0], (y0 + y1) / 2 - (b[3] - b[1]) / 2 - b[1]),
           label, font=f, fill=color + (255,))


# ============================================================
def s1_overview():
    img = scene()
    img = header(img, "S E T T I N G S")
    img = sheet(img, 240, 1000)
    d = ImageDraw.Draw(img, "RGBA")
    x0, x1 = 96, 704
    y = 268
    row(d, x0, x1, y, "Network", "IoT · connected", GREEN, glyph="◉"); y += 92
    row(d, x0, x1, y, "Voice", "wake word · jarvis", BLUE, glyph="♪"); y += 92
    row(d, x0, x1, y, "Sound", "volume 70%", AMBER, glyph="♫"); y += 92
    row(d, x0, x1, y, "Display", "brightness 60%", VIOLET, glyph="▦"); y += 92
    row(d, x0, x1, y, "System", "FW 0.1.15", (140, 152, 175), glyph="i"); y += 92
    # status line at the bottom of the sheet
    tracked_center(d, 906, "A L L   S E R V I C E S   O N L I N E", F(FR, 13),
                   (120, 160, 130, 255), 5)
    return img


def s2_network():
    img = scene()
    img = header(img, "N E T W O R K")
    img = sheet(img, 240, 764)
    d = ImageDraw.Draw(img, "RGBA")
    x0, x1 = 96, 704
    y = 268
    row(d, x0, x1, y, "Wi-Fi network", "IoT", GREEN, glyph="◉"); y += 92
    row(d, x0, x1, y, "Signal", "-52 dBm", BLUE, mono=True, glyph="≋"); y += 92
    row(d, x0, x1, y, "Server", "192.168.50.200:8765", BLUE, mono=True, glyph="⇄"); y += 92
    row(d, x0, x1, y, "IP address", "192.168.50.212", (140, 152, 175), mono=True, glyph="#")
    d.line([x0 + 24, y + 76, x1 - 24, y + 76], fill=DIV, width=1)
    y += 92
    # connected state block
    d.rounded_rectangle([x0 + 24, y + 16, x1 - 24, y + 96], 22,
                        fill=(24, 40, 32, 255), outline=GREEN + (255,), width=2)
    d.ellipse([x0 + 52, y + 44, x0 + 68, y + 60], fill=GREEN + (255,))
    d.text((x0 + 88, y + 34), "connected to jarvis server", font=F(FB, 20), fill=TXT)
    d.text((x0 + 88, y + 60), "voice streaming · latency 12 ms", font=F(FR, 15), fill=MUT)
    return img


def s3_voice():
    img = scene()
    img = header(img, "V O I C E")
    img = sheet(img, 240, 800)
    d = ImageDraw.Draw(img, "RGBA")
    x0, x1 = 96, 704
    # wake word block
    y = 268
    d.text((x0 + 24, y), "WAKE WORD", font=F(FR, 13), fill=FAINT)
    d.rounded_rectangle([x0 + 24, y + 28, x1 - 24, y + 92], 32,
                        fill=(26, 34, 52, 255), outline=BLUE + (255,), width=2)
    f = F(FB, 26)
    b = d.textbbox((0, 0), "“jarvis”", font=f)
    d.text(((x0 + x1 - (b[2] - b[0])) / 2 - b[0], y + 60 - (b[3] - b[1]) / 2 - b[1]),
           "“jarvis”", font=f, fill=(245, 248, 255, 255))
    y += 130
    d.line([x0 + 24, y, x1 - 24, y], fill=DIV, width=1)
    # sensitivity slider
    y += 30
    d.text((x0 + 24, y), "MICROPHONE SENSITIVITY", font=F(FR, 13), fill=FAINT)
    b = d.textbbox((0, 0), "65%", font=F(FM, 17))
    d.text((x1 - 24 - (b[2] - b[0]), y - 2), "65%", font=F(FM, 17), fill=MUT)
    img, d = slider(img, d, x0 + 24, x1 - 24, y + 34, 0.65, BLUE)
    # mini waveform hint under the slider — same language as the VU ribbons
    wg = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dw = ImageDraw.Draw(wg)
    pts = []
    for x in range(x0 + 24, x1 - 24, 4):
        t = (x - x0) / (x1 - x0)
        pts.append((x, y + 92 + 14 * math.sin(t * 22) * math.sin(t * math.pi)))
    dw.line(pts, fill=BLUE + (120,), width=3)
    wg = wg.filter(ImageFilter.GaussianBlur(3))
    img = Image.alpha_composite(img, wg)
    d = ImageDraw.Draw(img, "RGBA")
    d.line(pts, fill=BLUE + (255,), width=1)
    y += 130
    d.line([x0 + 24, y, x1 - 24, y], fill=DIV, width=1)
    y += 24
    row(d, x0, x1, y, "Answer voice", "JARVIS", AMBER, glyph="♪"); y += 92
    row(d, x0, x1, y, "Auto-answer", "on", GREEN, glyph="✓")
    d.rounded_rectangle([x1 - 118, y + 16, x1 - 52, y + 50], 17,
                        fill=(28, 40, 34, 255), outline=GREEN + (255,), width=2)
    d.ellipse([x1 - 80, y + 21, x1 - 57, y + 45], fill=GREEN + (255,))
    return img


def s4_system():
    img = scene()
    img = header(img, "S Y S T E M")
    img = sheet(img, 240, 950)
    d = ImageDraw.Draw(img, "RGBA")
    x0, x1 = 96, 704
    y = 268
    row(d, x0, x1, y, "Firmware", "0.1.15", (140, 152, 175), mono=True, glyph="i")
    y += 92
    row(d, x0, x1, y, "Uptime", "3d 04h", BLUE, mono=True, glyph="◷"); y += 92
    row(d, x0, x1, y, "Free memory", "128 MB", (140, 152, 175), mono=True, glyph="▤")
    d.line([x0 + 24, y + 76, x1 - 24, y + 76], fill=DIV, width=1)
    y += 100
    # OTA action
    pill_button(d, x0 + 24, y, x1 - 24, y + 64, "CHECK FOR UPDATE", AMBER, filled=True)
    d.text((x0 + 24, y + 84), "updates arrive over the air · never forced",
           font=F(FR, 15), fill=FAINT)
    y += 150
    pill_button(d, x0 + 24, y, (x0 + x1) / 2 - 12, y + 58, "RESTART", (150, 162, 188))
    pill_button(d, (x0 + x1) / 2 + 12, y, x1 - 24, y + 58, "FACTORY RESET", RED)
    return img


def main():
    for name, fn in (("s1_overview", s1_overview), ("s2_network", s2_network),
                     ("s3_voice", s3_voice), ("s4_system", s4_system)):
        fn().save(f"{OUT}/{name}.png")
        print("rendered", name)


if __name__ == "__main__":
    main()
