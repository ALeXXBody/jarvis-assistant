#include "jarvis_settings.h"
#include "jarvis_config.h"

#include <string.h>
#include <time.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "settings";
static const char *NVS_NS = "jarvis";

static jarvis_settings_t s_cfg;

/* Push the stored timezone into libc so localtime_r() follows it. */
static void apply_tz(void)
{
    setenv("TZ", s_cfg.tz[0] ? s_cfg.tz : "UTC", 1);
    tzset();
}

static void load_str(nvs_handle_t h, const char *key, char *dst, size_t cap, const char *dflt)
{
    size_t len = cap;
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) {
        strlcpy(dst, dflt, cap);
    } else {
        dst[cap - 1] = '\0';
    }
}

esp_err_t jarvis_settings_init(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no NVS namespace yet (%s); using defaults", esp_err_to_name(err));
        strlcpy(s_cfg.wifi_ssid, JARVIS_DEFAULT_WIFI_SSID, sizeof(s_cfg.wifi_ssid));
        strlcpy(s_cfg.wifi_pass, JARVIS_DEFAULT_WIFI_PASS, sizeof(s_cfg.wifi_pass));
        strlcpy(s_cfg.server_url, JARVIS_DEFAULT_SERVER, sizeof(s_cfg.server_url));
        strlcpy(s_cfg.ota_url, JARVIS_DEFAULT_OTA_URL, sizeof(s_cfg.ota_url));
        strlcpy(s_cfg.conversation, JARVIS_DEFAULT_CONVERSATION, sizeof(s_cfg.conversation));
        strlcpy(s_cfg.tz, "UTC", sizeof(s_cfg.tz));
        s_cfg.volume = 75;
        s_cfg.brightness = 80;
        s_cfg.mic_sensitivity = 65;
        s_cfg.open_line = JARVIS_DEFAULT_OPEN_LINE;
        apply_tz();
        return ESP_OK;
    }

    load_str(h, "wifi_ssid", s_cfg.wifi_ssid, sizeof(s_cfg.wifi_ssid), JARVIS_DEFAULT_WIFI_SSID);
    load_str(h, "wifi_pass", s_cfg.wifi_pass, sizeof(s_cfg.wifi_pass), JARVIS_DEFAULT_WIFI_PASS);
    load_str(h, "server_url", s_cfg.server_url, sizeof(s_cfg.server_url), JARVIS_DEFAULT_SERVER);
    load_str(h, "ota_url", s_cfg.ota_url, sizeof(s_cfg.ota_url), JARVIS_DEFAULT_OTA_URL);
    load_str(h, "conversation", s_cfg.conversation, sizeof(s_cfg.conversation), JARVIS_DEFAULT_CONVERSATION);
    load_str(h, "tz", s_cfg.tz, sizeof(s_cfg.tz), "UTC");
    int32_t vol = 75;
    if (nvs_get_i32(h, "volume", &vol) != ESP_OK) {
        vol = 75;
    }
    s_cfg.volume = (int)vol;
    int32_t bri = 80;
    if (nvs_get_i32(h, "brightness", &bri) != ESP_OK) {
        bri = 80;
    }
    s_cfg.brightness = (int)bri;
    int32_t mic = 65;
    if (nvs_get_i32(h, "mic_sens", &mic) != ESP_OK) {
        mic = 65;
    }
    s_cfg.mic_sensitivity = (int)mic;
    uint8_t ol = JARVIS_DEFAULT_OPEN_LINE ? 1 : 0;
    nvs_get_u8(h, "open_line", &ol);
    s_cfg.open_line = ol != 0;
    nvs_close(h);
    apply_tz();

    /* One-time OTA-source migration. Panels flashed before v0.1.13 carry the
     * GitHub "releases/latest/download/" base, which resolves through an
     * HTTP redirect the panel's HTTP stack fails to follow - the URL the
     * field log kept rejecting with "HTTP 302". Shift them to the GitHub
     * Pages mirror of the same release assets, which is a plain 200 GET.  */
    static const char LEGACY_OTA[] =
        "https://github.com/ALeXXBody/jarvis-assistant/releases/latest/download/";
    if (strcmp(s_cfg.ota_url, LEGACY_OTA) == 0) {
        nvs_handle_t wh;
        if (nvs_open(NVS_NS, NVS_READWRITE, &wh) == ESP_OK) {
            nvs_set_str(wh, "ota_url", JARVIS_DEFAULT_OTA_URL);
            nvs_commit(wh);
            nvs_close(wh);
        }
        strlcpy(s_cfg.ota_url, JARVIS_DEFAULT_OTA_URL, sizeof(s_cfg.ota_url));
        ESP_LOGI(TAG, "ota_url migrated to the direct (no-redirect) mirror");
    }

    ESP_LOGI(TAG, "settings: ssid='%s' server='%s' conv='%s' vol=%d",
             s_cfg.wifi_ssid, s_cfg.server_url, s_cfg.conversation, s_cfg.volume);
    ESP_LOGI(TAG, "settings: ota_url='%s'", s_cfg.ota_url);
    return ESP_OK;
}

const jarvis_settings_t *jarvis_settings(void)
{
    return &s_cfg;
}

esp_err_t jarvis_settings_save(const jarvis_settings_t *s)
{
    if (!s) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_str(h, "wifi_ssid", s->wifi_ssid);
    nvs_set_str(h, "wifi_pass", s->wifi_pass);
    nvs_set_str(h, "server_url", s->server_url);
    nvs_set_str(h, "ota_url", s->ota_url);
    nvs_set_str(h, "conversation", s->conversation);
    nvs_set_str(h, "tz", s->tz[0] ? s->tz : "UTC");
    nvs_set_i32(h, "volume", s->volume);
    nvs_set_i32(h, "brightness", s->brightness);
    nvs_set_i32(h, "mic_sens", s->mic_sensitivity);
    nvs_set_u8(h, "open_line", s->open_line ? 1 : 0);
    err = nvs_commit(h);
    nvs_close(h);
    if (err == ESP_OK) {
        s_cfg = *s;
        apply_tz();
    }
    return err;
}

esp_err_t jarvis_settings_set_wifi(const char *ssid, const char *pass)
{
    jarvis_settings_t s = s_cfg;
    strlcpy(s.wifi_ssid, ssid ? ssid : "", sizeof(s.wifi_ssid));
    strlcpy(s.wifi_pass, pass ? pass : "", sizeof(s.wifi_pass));
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_server(const char *url, const char *conversation)
{
    jarvis_settings_t s = s_cfg;
    if (url) {
        strlcpy(s.server_url, url, sizeof(s.server_url));
    }
    if (conversation) {
        strlcpy(s.conversation, conversation, sizeof(s.conversation));
    }
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_ota_url(const char *url)
{
    jarvis_settings_t s = s_cfg;
    if (url) {
        strlcpy(s.ota_url, url, sizeof(s.ota_url));
    }
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_open_line(bool on)
{
    jarvis_settings_t s = *jarvis_settings();
    s.open_line = on;
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_tz(const char *tz)
{
    jarvis_settings_t s = s_cfg;
    if (tz && tz[0]) {
        strlcpy(s.tz, tz, sizeof(s.tz));
    } else {
        strlcpy(s.tz, "UTC", sizeof(s.tz));
    }
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_volume(int volume)
{
    jarvis_settings_t s = s_cfg;
    if (volume < 0) {
        volume = 0;
    }
    if (volume > 100) {
        volume = 100;
    }
    s.volume = volume;
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_brightness(int percent)
{
    jarvis_settings_t s = s_cfg;
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    s.brightness = percent;
    return jarvis_settings_save(&s);
}

esp_err_t jarvis_settings_set_mic_sensitivity(int percent)
{
    jarvis_settings_t s = s_cfg;
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    s.mic_sensitivity = percent;
    return jarvis_settings_save(&s);
}
