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
 * Settings keeps the proven sheet (scan list, on-screen keyboard, fields)
 * restyled to the same language; geometry is declared once so drawing and
 * hit-testing can never drift.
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

/* Anti-aliased rounded rectangle: translucent fill + hairline border. */
static void rounded_rect(uint16_t *fb, int x0, int y0, int x1, int y1, int r,
                         uint16_t fillc, int fill_a, uint16_t edgec, int edge_a)
{
    for (int y = y0; y < y1; y++) {
        int dy = 0;
        if (y < y0 + r) {
            dy = y0 + r - y;
        } else if (y >= y1 - r) {
            dy = y - (y1 - r - 1);
        }
        int inset = 0;
        if (dy > 0) {
            float yy = (float)r - dy + 0.5f;
            inset = r - (int)sqrtf((float)r * r - yy * yy);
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
        for (int x = x0; x < x1; x++) {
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
 * The proven setup sheet (scan list + keyboard + fields), restyled to the
 * aurora language. Geometry is shared between drawing and hit-testing.     */

#define SET_LIST_Y0   150
#define SET_ROW_H     84
#define SET_MAX_ROWS  4
#define SET_PASS_Y    500
#define SET_URL_Y     600
#define SET_TZ_Y      700
#define SET_APPLY_Y   796
#define KBD_Y0        890
#define KBD_KEY_W     74
#define KBD_KEY_H     60
#define KBD_ROW_STEP  (KBD_KEY_H + 6)

static volatile bool s_set_open;

static int           s_field;          /* 0 = wifi password, 1 = brain url, 2 = timezone */
static char          s_pass[65];
static char          s_url[161];
static char          s_tz[33];
static bool          s_shift;          /* one-shot uppercase               */
static jarvis_wifi_ap_t s_aps[8];
static size_t          s_apcnt;
static volatile bool  s_scanning;
static int            s_sel = -1;       /* selected scan index              */
static const char    *s_set_msg;
static TickType_t     s_set_msg_until;
/* Visual press feedback: the key that was just tapped lights up until this
 * tick. Without it the keyboard gives no answer at all - "dead glass".    */
static struct { int x0, y0, x1, y1; TickType_t until; } s_press;

static void set_msg(const char *m)
{
    s_set_msg = m;
    s_set_msg_until = xTaskGetTickCount() + pdMS_TO_TICKS(6000);
}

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
     * during def use of the setup sheet). Cheap insurance here.          */
    if (xTaskCreatePinnedToCore(scan_task, "ui_scan", 20480, NULL, 3, NULL, 1)
        != pdPASS) {
        s_scanning = false;
        set_msg("scan: no task slots");
    }
}

static void kbd_char(char c)
{
    char *f = (s_field == 0) ? s_pass : (s_field == 1) ? s_url : s_tz;
    size_t maxlen = (s_field == 0) ? sizeof(s_pass) - 1
                      : (s_field == 1) ? sizeof(s_url) - 1 : sizeof(s_tz) - 1;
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
    char *f = (s_field == 0) ? s_pass : (s_field == 1) ? s_url : s_tz;
    size_t n = strlen(f);
    if (n) {
        f[n - 1] = '\0';
    }
}

static void apply_fields(void)
{
    if (s_field == 0) {
        if (s_sel < 0 || s_sel >= (int)s_apcnt) {
            set_msg("tap a network first");
            return;
        }
        jarvis_settings_set_wifi(s_aps[s_sel].ssid, s_pass);
        jarvis_wifi_start(s_aps[s_sel].ssid, s_pass);
        set_msg("connecting...");
    } else if (s_field == 1) {
        const jarvis_settings_t *c = jarvis_settings();
        esp_err_t se = jarvis_settings_set_server(s_url, c->conversation);
        ESP_LOGI(TAG, "brain url saved (%s): \"%s\"", esp_err_to_name(se), s_url);
        jarvis_ws_start(jarvis_settings()->server_url);
        set_msg("brain link applying");
    } else {
        esp_err_t se = jarvis_settings_set_tz(s_tz);
        set_msg(se == ESP_OK ? "timezone applied" : "timezone save failed");
    }
}

static const char *const kbd_special[] = {
    "SHIFT", "@", ":", "/", ".", "-", "_", "DEL",
};
#define KBD_SPECIAL_N ((int)(sizeof(kbd_special) / sizeof(kbd_special[0])))
static int kbd_special_w(void)
{
    return (SCR_W - 32 - (KBD_SPECIAL_N - 1) * 4) / KBD_SPECIAL_N;
}

static const char *const kbd_letters[3] = {
    "qwertyuiop", "asdfghjkl", "zxcvbnm",
};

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

static void draw_settings(uint16_t *fb, const jarvis_snapshot_t *s, float t)
{
    (void)s;
    draw_background(fb);
    draw_ribbons(fb, JVS_IDLE, 0.0f, t, 0.45f);   /* dimmed behind the sheet */

    draw_button(fb, 24, 30, 190, 92, C_PILL_EDGE, C_TEXT, "BACK");
    draw_button(fb, 200, 30, 470, 92,
                jarvis_settings()->open_line ? C_GREEN : C_KEY_EDGE,
                jarvis_settings()->open_line ? C_GREEN : C_FAINT,
                jarvis_settings()->open_line ? "OPEN LINE ON" : "OPEN LINE OFF");
    draw_button(fb, 480, 30, 610, 92, C_KEY_EDGE, C_BLUE, "UPDATE");
    draw_button(fb, SCR_W - 180, 30, SCR_W - 24, 92, C_KEY_EDGE, C_BLUE, "RESCAN");
    fill_thin(fb, 0, 116, SCR_W, 117, C_HAIR);

    /* the floating glass sheet everything else sits on */
    rounded_rect(fb, 16, 128, SCR_W - 16, SCR_H - 16, 36,
                 RGB565(14, 20, 34), 130, C_PILL_EDGE, 110);

    /* network rows — chip + name + rssi on hairline dividers */
    int y = SET_LIST_Y0;
    if (s_scanning) {
        draw_text_aa(fb, 40, y + 24, "scanning ...", C_BLUE, 0, 4);
        y += SET_ROW_H;
    }
    for (int i = 0; i < (int)s_apcnt && i < SET_MAX_ROWS; i++) {
        if (i == s_sel) {
            rounded_rect(fb, 24, y, SCR_W - 24, y + SET_ROW_H - 6, 20,
                         RGB565(0, 92, 120), 160, C_BLUE, 220);
        }
        rounded_rect(fb, 40, y + 18, 72, y + 50, 12, C_GREEN, 235, C_GREEN, 0);
        char buf[40];
        snprintf(buf, sizeof(buf), "%.28s", s_aps[i].ssid);
        draw_text_aa(fb, 92, y + 22, buf, i == s_sel ? C_TEXT_HI : C_TEXT, 0, 3);
        char rssi[16];
        snprintf(rssi, sizeof(rssi), "%d dBm", s_aps[i].rssi);
        int rw = text_w(rssi, 0, 2);
        draw_text_aa(fb, SCR_W - 44 - rw, y + 22, rssi, C_TEXT_DIM, 0, 2);
        fill_thin(fb, 24, y + SET_ROW_H - 6, SCR_W - 24, y + SET_ROW_H - 5,
                  C_HAIR);
        y += SET_ROW_H;
    }
    if (!s_scanning && s_apcnt == 0) {
        draw_text_aa(fb, 44, y + 24, "no networks yet", C_TEXT_DIM, 0, 3);
    }

    /* fields — glass bars */
    draw_text_aa(fb, 24, SET_PASS_Y, "PASSWORD", C_TEXT_DIM, 0, 6);
    rounded_rect(fb, 24, SET_PASS_Y + 34, SCR_W - 24, SET_PASS_Y + 86, 26,
                 C_KEY, 235, s_field == 0 ? C_BLUE : C_KEY_EDGE, 210);
    {
        const char *txt = s_pass[0] ? s_pass : "(empty)";
        draw_text_aa(fb, 44, SET_PASS_Y + 48, txt, C_TEXT, 0, 2);
        if (s_field == 0 && (((int)(t * 2.0f)) & 1)) {   /* live caret */
            int cx = 44 + text_w(txt, 0, 2) + 8;
            fill_rect(fb, cx, SET_PASS_Y + 46, cx + 4, SET_PASS_Y + 78, C_TEXT_HI);
        }
    }

    draw_text_aa(fb, 24, SET_URL_Y, "BRAIN URL", C_TEXT_DIM, 0, 6);
    rounded_rect(fb, 24, SET_URL_Y + 34, SCR_W - 24, SET_URL_Y + 86, 26,
                 C_KEY, 235, s_field == 1 ? C_BLUE : C_KEY_EDGE, 210);
    {
        const char *txt = s_url[0] ? s_url : "(empty)";
        draw_text_aa(fb, 44, SET_URL_Y + 48, txt, C_TEXT, 0, 1);
        if (s_field == 1 && (((int)(t * 2.0f)) & 1)) {
            int cx = 44 + text_w(txt, 0, 1) + 8;
            fill_rect(fb, cx, SET_URL_Y + 44, cx + 4, SET_URL_Y + 78, C_TEXT_HI);
        }
    }

    draw_text_aa(fb, 24, SET_TZ_Y, "TIME ZONE", C_TEXT_DIM, 0, 6);
    rounded_rect(fb, 24, SET_TZ_Y + 34, SCR_W - 24, SET_TZ_Y + 86, 26,
                 C_KEY, 235, s_field == 2 ? C_BLUE : C_KEY_EDGE, 210);
    {
        const char *txt = s_tz[0] ? s_tz : "UTC";
        draw_text_aa(fb, 44, SET_TZ_Y + 48, txt, C_TEXT, 0, 2);
        if (s_field == 2 && (((int)(t * 2.0f)) & 1)) {
            int cx = 44 + text_w(txt, 0, 2) + 8;
            fill_rect(fb, cx, SET_TZ_Y + 44, cx + 4, SET_TZ_Y + 78, C_TEXT_HI);
        }
    }

    draw_button(fb, 24, SET_APPLY_Y, SCR_W - 24, SET_APPLY_Y + 64,
                s_field == 0 ? C_BLUE : C_KEY_EDGE, C_TEXT_HI,
                s_field == 0 ? "CONNECT"
                : (s_field == 1) ? "SAVE BRAIN URL" : "SAVE TIME ZONE");

    if (s_set_msg &&
        (int)(xTaskGetTickCount() - s_set_msg_until) < 0) {
        draw_text_aa(fb, 24, SET_APPLY_Y + 74, s_set_msg, C_AMBER, 0, 2);
    }

    /* ---------------- keyboard ---------------- */
    int yk = KBD_Y0;
    for (int r = 0; r < 3; r++) {
        int count = strlen(kbd_letters[r]);
        int row_w = count * KBD_KEY_W + (count - 1) * 4;
        int x = (SCR_W - row_w) / 2;
        for (int k = 0; k < count; k++) {
            char lbl[2] = { kbd_letters[r][k], '\0' };
            draw_button(fb, x, yk, x + KBD_KEY_W, yk + KBD_KEY_H, C_KEY_EDGE,
                        C_TEXT, lbl);
            x += KBD_KEY_W + 4;
        }
        yk += KBD_ROW_STEP;
    }
    /* digits */
    int x = 16;
    for (int i = 0; i < 10; i++) {
        char lbl[2] = { (char)('0' + i), '\0' };
        draw_button(fb, x, yk, x + KBD_KEY_W, yk + KBD_KEY_H, C_KEY_EDGE,
                    C_TEXT, lbl);
        x += KBD_KEY_W + 4;
    }
    yk += KBD_ROW_STEP;
    /* special row: one table drives both drawing and hit-testing */
    for (int i = 0; i < KBD_SPECIAL_N; i++) {
        int x0 = 16 + i * (kbd_special_w() + 4);
        bool lit = (i == 0 && s_shift);
        draw_button(fb, x0, yk, x0 + kbd_special_w(), yk + KBD_KEY_H,
                    lit ? C_BLUE : C_KEY_EDGE, lit ? C_BLUE : C_TEXT,
                    kbd_special[i]);
    }

    /* press feedback: a thick bright frame around the key tapped <120ms ago */
    if ((int)(xTaskGetTickCount() - s_press.until) < 0) {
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

/* -------------------------------------------------- settings taps --------- */

static void settings_tap(uint16_t px, uint16_t py)
{
    if (px < 200 && py >= 30 && py <= 92) {
        s_set_open = false;
        s_sel = -1;
        return;
    }
    if (px >= SCR_W - 190 && py >= 30 && py <= 92) {
        start_scan();
        return;
    }
    if (px >= 200 && px < 470 && py >= 30 && py <= 92) {
        esp_err_t e = jarvis_settings_set_open_line(!jarvis_settings()->open_line);
        set_msg(e == ESP_OK
                ? (jarvis_settings()->open_line ? "open line: on"
                                                : "open line: off")
                : "open line: save failed");
        return;
    }
    if (px >= 476 && px < 614 && py >= 30 && py <= 92) {
        if (jarvis_ota_check_async()) {
            set_msg("checking for update...");
        } else {
            set_msg("update check busy");
        }
        return;
    }

    /* network rows */
    int y = SET_LIST_Y0;
    for (int i = 0; i < (int)s_apcnt && i < SET_MAX_ROWS; i++) {
        if (py >= y && py < y + SET_ROW_H - 6) {
            s_sel = i;
            s_field = 0;
            return;
        }
        y += SET_ROW_H;
    }

    /* fields */
    if (py >= SET_PASS_Y && py < SET_PASS_Y + 92) {
        s_field = 0;
        return;
    }
    if (py >= SET_URL_Y && py < SET_URL_Y + 92) {
        s_field = 1;
        return;
    }
    if (py >= SET_TZ_Y && py < SET_TZ_Y + 92) {
        s_field = 2;
        return;
    }
    /* apply */
    if (py >= SET_APPLY_Y && py < SET_APPLY_Y + 64) {
        apply_fields();
        return;
    }
    if (py < KBD_Y0) {
        return;
    }

    /* keyboard rows. Hit rects are expanded to touch each other (the 4 px
     * gaps and 6 px row gaps are dead zones no finger should have to hit);
     * every accepted key lights up for ~120 ms (s_press) so the keyboard
     * ANSWERS the finger.                                              */
    TickType_t now_t = xTaskGetTickCount();
    int yk = KBD_Y0;
    for (int r = 0; r < 3; r++) {
        if (py >= yk - 3 && py < yk + KBD_KEY_H + 3) {
            int count = strlen(kbd_letters[r]);
            int row_w = count * KBD_KEY_W + (count - 1) * 4;
            int x = (SCR_W - row_w) / 2;
            for (int k = 0; k < count; k++) {
                if (px >= x - 4 && px < x + KBD_KEY_W + 4) {
                    kbd_char(kbd_letters[r][k]);
                    s_press = (typeof(s_press)){ x - 4, yk - 3,
                                                x + KBD_KEY_W + 4,
                                                yk + KBD_KEY_H + 3,
                                                now_t + pdMS_TO_TICKS(120) };
                    return;
                }
                x += KBD_KEY_W + 4;
            }
        }
        yk += KBD_ROW_STEP;
    }
    if (py >= yk - 3 && py < yk + KBD_KEY_H + 3) {
        int x = 16;
        for (int i = 0; i < 10; i++) {
            if (px >= x - 4 && px < x + KBD_KEY_W + 4) {
                kbd_char((char)('0' + i));
                s_press = (typeof(s_press)){ x - 4, yk - 3,
                                            x + KBD_KEY_W + 4,
                                            yk + KBD_KEY_H + 3,
                                            now_t + pdMS_TO_TICKS(120) };
                return;
            }
            x += KBD_KEY_W + 4;
        }
        return;
    }
    yk += KBD_ROW_STEP;
    if (py >= yk - 3 && py < yk + KBD_KEY_H + 3) {
        for (int i = 0; i < KBD_SPECIAL_N; i++) {
            int x0 = 16 + i * (kbd_special_w() + 4);
            int x1 = x0 + kbd_special_w();
            if (px >= x0 - 4 && px < x1 + 4) {
                if (i == 0) {
                    s_shift = !s_shift;
                } else if (i == KBD_SPECIAL_N - 1) {
                    kbd_del();
                } else {
                    kbd_char(kbd_special[i][0]);
                }
                s_press = (typeof(s_press)){ x0 - 4, yk - 3, x1 + 4,
                                            yk + KBD_KEY_H + 3,
                                            now_t + pdMS_TO_TICKS(120) };
                return;
            }
        }
        return;
    }
}

/* --------------------------------------- main-screen tap routing ------------ */

static void open_settings(void)
{
    s_set_open = true;
    s_sel = -1;
    const jarvis_settings_t *c = jarvis_settings();
    strlcpy(s_pass, c->wifi_pass, sizeof(s_pass));
    strlcpy(s_url, c->server_url, sizeof(s_url));
    strlcpy(s_tz, c->tz, sizeof(s_tz));
    s_field = 0;
    start_scan();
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

    if (s_set_open && y >= KBD_Y0) {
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
                draw_settings(fb, &snap, t);
            } else {
                draw_main(fb, &snap, t, level);
            }
            bsp_display_flush(0, 0, SCR_W, SCR_H);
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
