/* PC harness: compiles the REAL shipping jarvis_ui.c (via #include) against
 * stubs and dumps framebuffer frames as raw RGB565 for PNG conversion.
 * Pixel-accurate verification of the aurora renderer without a panel.      */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bsp_guition.h"

#include "jarvis_state.h"
#include "jarvis_settings.h"
#include "jarvis_wifi.h"

#define W 800
#define H 1280
static uint16_t s_fb[W * H];

/* ------------------------------------------------------------- freertos -- */
static TickType_t s_tick = 1000;
TickType_t xTaskGetTickCount(void) { return s_tick; }
void vTaskDelay(TickType_t t) { s_tick += t; }
void vTaskDelete(void *task) { (void)task; }
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name,
                                   uint32_t stack, void *arg,
                                   UBaseType_t prio, void **handle, int core)
{
    (void)name; (void)stack; (void)prio; (void)handle; (void)core;
    fn(arg);                 /* run synchronously: scans finish at once */
    return pdPASS;
}

/* ----------------------------------------------------------------- bsp -- */
uint16_t *bsp_display_framebuffer(void) { return s_fb; }
esp_err_t bsp_display_flush(int x0, int y0, int x1, int y1)
{
    (void)x0; (void)y0; (void)x1; (void)y1;
    return ESP_OK;
}

/* --------------------------------------------------------------- state -- */
static jarvis_snapshot_t g_snap;
void jarvis_state_copy(jarvis_snapshot_t *out) { *out = g_snap; }
void jarvis_state_touch_pulse(void) { }

/* --------------------------------------------------------------- audio -- */
static float g_level;
float jarvis_audio_mic_level(void) { return g_level; }

/* --------------------------------------------------------------- turn -- */
void jarvis_turn_toggle(void) { }

/* ----------------------------------------------------------- settings -- */
static jarvis_settings_t g_cfg;
const jarvis_settings_t *jarvis_settings(void) { return &g_cfg; }
esp_err_t jarvis_settings_set_wifi(const char *ssid, const char *pass)
{
    strlcpy(g_cfg.wifi_ssid, ssid, sizeof(g_cfg.wifi_ssid));
    strlcpy(g_cfg.wifi_pass, pass, sizeof(g_cfg.wifi_pass));
    return ESP_OK;
}
esp_err_t jarvis_settings_set_server(const char *url, const char *conv)
{
    strlcpy(g_cfg.server_url, url, sizeof(g_cfg.server_url));
    strlcpy(g_cfg.conversation, conv, sizeof(g_cfg.conversation));
    return ESP_OK;
}
esp_err_t jarvis_settings_set_tz(const char *tz)
{
    strlcpy(g_cfg.tz, tz, sizeof(g_cfg.tz));
    return ESP_OK;
}
esp_err_t jarvis_settings_set_open_line(bool on)
{
    g_cfg.open_line = on;
    return ESP_OK;
}

/* ---------------------------------------------------------------- wifi -- */
bool jarvis_wifi_started(void) { return true; }
esp_err_t jarvis_wifi_start(const char *ssid, const char *pass)
{
    (void)ssid; (void)pass;
    return ESP_OK;
}
esp_err_t jarvis_wifi_scan(jarvis_wifi_ap_t *out, size_t *cnt, size_t max)
{
    static const char *names[] = { "IoT", "HomeNet_5G", "ESP-Admin", "guest-24" };
    static const int8_t rssis[] = { -41, -58, -70, -81 };
    size_t n = 4 < max ? 4 : max;
    for (size_t i = 0; i < n; i++) {
        strlcpy(out[i].ssid, names[i], sizeof(out[i].ssid));
        out[i].rssi = rssis[i];
    }
    *cnt = n;
    return ESP_OK;
}

/* ------------------------------------------------------------------ ws -- */
esp_err_t jarvis_ws_start(const char *url) { (void)url; return ESP_OK; }

/* ----------------------------------------------------------------- ota -- */
static const char *g_version = "0.1.18";
const char *jarvis_ota_running_version(void) { return g_version; }
bool jarvis_ota_check_async(void) { return true; }

/* ============================ the real renderer =========================== */
#include "jarvis_ui.c"

/* ----------------------------------------------------------------- dump -- */
static void dump(const char *name)
{
    char path[128];
    snprintf(path, sizeof(path), "/tmp/opencode/simc/%s.rgb", name);
    FILE *f = fopen(path, "wb");
    fwrite(s_fb, 2, W * H, f);
    fclose(f);
    printf("wrote %s\n", path);
}

static void frame(jarvis_state_t st, float t, float level, const char *name)
{
    g_snap.state = st;
    g_level = level;
    s_tick += 50;
    draw_main(s_fb, &g_snap, t, level);
    dump(name);
}

int main(void)
{
    setenv("TZ", "UTC", 1);
    tzset();

    strlcpy(g_cfg.wifi_ssid, "IoT", sizeof(g_cfg.wifi_ssid));
    strlcpy(g_cfg.wifi_pass, "supersecret", sizeof(g_cfg.wifi_pass));
    strlcpy(g_cfg.server_url, "ws://192.168.50.200:8765/ws",
            sizeof(g_cfg.server_url));
    strlcpy(g_cfg.conversation, "jarvis", sizeof(g_cfg.conversation));
    strlcpy(g_cfg.tz, "UTC", sizeof(g_cfg.tz));
    g_cfg.volume = 75;
    g_cfg.open_line = true;

    g_snap.wifi_connected = true;
    g_snap.ws_connected = true;

    bg_init();

    /* main screen: the approved M2 states */
    g_snap.user_text[0] = g_snap.reply_text[0] = g_snap.error[0] = '\0';
    frame(JVS_IDLE, 0.0f, 0.0f, "m2_idle");
    frame(JVS_IDLE, 6.0f, 0.0f, "m2_idle_drift");

    strlcpy(g_snap.user_text, "what's the weather tomorrow",
            sizeof(g_snap.user_text));
    frame(JVS_LISTENING, 1.4f, 0.45f, "m2_listen_soft");
    frame(JVS_LISTENING, 2.2f, 0.70f, "m2_listen_mid");
    frame(JVS_LISTENING, 3.1f, 0.95f, "m2_listen_loud");

    frame(JVS_THINKING, 4.0f, 0.10f, "m2_thinking");

    strlcpy(g_snap.reply_text,
            "Partly cloudy tomorrow, around 21 degrees in the afternoon.",
            sizeof(g_snap.reply_text));
    frame(JVS_SPEAKING, 5.0f, 0.30f, "m2_speaking");

    g_snap.ws_connected = false;
    strlcpy(g_snap.error, "wifi: connection lost", sizeof(g_snap.error));
    frame(JVS_ERROR, 5.5f, 0.0f, "m2_error");
    g_snap.ws_connected = true;
    g_snap.error[0] = '\0';

    /* settings sheet */
    open_settings();
    s_tick += 50;
    draw_settings(s_fb, &g_snap, 1.0f);
    dump("settings_net");

    /* pick network 0, type a password via taps (verifies hit rects) */
    settings_tap(400, SET_LIST_Y0 + 20);          /* select first AP       */
    settings_tap(400, SET_PASS_Y + 50);           /* focus password field  */
    for (int i = 0; i < 4; i++) {
        settings_tap(16 + 3 * (74 + 4) + 37, KBD_Y0 + 3 * (60 + 6) + 30);
    }
    s_press.until = xTaskGetTickCount() + 100;    /* keep press glow alive */
    s_tick += 50;
    draw_settings(s_fb, &g_snap, 2.0f);
    dump("settings_typed");

    /* timezone field + keyboard focus */
    settings_tap(400, SET_TZ_Y + 50);
    s_tick += 50;
    draw_settings(s_fb, &g_snap, 3.0f);
    dump("settings_tz");

    printf("done\n");
    return 0;
}
