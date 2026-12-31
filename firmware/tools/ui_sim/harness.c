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
static int g_backlight = 80;
void bsp_display_backlight_pct(int percent) { g_backlight = percent; }

/* --------------------------------------------------------------- state -- */
static jarvis_snapshot_t g_snap;
void jarvis_state_copy(jarvis_snapshot_t *out) { *out = g_snap; }
void jarvis_state_touch_pulse(void) { }

/* --------------------------------------------------------------- audio -- */
static float g_level;
float jarvis_audio_mic_level(void) { return g_level; }
void jarvis_audio_set_volume(int percent) { (void)percent; }
void jarvis_audio_set_mic_sensitivity(int percent) { (void)percent; }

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
esp_err_t jarvis_settings_set_volume(int volume)
{
    g_cfg.volume = volume;
    return ESP_OK;
}
esp_err_t jarvis_settings_set_brightness(int percent)
{
    g_cfg.brightness = percent;
    return ESP_OK;
}
esp_err_t jarvis_settings_set_mic_sensitivity(int percent)
{
    g_cfg.mic_sensitivity = percent;
    return ESP_OK;
}
esp_err_t jarvis_settings_set_open_line(bool on)
{
    g_cfg.open_line = on;
    return ESP_OK;
}

/* ---------------------------------------------------------------- wifi -- */
bool jarvis_wifi_started(void) { return true; }
bool jarvis_wifi_connected(void) { return g_snap.wifi_connected; }
bool jarvis_wifi_ip4(char *out, size_t cap)
{
    if (!g_snap.wifi_connected) {
        return false;
    }
    strlcpy(out, "192.168.50.212", cap);
    return true;
}
int8_t jarvis_wifi_rssi(void) { return g_snap.wifi_connected ? -53 : 0; }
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
static const char *g_version = "0.1.19";
const char *jarvis_ota_running_version(void) { return g_version; }
bool jarvis_ota_check_async(void) { return true; }

/* ------------------------------------------------- misc idf stubs ------- */
int64_t esp_timer_get_time(void) { return (int64_t)7320 * 1000000; }  /* 2h02m */
uint32_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 184 * 1024; }
void esp_restart(void) { printf("[stub] esp_restart\n"); }
esp_err_t nvs_flash_erase(void) { printf("[stub] nvs_flash_erase\n"); return 0; }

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

static void set_frame(float t, float level, const char *name)
{
    s_tick += 50;
    draw_settings(s_fb, &g_snap, t, level);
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
    g_cfg.brightness = 80;
    g_cfg.mic_sensitivity = 65;
    g_cfg.open_line = true;

    g_snap.wifi_connected = true;
    g_snap.ws_connected = true;
    g_snap.last_total_seconds = 2.9f;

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

    /* settings: the approved design4 sub-page system, driven through real
     * taps so the hit rects are verified too.                              */
    open_settings();
    set_frame(1.0f, 0.2f, "set_overview");

    settings_tap(400, ROW_Y0 + 20);                 /* Network row -> scan */
    set_frame(1.5f, 0.2f, "set_network");

    settings_tap(400, ROW_Y0 + 20);                 /* Wi-Fi row -> picker */
    settings_tap(400, ROW_Y0 + 20);                 /* select first AP     */
    settings_tap(688, 930);                         /* keyboard 'p'        */
    s_press.until = xTaskGetTickCount() + 100;      /* keep press glow     */
    set_frame(2.0f, 0.2f, "set_wifi");

    settings_tap(60, 60);                           /* chevron -> network  */
    settings_tap(400, ROW_Y0 + 2 * ROW_H + 20);     /* Server row -> editor */
    set_frame(2.5f, 0.2f, "set_server");

    settings_tap(60, 60);                           /* chevron -> network  */
    settings_tap(60, 60);                           /* chevron -> overview */
    settings_tap(400, ROW_Y0 + ROW_H + 20);         /* Voice row           */
    settings_tap(430, 406);                         /* mic sensitivity slider */
    set_frame(3.0f, 0.55f, "set_voice");

    settings_tap(60, 60);
    settings_tap(400, ROW_Y0 + 2 * ROW_H + 20);     /* Sound row           */
    set_frame(3.5f, 0.40f, "set_sound");

    settings_tap(60, 60);
    settings_tap(400, ROW_Y0 + 3 * ROW_H + 20);     /* Display row         */
    set_frame(4.0f, 0.2f, "set_display");

    settings_tap(400, 440);                         /* Time zone row -> editor */
    set_frame(4.5f, 0.2f, "set_tz");

    settings_tap(60, 60);                           /* chevron -> display  */
    settings_tap(60, 60);                           /* chevron -> overview */
    settings_tap(400, ROW_Y0 + 4 * ROW_H + 20);     /* System row          */
    set_frame(5.0f, 0.2f, "set_system");

    printf("done (backlight stub at %d%%)\n", g_backlight);
    return 0;
}
