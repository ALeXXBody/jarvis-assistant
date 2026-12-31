/*
 * JARVIS satellite UI — aurora canvas renderer (approved M2 design).
 *
 * No LVGL: the app paints into an RGB565 framebuffer supplied by the BSP and
 * presents it each tick (bsp_display_flush). The visual language is the
 * design4 "AURORA CANVAS" mockup:
 *
 *   night gradient + baked starfield
 *   three aurora ribbons — THE VU METER: height/thickness/brightness follow
 *   the live mic level syllable by syllable (idle = calm cool drift,
 *   listening = warm amber swells, speaking = green pulse, thinking = violet)
 *   colossal clock (170 px subset font) + tracked date
 *   one glass pill at the bottom: mic dot + a single line of speech.
 *   No bars, no tiles, no dashboard chrome.
 *
 * Settings is the approved design4 sub-page system: a floating glass sheet
 * with an overview (Network / Voice / Sound / Display / System chip rows)
 * and real sub-pages — sliders wired to volume / mic sensitivity / backlight,
 * toggles wired to Open Line, editors wired to SSID / brain URL / wake word /
 * timezone. Geometry is declared once so drawing and hit-testing cannot drift.
 */
#include "jarvis_ui.h"
#include "jarvis_config.h"
#include "jarvis_state.h"
#include "jarvis_audio.h"
#include "jarvis_turn.h"
#include "bsp_guition.h"
#include "jarvis_font.h"
#include "jarvis_settings.h"
#include "jarvis_wifi.h"
#include "jarvis_ws.h"
#include "jarvis_ota.h"
#include "jarvis_diag.h"
#include "freertos/semphr.h"

#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ui";

#define SCR_W BSP_LCD_H_RES
#define SCR_H BSP_LCD_V_RES

/* ---------------------------------------------------------------- palette --
 * The aurora scheme from the approved mockups: deep night blues, one warm
 * accent while listening, cool hues at rest.                                */
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define C_TEXT_HI    RGB565(245, 248, 252)
#define C_TEXT       RGB565(205, 215, 238)
#define C_TEXT_DIM   RGB565(150, 162, 188)
#define C_FAINT      RGB565(110, 122, 148)
#define C_HAIR       RGB565(48, 56, 74)
#define C_PILL       RGB565(28, 36, 56)    /* glass pill fill            */
#define C_PILL_EDGE  RGB565(110, 122, 148) /* glass pill border          */
#define C_KEY        RGB565(22, 27, 40)     /* keyboard / button fill     */
#define C_KEY_EDGE   RGB565(60, 70, 90)
#define C_BLUE       RGB565(120, 200, 250)
#define C_AMBER      RGB565(255, 195, 100)
#define C_GREEN      RGB565(110, 225, 150)
#define C_VIOLET     RGB565(170, 140, 255)
#define C_RED        RGB565(240, 110, 110)

static inline uint16_t mix565(uint16_t c1, uint16_t c2, int f)
{
    int r1 = (c1 >> 11) & 0x1F, g1 = (c1 >> 5) & 0x3F, b1 = c1 & 0x1F;
    int r2 = (c2 >> 11) & 0x1F, g2 = (c2 >> 5) & 0x3F, b2 = c2 & 0x1F;
    int r = (r1 * (255 - f) + r2 * f) / 255;
    int g = (g1 * (255 - f) + g2 * f) / 255;
    int b = (b1 * (255 - f) + b2 * f) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline void px_a(uint16_t *fb, int x, int y, uint16_t c2, int f)
{
    if ((unsigned)x >= (unsigned)SCR_W || (unsigned)y >= (unsigned)SCR_H) {
        return;
    }
    if (f <= 5) {
        return;
    }
    uint32_t i = (uint32_t)y * SCR_W + (uint32_t)x;
    fb[i] = (f >= 250) ? c2 : mix565(fb[i], c2, f);
}

static void fill_rect(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = fb + (uint32_t)y * SCR_W;
        for (int x = x0; x < x1; x++) {
            row[x] = c;
        }
    }
}

static void fill_thin(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    fill_rect(fb, x0, y0, x1 - 1, y1 - 1, c);
}

/* Anti-aliased rounded rectangle: translucent fill + hairline border.
 * Corner math: each row in a corner band is inset by r minus the circle
 * chord at that row, so the outline is a true convex arc (no bracket
 * artifacts, and r = height/2 gives a proper stadium shape).            */
static void rounded_rect(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                         uint16_t fillc, int fill_a, uint16_t edgec, int edge_a)
{
    if (r < 0) r = 0;
    int maxr = (y1 - y0) / 2;
    if ((x1 - x0) / 2 < maxr) maxr = (x1 - x0) / 2;
    if (r > maxr) r = maxr;

    for (int y = y0; y < y1; y++) {
        int dy;
        if (r > 0 && y < y0 + r) {
            dy = y0 + r - 1 - y;              /* r-1 .. 0 (top band)     */
        } else if (r > 0 && y >= y1 - r) {
            dy = y - (y1 - r);                /* 0 .. r-1 (bottom band)  */
        } else {
            dy = -1;
        }
        int inset = 0;
        if (dy >= 0) {
            float dd = (float)dy + 0.5f;
            inset = r - (int)lroundf(sqrtf((float)r * r - dd * dd));
            if (inset < 0) inset = 0;
        }
        for (int x = x0 + inset; x < x1 - inset; x++) {
            px_a(fb, x, y, fillc, fill_a);
        }
        if (edge_a > 0) {
            px_a(fb, x0 + inset, y, edgec, edge_a);
            px_a(fb, x1 - inset - 1, y, edgec, edge_a);
        }
    }
    if (edge_a > 0) {
        int inset0 = 0;
        if (r > 0) {
            float dd = (float)r - 0.5f;
            inset0 = r - (int)lroundf(sqrtf((float)r * r - dd * dd));
            if (inset0 < 0) inset0 = 0;
        }
        for (int x = x0 + inset0; x < x1 - inset0; x++) {
            px_a(fb, x, y0, edgec, edge_a);
            px_a(fb, x, y1 - 1, edgec, edge_a);
        }
    }
}

/* Anti-aliased filled disc. */
static void disc_aa(uint16_t *fb, int cx, int cy, float r, uint16_t c, int alpha)
{
    int i0 = cx - (int)r - 1, i1 = cx + (int)r + 2;
    int j0 = cy - (int)r - 1, j1 = cy + (int)r + 2;
    for (int y = j0; y < j1; y++) {
        float dy = (float)(y - cy);
        for (int x = i0; x < i1; x++) {
            float dx = (float)(x - cx);
            float d = sqrtf(dx * dx + dy * dy);
            float cov = r - d + 0.5f;
            if (cov > 0.0f) {
                if (cov > 1.0f) cov = 1.0f;
                px_a(fb, x, y, c, (int)(cov * (float)alpha));
            }
        }
    }
}

/* Soft glow annulus around a point (halo for the mic dot). */
static void glow_ring(uint16_t *fb, int cx, int cy, float Ri, float Ro,
                      uint16_t c, int alpha)
{
    int j0 = cy - (int)Ro - 1, j1 = cy + (int)Ro + 2;
    for (int y = j0; y < j1; y++) {
        float dy = (float)(y - cy);
        float dy2 = dy * dy;
        for (int x = cx - (int)Ro - 1; x <= cx + (int)Ro + 1; x++) {
            float dx = (float)(x - cx);
            float d = sqrtf(dx * dx + dy2);
            if (d >= Ro || d <= Ri - 1.0f) {
                continue;
            }
            float t = (d - Ri + 1.0f) / (Ro - Ri + 1.0f);
            float bell = sinf(t * (float)M_PI);   /* fade in and out */
            px_a(fb, x, y, c, (int)(bell * (float)alpha));
        }
    }
}

/* ------------------------------------------------------------------- text --
 * draw_text_aa(): (x, y) is the TOP of the em box. Baseline = y + ascent.   */
static int text_w(const char *s, int size_idx, int tracking)
{
    int w = 0;
    for (; *s; s++) {
        unsigned char g = (unsigned char)*s;
        if (g < 32 || g > 126) {
            g = 32;
        }
        w += jf_glyphs[size_idx][g - 32].adv;
        if (s[1]) {
            w += tracking;
        }
    }
    return w;
}

static void draw_text_aa(uint16_t *fb, int x, int y, const char *s,
                         uint16_t color, int size_idx, int tracking)
{
    const jf_glyph_t *tab = jf_glyphs[size_idx];
    int baseline = y + jf_ascent[size_idx];

    for (; *s; s++) {
        unsigned char g = (unsigned char)*s;
        if (g < 32 || g > 126) {
            g = 32;
        }
        const jf_glyph_t *gl = &tab[g - 32];
        if (gl->w && gl->h) {
            const uint8_t *bits = jf_raster_data + gl->data_off;
            int bx = x + gl->xoff;
            int by = baseline + gl->yoff;
            for (int j = 0; j < gl->h; j++) {
                int yy = by + j;
                if ((unsigned)yy >= (unsigned)SCR_H) {
                    continue;
                }
                const uint8_t *rowbits = bits + (uint32_t)j * gl->w;
                uint32_t rowbase = (uint32_t)yy * SCR_W;
                for (int i = 0; i < gl->w; i++) {
                    int a = rowbits[i];
                    if (a < 6) {
                        continue;
                    }
                    int xx = bx + i;
                    if ((unsigned)xx >= (unsigned)SCR_W) {
                        continue;
                    }
                    uint32_t p = rowbase + (uint32_t)xx;
                    fb[p] = (a >= 250) ? color : mix565(fb[p], color, a);
                }
            }
        }
        x += gl->adv + tracking;
    }
}

static void draw_text_centered_aa(uint16_t *fb, int y, const char *s,
                                  uint16_t color, int size_idx, int tracking)
{
    draw_text_aa(fb, (SCR_W - text_w(s, size_idx, tracking)) / 2, y, s,
                 color, size_idx, tracking);
}

/* Copy s into out, cutting at maxw px and ending with ".." when shortened. */
static void fit_text(const char *s, int size_idx, int tracking, int maxw,
                     char *out, size_t cap)
{
    size_t n = 0;
    int w = 0;
    for (; s[n] && n < cap - 4; n++) {
        unsigned char g = (unsigned char)s[n];
        int adv = (g >= 32 && g <= 126) ? jf_glyphs[size_idx][g - 32].adv : 12;
        if (w + adv > maxw) {
            break;
        }
        out[n] = s[n];
        w += adv + tracking;
    }
    while (n > 0 && out[n - 1] == ' ') {
        n--;
    }
    if (s[n]) {                       /* we cut something: mark it */
        out[n++] = '.';
        out[n++] = '.';
    }
    out[n] = '\0';
}

/* ------------------------------------------------------------- background --
 * Night gradient (the mockup's colour stops) + a deterministic starfield.  */
static uint16_t s_bg_row[SCR_H];
static int s_star_x[150], s_star_y[150], s_star_a[150];

static void bg_init(void)
{
    static const int stops[][2] = { {0, 0}, {430, 1}, {760, 2}, {1000, 3}, {1280, 4} };
    static const int cols[5][3] = {
        { 7,  9, 22}, {20, 20, 48}, {48, 38, 66}, {26, 22, 44}, {10, 10, 22},
    };
    for (int y = 0; y < SCR_H; y++) {
        int seg = 0;
        while (seg < 4 && y >= stops[seg + 1][0]) {
            seg++;
        }
        int a = stops[seg][0], b = stops[seg + 1][0];
        int f = (b > a) ? (y - a) * 255 / (b - a) : 0;
        int r = (cols[seg][0] * (255 - f) + cols[seg + 1][0] * f) / 255;
        int g = (cols[seg][1] * (255 - f) + cols[seg + 1][1] * f) / 255;
        int bl = (cols[seg][2] * (255 - f) + cols[seg + 1][2] * f) / 255;
        s_bg_row[y] = RGB565(r, g, bl);
    }
    uint32_t seed = 0x9E3779B9u;
    for (int i = 0; i < 150; i++) {
        seed = seed * 1664525u + 1013904223u;
        s_star_x[i] = (int)(seed % (uint32_t)SCR_W);
        seed = seed * 1664525u + 1013904223u;
        s_star_y[i] = 20 + (int)(seed % 400u);
        seed = seed * 1664525u + 1013904223u;
        s_star_a[i] = 35 + (int)(seed % 110u);
    }
}

static void draw_background(uint16_t *fb)
{
    for (int y = 0; y < SCR_H; y++) {
        uint16_t c = s_bg_row[y];
        uint16_t *row = fb + (uint32_t)y * SCR_W;
        for (int x = 0; x < SCR_W; x++) {
            row[x] = c;
        }
    }
    uint16_t star = RGB565(200, 215, 245);
    for (int i = 0; i < 150; i++) {
        px_a(fb, s_star_x[i], s_star_y[i], star, s_star_a[i]);
    }
}

/* --------------------------------------------------------------- ribbons --
 * Three aurora ribbons. They ARE the VU meter: the mic level drives their
 * amplitude, thickness and brightness, syllable ripple across the width.   */
typedef struct { uint8_t r, g, b; } rgb_t;

static const rgb_t RIB_IDLE[3]     = {{ 90,215,215}, {140,115,255}, { 70,155,255}};
static const rgb_t RIB_LISTEN[3]   = {{255,190,100}, {255,140, 90}, {150,110,255}};
static const rgb_t RIB_THINK[3]    = {{150,110,255}, { 90,160,255}, {140,115,255}};
static const rgb_t RIB_SPEAK[3]    = {{110,225,150}, { 90,215,215}, {150,110,255}};
static const rgb_t RIB_ERROR[3]    = {{240,110,110}, {200, 90,120}, {150,110,255}};

static void draw_ribbons(uint16_t *fb, jarvis_state_t state, float level,
                         float t, float dim)
{
    const rgb_t *pal;
    float base_amp;
    int live;
    switch (state) {
    case JVS_LISTENING: pal = RIB_LISTEN; base_amp = 0.0f; live = 1; break;
    case JVS_THINKING:  pal = RIB_THINK;  base_amp = 0.45f; live = 0; break;
    case JVS_SPEAKING:  pal = RIB_SPEAK;  base_amp = 1.0f;  live = 2; break;
    case JVS_ERROR:     pal = RIB_ERROR;  base_amp = 0.22f; live = 0; break;
    default:            pal = RIB_IDLE;   base_amp = 0.30f; live = 0; break;
    }

    for (int k = 0; k < 3; k++) {
        uint16_t c = RGB565(pal[k].r, pal[k].g, pal[k].b);
        int base_y = 560 + k * 110;
        for (int x = 0; x < SCR_W; x += 2) {
            float e;
            float y;
            if (live == 1) {
                /* syllable ripple: the level wave travels along the ribbon */
                e = level * (0.55f + 0.45f * sinf(t * 2.6f + x * 0.011f + k * 1.1f));
                if (e < 0.06f) e = 0.06f;
                y = base_y
                  + (30.0f + 115.0f * e) * sinf(x * 0.0125f + k * 1.9f + t * 0.6f)
                  + 42.0f * e * sinf(x * 0.052f + k * 0.7f)
                  + 26.0f * e * sinf(x * 0.115f + k * 2.6f + t * 1.3f);
            } else if (live == 2) {
                e = 0.45f + 0.55f * fabsf(sinf(t * 5.2f + k * 0.7f));
                y = base_y
                  + (40.0f + 100.0f * e) * sinf(x * 0.0125f + k * 1.9f + t * 0.9f)
                  + 38.0f * e * sinf(x * 0.052f + k * 0.7f);
            } else {
                e = base_amp;
                y = base_y + (60.0f + 40.0f * base_amp)
                    * sinf((float)x / SCR_W * 2.0f * (float)M_PI + k * 1.9f + t * 0.35f);
            }
            int yc = (int)y;
            int w_wide = 26 + (int)(30.0f * e);
            int w_mid  = 12 + (int)(14.0f * e);
            int w_core = 4 + (int)(6.0f * e);
            int a_wide = (int)((22.0f + 50.0f * e) * dim);
            int a_mid  = (int)((40.0f + 85.0f * e) * dim);
            int a_core = (int)((60.0f + 90.0f * e) * dim);
            for (int d = -w_wide; d <= w_wide; d++) {
                float fall = 1.0f - (float)abs(d) / (float)(w_wide + 1);
                px_a(fb, x, yc + d, c, (int)(fall * fall * (float)a_wide));
            }
            for (int d = -w_mid; d <= w_mid; d++) {
                float fall = 1.0f - (float)abs(d) / (float)(w_mid + 1);
                px_a(fb, x, yc + d, c, (int)(fall * (float)a_mid));
            }
            for (int d = -w_core; d <= w_core; d++) {
                px_a(fb, x, yc + d, c, a_core);
            }
        }
    }
}

/* ----------------------------------------------------------------- clock --
 * Colossal clock + tracked date. "--:--" until SNTP has delivered the time. */
static void draw_clock(uint16_t *fb)
{
    time_t now = time(NULL);
    struct tm tm;
    char clk[8] = "--:--";
    char date[24] = "";
    if (now > 1700000000 && localtime_r(&now, &tm)) {
        snprintf(clk, sizeof(clk), "%02d:%02d", tm.tm_hour, tm.tm_min);
        strftime(date, sizeof(date), "%a %d %b", &tm);
        for (char *p = date; *p; p++) {
            if (*p >= 'a' && *p <= 'z') {
                *p -= 32;
            }
        }
    }
    draw_text_centered_aa(fb, 146, clk, C_TEXT_HI, 3, 2);
    if (date[0]) {
        draw_text_centered_aa(fb, 356, date, C_TEXT, 0, 7);
    }
}

/* ------------------------------------------------------------------ pill --
 * The only UI element on the main screen: glass pill, mic dot, one line.   */
#define PILL_X0 120
#define PILL_Y0 1080
#define PILL_X1 680
#define PILL_Y1 1180

static void draw_pill(uint16_t *fb, const jarvis_snapshot_t *s, float t)
{
    rounded_rect(fb, PILL_X0, PILL_Y0, PILL_X1, PILL_Y1, 50,
                 C_PILL, 175, C_PILL_EDGE, 220);
    /* top inner highlight — the glass read */
    for (int x = PILL_X0 + 60; x < PILL_X1 - 60; x++) {
        px_a(fb, x, PILL_Y0 + 2, RGB565(150, 170, 210), 26);
    }

    uint16_t dot;
    switch (s->state) {
    case JVS_LISTENING: dot = C_AMBER;  break;
    case JVS_THINKING:  dot = C_VIOLET; break;
    case JVS_SPEAKING:  dot = C_GREEN;  break;
    case JVS_ERROR:     dot = C_RED;    break;
    default:            dot = C_BLUE;   break;
    }
    int dcx = 168, dcy = (PILL_Y0 + PILL_Y1) / 2;
    float pulse = 12.0f + 3.0f * sinf(t * 2.2f);
    glow_ring(fb, dcx, dcy, pulse, pulse + 14.0f, dot, 90);
    disc_aa(fb, dcx, dcy, pulse, dot, 255);

    char line[128];
    uint16_t col = C_TEXT;
    int maxw = PILL_X1 - 210;

    if (s->approval_pending) {
        snprintf(line, sizeof(line), "approve turn - tap to allow");
        col = C_AMBER;
    } else if (s->state == JVS_ERROR) {
        fit_text(s->error[0] ? s->error : "offline", 0, 1, maxw, line, sizeof(line));
        col = C_RED;
    } else if (!s->ws_connected) {
        snprintf(line, sizeof(line), "offline - check network");
        col = C_FAINT;
    } else if (s->state == JVS_LISTENING && s->user_text[0]) {
        fit_text(s->user_text, 0, 1, maxw, line, sizeof(line));
        col = C_TEXT_HI;
    } else if (s->state == JVS_THINKING && s->user_text[0]) {
        fit_text(s->user_text, 0, 1, maxw, line, sizeof(line));
        col = C_TEXT_DIM;
    } else if (s->state == JVS_SPEAKING && s->reply_text[0]) {
        fit_text(s->reply_text, 0, 1, maxw, line, sizeof(line));
        col = C_TEXT_HI;
    } else {
        snprintf(line, sizeof(line), "ask me anything...");
        col = C_TEXT;
    }
    draw_text_aa(fb, 204, dcy - jf_ascent[0] / 2, line, col, 0, 1);
}

/* ------------------------------------------------------------- main screen */
static void draw_main(uint16_t *fb, const jarvis_snapshot_t *s, float t,
                      float level)
{
    draw_background(fb);
    draw_ribbons(fb, s->state, level, t, 1.0f);
    draw_clock(fb);
    draw_pill(fb, s, t);

    /* settings affordance: three hairlines, top-right (tap zone = top strip) */
    for (int i = 0; i < 3; i++) {
        int yy = 24 + i * 10;
        fill_thin(fb, SCR_W - 46, yy, SCR_W - 14, yy + 2, C_FAINT);
    }
    /* firmware version, barely-there */
    draw_text_aa(fb, 24, 1246, jarvis_ota_running_version(), RGB565(70, 80, 100), 0, 2);
}

/* -------------------------------------------------- on-panel settings ------
 * The approved aurora settings design (design4 s1..s4): a floating glass
 * sheet over the live scene, icon-chip rows with live values, sub-pages for
 * Overview / Network / Voice / Sound / Display / System, and the keyboard
 * only where text must actually be typed. Every control is wired to a real
 * setting. Geometry is declared once so drawing and hit-testing cannot drift.
 */

#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#define PAGE_OVERVIEW 0
#define PAGE_NETWORK  1
#define PAGE_VOICE    2
#define PAGE_SOUND    3
#define PAGE_DISPLAY  4
#define PAGE_SYSTEM   5
#define PAGE_WIFI     6   /* network picker + keyboard   */
#define PAGE_SERVER   7   /* brain url editor + keyboard */
#define PAGE_CONV     8   /* wake word editor + keyboard */
#define PAGE_TZ       9   /* time zone editor + keyboard */
#define PAGE_COUNT    10

#define SHEET_X0 60
#define SHEET_X1 740
#define SHEET_Y0 168
#define SHEET_Y1 950             /* normal pages                            */
#define SHEET_Y1_MID 950         /* text editors above the keyboard       */
#define SHEET_Y1_KBD 1240        /* the wifi picker page carries the keyboard */

#define ROW_X0 92
#define ROW_X1 708
#define ROW_H 112
#define ROW_Y0 212

static volatile bool s_set_open;
static int  s_page;
static char s_pass[65];
static char s_url[161];
static char s_conv[49];
static char s_tz[33];
static bool s_shift;                     /* one-shot uppercase */
static jarvis_wifi_ap_t s_aps[8];
static size_t s_apcnt;
static volatile bool s_scanning;
static int s_sel = -1;                   /* selected scan index */
static const char *s_set_msg;
static TickType_t s_set_msg_until;
static TickType_t s_reset_armed_until;   /* factory reset two-step */
/* Visual press feedback: the control just tapped lights up briefly. */
static struct { int x0, y0, x1, y1; TickType_t until; } s_press;

static void set_msg(const char *m)
{
    s_set_msg = m;
    s_set_msg_until = xTaskGetTickCount() + pdMS_TO_TICKS(6000);
}

/* ------------------------------------------------------------- small bits */
static void clock_time(char out[8])
{
    time_t now = time(NULL);
    struct tm tm;
    if (now > 1700000000 && localtime_r(&now, &tm)) {
        snprintf(out, 8, "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else {
        strlcpy(out, "--:--", 8);
    }
}

static void draw_chip(uint16_t *fb, int y, uint16_t color, int icon)
{
    rounded_rect(fb, ROW_X0, y + 30, ROW_X0 + 44, y + 74, 14, color, 235, color, 0);
    uint16_t c = RGB565(16, 22, 36);            /* dark icon on the chip */
    int cx = ROW_X0 + 22, cy = y + 52;
    switch (icon) {
    case 0: {                                   /* wifi: dot + two thick arcs */
        disc_aa(fb, cx, cy + 10, 3.4f, c, 255);
        const float rr[2] = { 9.0f, 15.0f };
        for (int a = 0; a < 2; a++) {
            for (int deg = -140; deg <= -40; deg += 3) {
                float rad = (float)deg * (float)M_PI / 180.0f;
                int x = cx + (int)lroundf(rr[a] * cosf(rad));
                int yy = cy + 10 + (int)lroundf(rr[a] * sinf(rad));
                px_a(fb, x, yy, c, 255);
                px_a(fb, x, yy + 1, c, 200);
            }
        }
        break;
    }
    case 1: {                                   /* microphone capsule */
        rounded_rect(fb, cx - 7, cy - 14, cx + 7, cy + 4, 7, c, 255, c, 0);
        fill_rect(fb, cx - 2, cy + 4, cx + 2, cy + 11, c);
        fill_rect(fb, cx - 5, cy + 11, cx + 5, cy + 13, c);
        break;
    }
    case 2:                                     /* display outline */
        rounded_rect(fb, cx - 12, cy - 9, cx + 12, cy + 9, 4, c, 0, c, 235);
        break;
    case 3: {                                   /* info "i": dot + stem */
        disc_aa(fb, cx, cy - 10, 3.0f, c, 255);
        fill_rect(fb, cx - 2, cy - 4, cx + 2, cy + 11, c);
        break;
    }
    case 4: {                                   /* swap arrows */
        fill_rect(fb, cx - 10, cy - 7, cx + 6, cy - 4, c);
        fill_rect(fb, cx - 6, cy + 4, cx + 10, cy + 7, c);
        for (int i = 0; i < 5; i++) {           /* right head */
            px_a(fb, cx + 6 + i, cy - 8 + i, c, 235);
            px_a(fb, cx + 6 + i, cy - i, c, 235);
        }
        for (int i = 0; i < 5; i++) {           /* left head */
            px_a(fb, cx - 6 - i, cy + 3 - i, c, 235);
            px_a(fb, cx - 6 - i, cy + 11 - i, c, 235);
        }
        break;
    }
    case 5: {                                   /* hash */
        int tw = text_w("#", 1, 0);
        draw_text_aa(fb, cx - tw / 2, cy - jf_ascent[1] / 2, "#", c, 1, 0);
        break;
    }
    case 6: {                                   /* clock */
        for (int deg = 0; deg < 360; deg += 3) {
            float rad = (float)deg * (float)M_PI / 180.0f;
            px_a(fb, cx + (int)lroundf(10.0f * cosf(rad)),
                 cy + (int)lroundf(10.0f * sinf(rad)), c, 235);
        }
        fill_rect(fb, cx, cy - 7, cx + 1, cy + 1, c);
        fill_rect(fb, cx, cy, cx + 6, cy + 1, c);
        break;
    }
    case 7:                                     /* memory chip */
        rounded_rect(fb, cx - 10, cy - 10, cx + 10, cy + 10, 4, c, 235, c, 0);
        break;
    case 8:                                     /* check */
        for (int i = 0; i < 7; i++) {
            px_a(fb, cx - 9 + i, cy + 1 + i, c, 255);
            px_a(fb, cx - 9 + i, cy + 2 + i, c, 255);
        }
        for (int i = 0; i < 11; i++) {
            px_a(fb, cx - 3 + i, cy + 7 - i, c, 255);
            px_a(fb, cx - 3 + i, cy + 6 - i, c, 255);
        }
        break;
    case 9: {                                   /* speaker: box + wedge */
        fill_rect(fb, cx - 11, cy - 4, cx - 6, cy + 4, c);
        for (int i = 0; i < 9; i++) {
            fill_rect(fb, cx - 5 + i, cy - 7 + i / 2, cx - 4 + i, cy + 7 - i / 2, c);
        }
        break;
    }
    }
}

static void draw_row(uint16_t *fb, int y, uint16_t chipc, int icon,
                     const char *title, const char *value)
{
    draw_chip(fb, y, chipc, icon);
    draw_text_aa(fb, 148, y + 34, title, C_TEXT_HI, 1, 1);
    if (value && value[0]) {
        int vw = text_w(value, 0, 2);
        draw_text_aa(fb, ROW_X1 - vw, y + 40, value, C_TEXT_DIM, 0, 2);
    }
    fill_thin(fb, ROW_X0, y + ROW_H - 6, ROW_X1, y + ROW_H - 5, C_HAIR);
}

static void draw_label_value(uint16_t *fb, int y, const char *label, const char *value)
{
    draw_text_aa(fb, ROW_X0, y, label, C_TEXT_DIM, 0, 6);
    if (value && value[0]) {
        int vw = text_w(value, 0, 2);
        draw_text_aa(fb, ROW_X1 - vw, y, value, C_TEXT, 0, 2);
    }
}

static void draw_slider(uint16_t *fb, int y, int pct, uint16_t col)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    rounded_rect(fb, ROW_X0, y, ROW_X1, y + 12, 6, RGB565(38, 46, 62), 255, C_HAIR, 140);
    int kx = ROW_X0 + 6 + (ROW_X1 - ROW_X0 - 12) * pct / 100;
    rounded_rect(fb, ROW_X0, y, kx + 6, y + 12, 6, col, 235, col, 0);
    glow_ring(fb, kx, y + 6, 12.0f, 22.0f, col, 70);
    disc_aa(fb, kx, y + 6, 11.0f, C_TEXT_HI, 255);
}

static void draw_toggle(uint16_t *fb, int x, int y, bool on)
{
    rounded_rect(fb, x, y, x + 64, y + 32, 16,
                 on ? C_GREEN : RGB565(38, 46, 62), on ? 210 : 255,
                 on ? C_GREEN : C_KEY_EDGE, 220);
    disc_aa(fb, on ? x + 46 : x + 18, y + 16, 11.0f, C_TEXT_HI, 255);
}

/* live mic waveform line (real level, not decoration) */
static void draw_mic_line(uint16_t *fb, int y, float level, float t)
{
    for (int x = ROW_X0; x < ROW_X1; x += 2) {
        float yy = (float)y
                 + (5.0f + 22.0f * level) * sinf((float)x * 0.030f + t * 2.0f)
                 + 7.0f * level * sinf((float)x * 0.090f + t * 3.1f);
        px_a(fb, x, (int)yy, C_BLUE, 150);
        px_a(fb, x, (int)yy + 1, C_BLUE, 70);
    }
}

/* ---------------------------------------------------------------- keyboard */
#define KBD_MAX 44
#define KBD_KEY_W 60
#define KBD_KEY_H 60
#define KBD_ROW_STEP 66

typedef struct { int x0, y0, x1, y1; char ch; int sp; } kbd_key_t;
static kbd_key_t s_kbd[KBD_MAX];
static int s_kbd_n;

static const char *const kbd_special[] = {
    "SHIFT", "@", ":", "/", ".", "-", "_", "DEL",
};
#define KBD_SPECIAL_N ((int)(sizeof(kbd_special) / sizeof(kbd_special[0])))

static const char *const kbd_letters[3] = {
    "qwertyuiop", "asdfghjkl", "zxcvbnm",
};

/* One layout table feeds both drawing and hit-testing. */
static void kbd_build(int y0)
{
    static const int counts[4] = { 10, 9, 7, 10 };
    static const int xstarts[4] = { 82, 112, 176, 82 };
    s_kbd_n = 0;
    int y = y0;
    for (int r = 0; r < 4; r++) {
        const char *src = (r < 3) ? kbd_letters[r] : "0123456789";
        int x = xstarts[r];
        for (int k = 0; k < counts[r]; k++) {
            s_kbd[s_kbd_n++] = (kbd_key_t){ x, y, x + KBD_KEY_W, y + KBD_KEY_H, src[k], -1 };
            x += KBD_KEY_W + 4;
        }
        y += KBD_ROW_STEP;
    }
    int sw = 77;
    int x = 76;
    for (int i = 0; i < KBD_SPECIAL_N; i++) {
        s_kbd[s_kbd_n++] = (kbd_key_t){ x, y, x + sw, y + KBD_KEY_H, 0, i };
        x += sw + 4;
    }
}

static bool kbd_page(void)
{
    return s_page == PAGE_WIFI || s_page == PAGE_SERVER
        || s_page == PAGE_CONV || s_page == PAGE_TZ;
}

/* Keyboard top edge per page: the wifi picker needs room for its rows, the
 * text editors sit right above the keys. -1 = no keyboard on this page.   */
static int kbd_y0(void)
{
    if (s_page == PAGE_WIFI) {
        return 900;
    }
    if (kbd_page()) {
        return 440;
    }
    return -1;
}

static char *kbd_field(void)
{
    if (s_page == PAGE_WIFI) return s_pass;
    if (s_page == PAGE_SERVER) return s_url;
    if (s_page == PAGE_CONV) return s_conv;
    return s_tz;
}
static size_t kbd_field_maxlen(void)
{
    if (s_page == PAGE_WIFI) return sizeof(s_pass) - 1;
    if (s_page == PAGE_SERVER) return sizeof(s_url) - 1;
    if (s_page == PAGE_CONV) return sizeof(s_conv) - 1;
    return sizeof(s_tz) - 1;
}

static void kbd_char(char c)
{
    char *f = kbd_field();
    size_t maxlen = kbd_field_maxlen();
    size_t n = strlen(f);
    if (n >= maxlen) {
        return;
    }
    if (s_shift && c >= 'a' && c <= 'z') {
        c -= 32;
        s_shift = false;
    }
    f[n] = c;
    f[n + 1] = '\0';
}

static void kbd_del(void)
{
    char *f = kbd_field();
    size_t n = strlen(f);
    if (n) {
        f[n - 1] = '\0';
    }
}

/* --------------------------------------------------------------- scan task */
static void scan_task(void *arg)
{
    (void)arg;
    size_t n = 0;
    /* start the radio only if it is not running: restarting it on every scan
     * forced a disconnect/reconnect each time the setup page opened.        */
    esp_err_t e = ESP_OK;
    if (!jarvis_wifi_started()) {
        e = jarvis_wifi_start(jarvis_settings()->wifi_ssid,
                              jarvis_settings()->wifi_pass);
    }
    s_scanning = true;
    if (e != ESP_OK) {
        set_msg("radio unavailable");
        s_scanning = false;
        vTaskDelete(NULL);
        return;
    }
    e = jarvis_wifi_scan(s_aps, &n, sizeof(s_aps) / sizeof(s_aps[0]));
    if (e == ESP_OK) {
        s_apcnt = n;
        if (n == 0) {
            set_msg("no networks found");
        }
    } else {
        set_msg("scan failed");
    }
    s_scanning = false;
    vTaskDelete(NULL);
}

static void start_scan(void)
{
    if (s_scanning) {
        return;
    }
    s_apcnt = 0;
    s_scanning = true;   /* catch the beat before the task even runs */
    /* 20 KB stack: the esp_wifi remote scan path (RPC serialization +
     * esp_wifi_scan_get_ap_records plumbing) overflowed an 8 KB stack twice
     * with a stack-protection panic right after set_config (panel reboots
     * during normal use of the setup sheet). Cheap insurance here.          */
    if (xTaskCreatePinnedToCore(scan_task, "ui_scan", 20480, NULL, 3, NULL, 1)
        != pdPASS) {
        s_scanning = false;
        set_msg("scan: no task slots");
    }
}

/* ----------------------------------------------------------------- actions */
static void apply_wifi(void)
{
    if (s_sel < 0 || s_sel >= (int)s_apcnt) {
        set_msg("tap a network first");
        return;
    }
    jarvis_settings_set_wifi(s_aps[s_sel].ssid, s_pass);
    jarvis_wifi_start(s_aps[s_sel].ssid, s_pass);
    set_msg("connecting...");
}

static void apply_server(void)
{
    const jarvis_settings_t *c = jarvis_settings();
    esp_err_t se = jarvis_settings_set_server(s_url, c->conversation);
    ESP_LOGI(TAG, "brain url saved (%s): \"%s\"", esp_err_to_name(se), s_url);
    jarvis_ws_start(jarvis_settings()->server_url);
    set_msg(se == ESP_OK ? "brain link applying" : "url save failed");
}

static void apply_conv(void)
{
    const jarvis_settings_t *c = jarvis_settings();
    esp_err_t se = jarvis_settings_set_server(c->server_url, s_conv);
    ESP_LOGI(TAG, "wake word saved (%s): \"%s\"", esp_err_to_name(se), s_conv);
    jarvis_ws_start(jarvis_settings()->server_url);
    set_msg(se == ESP_OK ? "wake word applied" : "wake word save failed");
}

static void apply_tz(void)
{
    esp_err_t se = jarvis_settings_set_tz(s_tz);
    set_msg(se == ESP_OK ? "timezone applied" : "timezone save failed");
}

/* ------------------------------------------------------------- page values */
static void net_value(char *out, size_t cap)
{
    const jarvis_settings_t *c = jarvis_settings();
    snprintf(out, cap, "%s - %s", c->wifi_ssid[0] ? c->wifi_ssid : "(none)",
             jarvis_wifi_connected() ? "connected" : "not connected");
}

static void server_value(char *out, size_t cap)
{
    const char *u = jarvis_settings()->server_url;
    if (strncmp(u, "ws://", 5) == 0) {
        u += 5;
    } else if (strncmp(u, "wss://", 6) == 0) {
        u += 6;
    }
    snprintf(out, cap, "%.40s", u);
}

static void uptime_value(char *out, size_t cap)
{
    int64_t up = esp_timer_get_time() / 1000000;
    if (up >= 86400) {
        snprintf(out, cap, "%dd %02dh", (int)(up / 86400), (int)((up / 3600) % 24));
    } else if (up >= 3600) {
        snprintf(out, cap, "%dh %02dm", (int)(up / 3600), (int)((up / 60) % 60));
    } else {
        snprintf(out, cap, "%dm", (int)(up / 60));
    }
}

/* ------------------------------------------------------------ page drawing */
static void draw_button(uint16_t *fb, int x0, int y0, int x1, int y1,
                        uint16_t border, uint16_t textc, const char *label)
    /* aurora pill button: translucent rounded fill + hairline border */
{
    rounded_rect(fb, x0, y0, x1, y1, (y1 - y0) / 2, C_KEY, 235, border, 200);

    char up[24];
    size_t n = 0;
    for (; label[n] && n < sizeof(up) - 1; n++) {
        up[n] = (label[n] >= 'a' && label[n] <= 'z') ? (char)(label[n] - 32) : label[n];
    }
    up[n] = '\0';
    int tw = text_w(up, 0, 2);
    int bx = x0 + ((x1 - x0) - tw) / 2;
    if (bx < x0) {
        bx = x0;
    }
    int ty = y0 + ((y1 - y0) - jf_ascent[0]) / 2;
    draw_text_aa(fb, bx, ty, up, textc, 0, 2);
}

static void draw_settings_header(uint16_t *fb, const char *title)
{
    rounded_rect(fb, 24, 30, 110, 92, 31, C_KEY, 235, C_PILL_EDGE, 190);
    for (int i = 0; i < 14; i++) {              /* chevron */
        px_a(fb, 74 - i, 48 + i, C_TEXT, 240);
        px_a(fb, 74 - i, 74 - i, C_TEXT, 240);
    }
    draw_text_centered_aa(fb, 40, title, C_TEXT_HI, 0, 10);
    char clk[8];
    clock_time(clk);
    int cw = text_w(clk, 0, 2);
    draw_text_aa(fb, SCR_W - 24 - cw, 40, clk, C_TEXT_DIM, 0, 2);
}

static void draw_sheet(uint16_t *fb, int y1)
{
    rounded_rect(fb, SHEET_X0, SHEET_Y0, SHEET_X1, y1, 36,
                 RGB565(20, 26, 42), 150, C_PILL_EDGE, 130);
}

static void draw_settings_overview(uint16_t *fb, const jarvis_snapshot_t *s)
{
    const jarvis_settings_t *c = jarvis_settings();
    char v[64];

    net_value(v, sizeof(v));
    draw_row(fb, ROW_Y0, C_GREEN, 0, "Network", v);
    snprintf(v, sizeof(v), "open line - %s", c->open_line ? "on" : "off");
    draw_row(fb, ROW_Y0 + ROW_H, C_BLUE, 1, "Voice", v);
    snprintf(v, sizeof(v), "volume %d%%", c->volume);
    draw_row(fb, ROW_Y0 + 2 * ROW_H, C_AMBER, 9, "Sound", v);
    snprintf(v, sizeof(v), "brightness %d%%", c->brightness);
    draw_row(fb, ROW_Y0 + 3 * ROW_H, C_VIOLET, 2, "Display", v);
    snprintf(v, sizeof(v), "FW %s", jarvis_ota_running_version());
    draw_row(fb, ROW_Y0 + 4 * ROW_H, C_TEXT_DIM, 3, "System", v);

    const char *foot;
    uint16_t fc;
    if (s->wifi_connected && s->ws_connected) {
        foot = "ALL SERVICES ONLINE";
        fc = RGB565(120, 200, 160);
    } else if (s->wifi_connected) {
        foot = "WIFI UP - BRAIN OFFLINE";
        fc = C_AMBER;
    } else {
        foot = "OFFLINE - CHECK NETWORK";
        fc = C_RED;
    }
    draw_text_centered_aa(fb, 880, foot, fc, 0, 8);
}

static void draw_settings_network(uint16_t *fb, const jarvis_snapshot_t *s)
{
    const jarvis_settings_t *c = jarvis_settings();
    char v[64];

    snprintf(v, sizeof(v), "%.30s", c->wifi_ssid[0] ? c->wifi_ssid : "(none)");
    draw_row(fb, ROW_Y0, C_GREEN, 0, "Wi-Fi network", v);

    int8_t rssi = jarvis_wifi_rssi();
    if (rssi) {
        snprintf(v, sizeof(v), "%d dBm", rssi);
    } else {
        strlcpy(v, "-", sizeof(v));
    }
    draw_row(fb, ROW_Y0 + ROW_H, C_BLUE, 4, "Signal", v);

    server_value(v, sizeof(v));
    draw_row(fb, ROW_Y0 + 2 * ROW_H, C_BLUE, 4, "Server", v);

    if (jarvis_wifi_ip4(v, sizeof(v))) {
        draw_row(fb, ROW_Y0 + 3 * ROW_H, C_TEXT_DIM, 5, "IP address", v);
    } else {
        draw_row(fb, ROW_Y0 + 3 * ROW_H, C_TEXT_DIM, 5, "IP address", "--");
    }

    /* status card */
    int y = ROW_Y0 + 4 * ROW_H + 14;
    uint16_t col;
    const char *l1, *l2;
    static char lat[48];
    if (s->ws_connected) {
        col = C_GREEN;
        l1 = "connected to jarvis server";
        if (s->last_total_seconds > 0.0f) {
            snprintf(lat, sizeof(lat), "voice streaming - latency %d ms",
                     (int)(s->last_total_seconds * 1000.0f));
            l2 = lat;
        } else {
            l2 = "voice streaming";
        }
    } else if (s->wifi_connected) {
        col = C_AMBER;
        l1 = "wifi up - brain offline";
        l2 = "check the brain url";
    } else {
        col = C_RED;
        l1 = "offline";
        l2 = "no wifi link";
    }
    rounded_rect(fb, ROW_X0, y, ROW_X1, y + 120, 20, col, 45, col, 220);
    disc_aa(fb, ROW_X0 + 30, y + 36, 7.0f, col, 255);
    draw_text_aa(fb, ROW_X0 + 56, y + 20, l1, C_TEXT_HI, 1, 1);
    draw_text_aa(fb, ROW_X0 + 56, y + 66, l2, C_TEXT_DIM, 0, 2);
}

static void draw_settings_voice(uint16_t *fb, const jarvis_snapshot_t *s, float t,
                                float level)
{
    (void)s;
    const jarvis_settings_t *c = jarvis_settings();

    draw_label_value(fb, 204, "WAKE WORD", "");
    rounded_rect(fb, ROW_X0, 240, ROW_X1, 312, 36, C_KEY, 235, C_BLUE, 210);
    {
        char quoted[54];
        snprintf(quoted, sizeof(quoted), "\"%.40s\"", c->conversation);
        int tw = text_w(quoted, 1, 2);
        draw_text_aa(fb, (SHEET_X0 + SHEET_X1) / 2 - tw / 2, 258, quoted, C_TEXT_HI, 1, 2);
    }

    char v[16];
    snprintf(v, sizeof(v), "%d%%", c->mic_sensitivity);
    draw_label_value(fb, 350, "MICROPHONE SENSITIVITY", v);
    draw_slider(fb, 400, c->mic_sensitivity, C_BLUE);
    draw_mic_line(fb, 465, level, t);

    draw_row(fb, 520, C_AMBER, 9, "Answer voice", "JARVIS");

    /* auto-answer row = the real Open Line setting */
    draw_chip(fb, 632, C_GREEN, 8);
    draw_text_aa(fb, 148, 666, "Auto-answer", C_TEXT_HI, 1, 1);
    draw_toggle(fb, 610, 672, c->open_line);
    draw_text_aa(fb, 682, 676, c->open_line ? "on" : "off", C_TEXT_DIM, 0, 2);
    fill_thin(fb, ROW_X0, 632 + ROW_H - 6, ROW_X1, 632 + ROW_H - 5, C_HAIR);
}

static void draw_settings_sound(uint16_t *fb, const jarvis_snapshot_t *s, float t,
                                float level)
{
    const jarvis_settings_t *c = jarvis_settings();
    char v[16];

    snprintf(v, sizeof(v), "%d%%", c->volume);
    draw_label_value(fb, 204, "VOLUME", v);
    draw_slider(fb, 252, c->volume, C_BLUE);
    draw_mic_line(fb, 330, level, t);

    snprintf(v, sizeof(v), "%d%%", c->mic_sensitivity);
    draw_label_value(fb, 400, "MICROPHONE SENSITIVITY", v);
    draw_slider(fb, 448, c->mic_sensitivity, C_BLUE);

    draw_text_aa(fb, ROW_X0, 540, "speaker output - tap the bar to set",
                 C_TEXT_DIM, 0, 2);
    (void)s;
}

static void draw_settings_display(uint16_t *fb, const jarvis_snapshot_t *s)
{
    (void)s;
    const jarvis_settings_t *c = jarvis_settings();
    char v[24];

    snprintf(v, sizeof(v), "%d%%", c->brightness);
    draw_label_value(fb, 204, "BRIGHTNESS", v);
    draw_slider(fb, 252, c->brightness, C_VIOLET);
    draw_text_aa(fb, ROW_X0, 330, "panel backlight - 0 blacks the screen",
                 C_TEXT_DIM, 0, 2);

    draw_row(fb, 400, C_VIOLET, 6, "Time zone", c->tz[0] ? c->tz : "UTC");
}

static void draw_settings_system(uint16_t *fb, const jarvis_snapshot_t *s)
{
    (void)s;
    char v[48];

    snprintf(v, sizeof(v), "%s", jarvis_ota_running_version());
    draw_row(fb, ROW_Y0, C_TEXT_DIM, 3, "Firmware", v);

    uptime_value(v, sizeof(v));
    draw_row(fb, ROW_Y0 + ROW_H, C_BLUE, 6, "Uptime", v);

    uint32_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    snprintf(v, sizeof(v), "%u KB", (unsigned)(heap / 1024));
    draw_row(fb, ROW_Y0 + 2 * ROW_H, C_TEXT_DIM, 7, "Free memory", v);

    /* the one amber action */
    rounded_rect(fb, ROW_X0, 580, ROW_X1, 644, 32, RGB565(90, 62, 20), 210,
                 C_AMBER, 235);
    {
        const char *lbl = "CHECK FOR UPDATE";
        int tw = text_w(lbl, 1, 3);
        draw_text_aa(fb, (ROW_X0 + ROW_X1) / 2 - tw / 2, 594, lbl, C_AMBER, 1, 3);
    }
    draw_text_aa(fb, ROW_X0, 654, "updates arrive over the air - never forced",
                 C_TEXT_DIM, 0, 2);

    draw_button(fb, ROW_X0, 700, 380, 764, C_KEY_EDGE, C_TEXT, "RESTART");
    bool armed = (int64_t)xTaskGetTickCount() < (int64_t)s_reset_armed_until;
    if (armed) {
        rounded_rect(fb, 420, 700, ROW_X1, 764, 32, RGB565(110, 30, 30), 220,
                     C_RED, 250);
        const char *lbl = "TAP AGAIN TO ERASE";
        int tw = text_w(lbl, 0, 2);
        draw_text_aa(fb, (420 + ROW_X1) / 2 - tw / 2, 714, lbl, C_TEXT_HI, 0, 2);
    } else {
        draw_button(fb, 420, 700, ROW_X1, 764, C_RED, C_RED, "FACTORY RESET");
    }

    if (s_set_msg && (int64_t)xTaskGetTickCount() < (int64_t)s_set_msg_until) {
        draw_text_aa(fb, ROW_X0, 790, s_set_msg, C_AMBER, 0, 2);
    }
}

static void draw_settings_wifi(uint16_t *fb)
{
    int y = ROW_Y0;
    if (s_scanning) {
        draw_text_aa(fb, ROW_X0, y + 24, "scanning ...", C_BLUE, 0, 4);
        y += ROW_H;
    }
    for (int i = 0; i < (int)s_apcnt && i < 4; i++) {
        if (i == s_sel) {
            rounded_rect(fb, ROW_X0 - 8, y + 4, ROW_X1 + 8, y + ROW_H - 6, 18,
                         RGB565(0, 92, 120), 150, C_BLUE, 200);
        }
        char buf[40];
        snprintf(buf, sizeof(buf), "%.28s", s_aps[i].ssid);
        draw_row(fb, y, C_GREEN, 0, buf, "");
        char rssi[16];
        snprintf(rssi, sizeof(rssi), "%d dBm", s_aps[i].rssi);
        int rw = text_w(rssi, 0, 2);
        draw_text_aa(fb, ROW_X1 - rw, y + 40, rssi, C_TEXT_DIM, 0, 2);
        y += ROW_H;
    }
    if (!s_scanning && s_apcnt == 0) {
        draw_text_aa(fb, ROW_X0, y + 24, "no networks yet - tap RESCAN",
                     C_TEXT_DIM, 0, 3);
        y += ROW_H;
    }

    draw_text_aa(fb, ROW_X0, 700, "PASSWORD", C_TEXT_DIM, 0, 6);
    rounded_rect(fb, ROW_X0, 734, ROW_X1, 790, 28, C_KEY, 235, C_BLUE, 210);
    {
        const char *txt = s_pass[0] ? s_pass : "(empty)";
        draw_text_aa(fb, ROW_X0 + 20, 748, txt, C_TEXT, 0, 2);
    }

    draw_button(fb, ROW_X0, 810, ROW_X1, 874, C_BLUE, C_TEXT_HI, "CONNECT");

    if (s_set_msg && (int64_t)xTaskGetTickCount() < (int64_t)s_set_msg_until) {
        draw_text_aa(fb, ROW_X0, 884, s_set_msg, C_AMBER, 0, 2);
    }
}

static void draw_settings_text_page(uint16_t *fb, const char *label,
                                    const char *value, const char *button)
{
    draw_text_aa(fb, ROW_X0, 204, label, C_TEXT_DIM, 0, 6);
    rounded_rect(fb, ROW_X0, 244, ROW_X1, 300, 28, C_KEY, 235, C_BLUE, 210);
    {
        const char *txt = value[0] ? value : "(empty)";
        draw_text_aa(fb, ROW_X0 + 20, 258, txt, C_TEXT, 0, 1);
        if (((int)(xTaskGetTickCount() / 300)) & 1) {   /* live caret */
            int cx = ROW_X0 + 20 + text_w(txt, 0, 1) + 8;
            fill_rect(fb, cx, 254, cx + 4, 294, C_TEXT_HI);
        }
    }
    draw_button(fb, ROW_X0, 320, ROW_X1, 384, C_BLUE, C_TEXT_HI, button);

    if (s_set_msg && (int64_t)xTaskGetTickCount() < (int64_t)s_set_msg_until) {
        draw_text_aa(fb, ROW_X0, 394, s_set_msg, C_AMBER, 0, 2);
    }
}

static void draw_keyboard(uint16_t *fb)
{
    for (int i = 0; i < s_kbd_n; i++) {
        const kbd_key_t *k = &s_kbd[i];
        if (k->sp < 0) {
            char lbl[2] = { k->ch, '\0' };
            draw_button(fb, k->x0, k->y0, k->x1, k->y1, C_KEY_EDGE, C_TEXT, lbl);
        } else {
            bool lit = (k->sp == 0 && s_shift);
            draw_button(fb, k->x0, k->y0, k->x1, k->y1,
                        lit ? C_BLUE : C_KEY_EDGE, lit ? C_BLUE : C_TEXT,
                        kbd_special[k->sp]);
        }
    }
}

static void draw_settings(uint16_t *fb, const jarvis_snapshot_t *s, float t,
                          float level)
{
    draw_background(fb);
    draw_ribbons(fb, JVS_IDLE, 0.0f, t, 0.45f);   /* dimmed behind the sheet */

    static const char *const titles[PAGE_COUNT] = {
        "SETTINGS", "NETWORK", "VOICE", "SOUND", "DISPLAY", "SYSTEM",
        "NETWORK", "SERVER", "WAKE WORD", "TIME ZONE",
    };
    draw_settings_header(fb, titles[s_page]);

    int sheet_y1 = SHEET_Y1;
    if (s_page == PAGE_WIFI) {
        sheet_y1 = SHEET_Y1_KBD;
    } else if (s_page == PAGE_SERVER || s_page == PAGE_CONV || s_page == PAGE_TZ) {
        sheet_y1 = SHEET_Y1_MID;
    }
    draw_sheet(fb, sheet_y1);

    switch (s_page) {
    case PAGE_OVERVIEW: draw_settings_overview(fb, s); break;
    case PAGE_NETWORK:  draw_settings_network(fb, s); break;
    case PAGE_VOICE:    draw_settings_voice(fb, s, t, level); break;
    case PAGE_SOUND:    draw_settings_sound(fb, s, t, level); break;
    case PAGE_DISPLAY:  draw_settings_display(fb, s); break;
    case PAGE_SYSTEM:   draw_settings_system(fb, s); break;
    case PAGE_WIFI:     draw_settings_wifi(fb); break;
    case PAGE_SERVER:   draw_settings_text_page(fb, "BRAIN URL", s_url, "SAVE BRAIN URL"); break;
    case PAGE_CONV:     draw_settings_text_page(fb, "WAKE WORD", s_conv, "SAVE WAKE WORD"); break;
    case PAGE_TZ:       draw_settings_text_page(fb, "TIME ZONE", s_tz, "SAVE TIME ZONE"); break;
    }

    if (kbd_page()) {
        kbd_build(kbd_y0());
        draw_keyboard(fb);
    }

    /* RESCAN affordance on the picker page (header right side) */
    if (s_page == PAGE_WIFI) {
        draw_button(fb, 520, 30, 668, 92, C_KEY_EDGE, C_BLUE, "RESCAN");
    }

    /* press feedback: a bright frame around the control tapped <120 ms ago */
    if ((int64_t)xTaskGetTickCount() < (int64_t)s_press.until) {
        for (int k = 0; k < 4; k++) {
            fill_thin(fb, s_press.x0 + k, s_press.y0 + k,
                      s_press.x1 - k, s_press.y0 + 1 + k, C_TEXT_HI);
            fill_thin(fb, s_press.x0 + k, s_press.y1 - 1 - k,
                      s_press.x1 - k, s_press.y1 - k, C_TEXT_HI);
            fill_thin(fb, s_press.x0 + k, s_press.y0 + k,
                      s_press.x0 + 1 + k, s_press.y1 - k, C_TEXT_HI);
            fill_thin(fb, s_press.x1 - 1 - k, s_press.y0 + k,
                      s_press.x1 - k, s_press.y1 - k, C_TEXT_HI);
        }
    }
}

/* ------------------------------------------------------------- settings taps */
static void press_flash(int x0, int y0, int x1, int y1)
{
    s_press = (typeof(s_press)){ x0, y0, x1, y1,
                                 xTaskGetTickCount() + pdMS_TO_TICKS(120) };
}

static bool in_rect(int px, int py, int x0, int y0, int x1, int y1)
{
    return px >= x0 && px < x1 && py >= y0 && py < y1;
}

static void settings_tap(uint16_t px, uint16_t py)
{
    /* chevron: sub-page -> parent, overview -> close */
    if (px < 120 && py >= 30 && py <= 92) {
        static const int back[PAGE_COUNT] = {
            -1, PAGE_OVERVIEW, PAGE_OVERVIEW, PAGE_OVERVIEW, PAGE_OVERVIEW,
            PAGE_OVERVIEW, PAGE_NETWORK, PAGE_NETWORK, PAGE_VOICE, PAGE_DISPLAY,
        };
        int b = back[s_page];
        if (b < 0) {
            s_set_open = false;
            s_sel = -1;
        } else {
            s_page = b;
        }
        return;
    }

    /* RESCAN on the picker page header */
    if (s_page == PAGE_WIFI && in_rect(px, py, 520, 30, 668, 92)) {
        start_scan();
        return;
    }

    /* keyboard pages first: keys own the bottom of the sheet */
    if (kbd_page()) {
        kbd_build(kbd_y0());
        for (int i = 0; i < s_kbd_n; i++) {
            const kbd_key_t *k = &s_kbd[i];
            if (in_rect(px, py, k->x0 - 4, k->y0 - 3, k->x1 + 4, k->y1 + 3)) {
                if (k->sp == 0) {
                    s_shift = !s_shift;
                } else if (k->sp == KBD_SPECIAL_N - 1) {
                    kbd_del();
                } else if (k->sp > 0) {
                    kbd_char(kbd_special[k->sp][0]);
                } else {
                    kbd_char(k->ch);
                }
                press_flash(k->x0 - 4, k->y0 - 3, k->x1 + 4, k->y1 + 3);
                return;
            }
        }
    }

    switch (s_page) {
    case PAGE_OVERVIEW:
        for (int i = 0; i < 5; i++) {
            if (in_rect(px, py, SHEET_X0, ROW_Y0 + i * ROW_H,
                        SHEET_X1, ROW_Y0 + (i + 1) * ROW_H)) {
                s_page = PAGE_NETWORK + i;
                if (s_page == PAGE_NETWORK) {
                    start_scan();
                }
                return;
            }
        }
        return;

    case PAGE_NETWORK:
        if (in_rect(px, py, SHEET_X0, ROW_Y0, SHEET_X1, ROW_Y0 + ROW_H)) {
            s_page = PAGE_WIFI;
            start_scan();
            return;
        }
        if (in_rect(px, py, SHEET_X0, ROW_Y0 + 2 * ROW_H,
                    SHEET_X1, ROW_Y0 + 3 * ROW_H)) {
            s_page = PAGE_SERVER;
            return;
        }
        return;

    case PAGE_WIFI:
        for (int i = 0; i < (int)s_apcnt && i < 4; i++) {
            if (in_rect(px, py, SHEET_X0, ROW_Y0 + i * ROW_H,
                        SHEET_X1, ROW_Y0 + (i + 1) * ROW_H)) {
                s_sel = i;
                press_flash(SHEET_X0, ROW_Y0 + i * ROW_H, SHEET_X1,
                            ROW_Y0 + (i + 1) * ROW_H);
                return;
            }
        }
        if (in_rect(px, py, ROW_X0, 810, ROW_X1, 874)) {
            apply_wifi();
            press_flash(ROW_X0, 810, ROW_X1, 874);
            return;
        }
        return;

    case PAGE_SERVER:
        if (in_rect(px, py, ROW_X0, 320, ROW_X1, 384)) {
            apply_server();
            press_flash(ROW_X0, 320, ROW_X1, 384);
        }
        return;

    case PAGE_CONV:
        if (in_rect(px, py, ROW_X0, 320, ROW_X1, 384)) {
            apply_conv();
            press_flash(ROW_X0, 320, ROW_X1, 384);
        }
        return;

    case PAGE_TZ:
        if (in_rect(px, py, ROW_X0, 320, ROW_X1, 384)) {
            apply_tz();
            press_flash(ROW_X0, 320, ROW_X1, 384);
        }
        return;

    case PAGE_VOICE: {
        if (in_rect(px, py, ROW_X0, 240, ROW_X1, 312)) {   /* wake word pill */
            s_page = PAGE_CONV;
            return;
        }
        if (in_rect(px, py, ROW_X0 - 10, 386, ROW_X1 + 10, 426)) {
            int pct = (px - ROW_X0) * 100 / (ROW_X1 - ROW_X0);
            if (jarvis_settings_set_mic_sensitivity(pct) == ESP_OK) {
                jarvis_audio_set_mic_sensitivity(jarvis_settings()->mic_sensitivity);
            }
            press_flash(ROW_X0 - 10, 386, ROW_X1 + 10, 426);
            return;
        }
        if (in_rect(px, py, 600, 652, 708, 696)) {  /* auto-answer */
            esp_err_t e = jarvis_settings_set_open_line(!jarvis_settings()->open_line);
            set_msg(e == ESP_OK
                    ? (jarvis_settings()->open_line ? "auto-answer: on"
                                                    : "auto-answer: off")
                    : "auto-answer: save failed");
            press_flash(600, 652, 708, 696);
            return;
        }
        return;
    }

    case PAGE_SOUND: {
        if (in_rect(px, py, ROW_X0 - 10, 238, ROW_X1 + 10, 278)) {
            int pct = (px - ROW_X0) * 100 / (ROW_X1 - ROW_X0);
            if (jarvis_settings_set_volume(pct) == ESP_OK) {
                jarvis_audio_set_volume(jarvis_settings()->volume);
            }
            press_flash(ROW_X0 - 10, 238, ROW_X1 + 10, 278);
            return;
        }
        if (in_rect(px, py, ROW_X0 - 10, 434, ROW_X1 + 10, 474)) {
            int pct = (px - ROW_X0) * 100 / (ROW_X1 - ROW_X0);
            if (jarvis_settings_set_mic_sensitivity(pct) == ESP_OK) {
                jarvis_audio_set_mic_sensitivity(jarvis_settings()->mic_sensitivity);
            }
            press_flash(ROW_X0 - 10, 434, ROW_X1 + 10, 474);
            return;
        }
        return;
    }

    case PAGE_DISPLAY: {
        if (in_rect(px, py, ROW_X0 - 10, 238, ROW_X1 + 10, 278)) {
            int pct = (px - ROW_X0) * 100 / (ROW_X1 - ROW_X0);
            if (jarvis_settings_set_brightness(pct) == ESP_OK) {
                bsp_display_backlight_pct(jarvis_settings()->brightness);
            }
            press_flash(ROW_X0 - 10, 238, ROW_X1 + 10, 278);
            return;
        }
        if (in_rect(px, py, SHEET_X0, 400, SHEET_X1, 400 + ROW_H)) {
            s_page = PAGE_TZ;
            return;
        }
        return;
    }

    case PAGE_SYSTEM: {
        if (in_rect(px, py, ROW_X0, 580, ROW_X1, 644)) {
            if (jarvis_ota_check_async()) {
                set_msg("checking for update...");
            } else {
                set_msg("update check busy");
            }
            press_flash(ROW_X0, 580, ROW_X1, 644);
            return;
        }
        if (in_rect(px, py, ROW_X0, 700, 380, 764)) {
            set_msg("restarting...");
            press_flash(ROW_X0, 700, 380, 764);
            esp_restart();
            return;
        }
        if (in_rect(px, py, 420, 700, ROW_X1, 764)) {
            if ((int64_t)xTaskGetTickCount() < (int64_t)s_reset_armed_until) {
                set_msg("erasing everything...");
                nvs_flash_erase();
                esp_restart();
            } else {
                s_reset_armed_until = xTaskGetTickCount() + pdMS_TO_TICKS(5000);
                set_msg("factory reset erases ALL settings - tap again");
            }
            press_flash(420, 700, ROW_X1, 764);
            return;
        }
        return;
    }
    }
}

static void open_settings(void)
{
    s_set_open = true;
    s_page = PAGE_OVERVIEW;
    s_sel = -1;
    s_shift = false;
    s_apcnt = 0;
    const jarvis_settings_t *c = jarvis_settings();
    strlcpy(s_pass, c->wifi_pass, sizeof(s_pass));
    strlcpy(s_url, c->server_url, sizeof(s_url));
    strlcpy(s_conv, c->conversation, sizeof(s_conv));
    strlcpy(s_tz, c->tz, sizeof(s_tz));
}

static void main_tap(uint16_t px, uint16_t py)
{
    /* the whole top strip opens the settings sheet */
    if (py <= 110) {
        open_settings();
        return;
    }
    jarvis_state_touch_pulse();
    jarvis_turn_toggle();
}

void jarvis_ui_tap(uint16_t x, uint16_t y)
{
    /* Per-context tap rate rule (see jarvis_wake.c): the keyboard needs fast
     * re-taps — the old global 350 ms debounce swallowed every keystroke
     * during fast typing — while the full-screen toggle/gear zones stay at
     * 350 ms so one contact cannot fire twice.                            */
    static TickType_t last_wide;
    static TickType_t last_key;
    TickType_t t = xTaskGetTickCount();

    int ky = s_set_open ? kbd_y0() : -1;
    if (ky > 0 && y >= ky - 8) {
        if ((t - last_key) < pdMS_TO_TICKS(JARVIS_KBD_KEY_MS)) {
            return;
        }
        last_key = t;
    } else {
        if ((t - last_wide) < pdMS_TO_TICKS(JARVIS_TAP_DEBOUNCE_MS)) {
            return;
        }
        last_wide = t;
    }

    if (s_set_open) {
        settings_tap(x, y);
        return;
    }
    main_tap(x, y);
}

/* ------------------------------------------------------------------- task -- */

static void ui_task(void *arg)
{
    (void)arg;
    float t = 0.0f;
    float level = 0.0f;
    bool first_frame = true;

    bg_init();

    jarvis_snapshot_t snap;
    while (true) {
        uint16_t *fb = bsp_display_framebuffer();
        if (fb) {
            jarvis_state_copy(&snap);

            /* visual level: fast attack, slow release — the ribbons should
             * breathe like the mockups, not flicker with the raw RMS.      */
            float raw = jarvis_audio_mic_level();
            level += (raw - level) * (raw > level ? 0.35f : 0.10f);
            if (level > 1.0f) level = 1.0f;

            if (s_set_open) {
                draw_settings(fb, &snap, t, level);
            } else {
                draw_main(fb, &snap, t, level);
            }
            bsp_display_flush(0, 0, SCR_W, SCR_H);

            /* Black-box breadcrumb: the renderer survived one whole frame on
             * real glass. A trail that stops at "ui" with no "first_frame"
             * names the very first aurora draw as the killer. */
            if (first_frame) {
                first_frame = false;
                jarvis_diag_stage(DIAG_STAGE_UIFRAME);
            }
        }

        t += 1.0f / JARVIS_UI_FPS;
        vTaskDelay(pdMS_TO_TICKS(1000 / JARVIS_UI_FPS));
    }
}

esp_err_t jarvis_ui_init(void)
{
    BaseType_t ok = xTaskCreatePinnedToCore(ui_task, "jarvis_ui", 8192, NULL, 4,
                                            NULL, 1);
    return (ok == pdPASS) ? ESP_OK : ESP_FAIL;
}
