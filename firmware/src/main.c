/*
 * JARVIS satellite — application entry point.
 *
 * Boot order matters:
 *   log capture + NVS + settings + state  ->  netif/event loop
 *   ->  Wi-Fi join + WebUI EARLY (so a later crash is still observable)
 *   ->  BSP (display, touch, audio, LED, battery)
 *   ->  UI task, audio tasks, turn engine
 *   ->  WebSocket client to the brain (assistant host)
 *   ->  trigger tasks (touch tap + serial console)
 *   ->  rollback confirm (after a 3 s survive-window) + OTA auto-check
 *
 * Every stage is breadcrumb-written to NVS (jarvis_diag) before it runs: an
 * image that crashes before Wi-Fi has an IP still leaves its trail for the
 * next, healthy boot to read.
 *
 * Peripheral bring-up failures are logged, not fatal: on a bench board with a
 * panel still warming up we still want the serial console and WS link alive.
 *
 * Debug aid: 10 s after boot a "boot report" line re-states the outcome of
 * every bring-up step — because the early-boot log is invisible when the
 * serial console / browser page only attaches after the panel is running
 * (main.c, boot_recap_task).
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "bsp_guition.h"
#include "jarvis_config.h"
#include "jarvis_settings.h"
#include "jarvis_state.h"
#include "jarvis_ui.h"
#include "jarvis_audio.h"
#include "jarvis_turn.h"
#include "jarvis_ws.h"
#include "jarvis_wifi.h"
#include "jarvis_wake.h"
#include "jarvis_ota.h"
#include "jarvis_webui.h"
#include "jarvis_diag.h"

/* JARVIS_PROBE (build flag, env:jarvis-panel-probe) strips every panel-hardware
 * stage out of bring-up: no display, touch, LED, battery, renderer, audio, turn
 * engine or wake source. What survives is exactly what IDF and the bootloader
 * must get through before and around app_main, plus NVS / settings / net / Wi-Fi
 * / WebUI / OTA so the panel stays reachable and reports what it saw.
 *
 * One experiment, one question: every OTA image since 0.1.17 dies before the
 * FIRST statement of app_main, and only two things can be responsible — the
 * bootloader physically in flash (which OTA structurally cannot replace), or our
 * own heavy bring-up. A probe that lands proves it was the bring-up and OTA is
 * fixable in software; a probe that dies identically proves it is the flashed
 * bootloader and no amount of source changes will ever land. */
#ifndef JARVIS_PROBE
#define JARVIS_PROBE 0
#endif

static const char *TAG = "jarvis";

/* Outcome of each bring-up step; re-reported by the boot report. */
static struct {
    bool display, touch, led, battery, ui, audio, ws, wifi, wake;
    bool psram, ota, webui;
} s_boot;

/* Log-and-continue bring-up: log failures, record outcome. */
static void try_log(const char *what, esp_err_t e, bool *ok)
{
    *ok = (e == ESP_OK);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "%s failed: %s (continuing)", what, esp_err_to_name(e));
    }
}

#if !JARVIS_PROBE
static int battery_pct_from_volts(float v)
{
    /* Simple Li-ion curve anchor points (resting, rough). */
    if (v <= 3.30f) return 0;
    if (v >= 4.20f) return 100;
    return (int)((v - 3.30f) * 100.0f / (4.20f - 3.30f));
}

static void battery_task(void *arg)
{
    (void)arg;
    while (true) {
        float v = bsp_battery_voltage();
        if (v > 0.1f) {
            jarvis_state_set_battery(battery_pct_from_volts(v));
        }
        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}
#endif /* !JARVIS_PROBE */

static void banner(void)
{
    esp_chip_info_t info;
    esp_chip_info(&info);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    s_boot.psram = (esp_psram_get_size() >= 1024 * 1024);

    ESP_LOGI(TAG, "==================================================");
    ESP_LOGI(TAG, " J.A.R.V.I.S. satellite  fw %s", jarvis_ota_running_version());
    ESP_LOGI(TAG, " chip=%d cores=%d rev=%d.%d", info.model, info.cores,
             info.revision / 100, info.revision % 100);
    ESP_LOGI(TAG, " flash=%luMB psram=%luKB",
             (unsigned long)(flash / (1024 * 1024)),
             (unsigned long)(esp_psram_get_size() / 1024));
    ESP_LOGI(TAG, "==================================================");
}

/* Re-states bring-up results ~10 s after boot, when an attached console or
 * browser page can actually see them (the boot-time lines are unrecoverable
 * otherwise). Call sites that matter to the black-screen diagnosis are
 * explicit; this runs once and exits. */
static void boot_recap_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(10000));

    ESP_LOGI(TAG, "---------------- boot report ----------------");
    ESP_LOGI(TAG, " fw=%s  psram=%s  ota=%s",
             jarvis_ota_running_version(),
             s_boot.psram ? "OK" : "MISSING!",
             s_boot.ota ? "OK" : "FAILED");
    ESP_LOGI(TAG, " display=%s  touch=%s  led=%s  battery=%s",
             s_boot.display ? "OK" : "FAILED",
             s_boot.touch ? "OK" : "FAILED",
             s_boot.led ? "OK" : "FAILED",
             s_boot.battery ? "OK" : "FAILED");
    ESP_LOGI(TAG, " ui=%s  audio=%s  wake=%s",
             s_boot.ui ? "OK" : "FAILED",
             s_boot.audio ? "OK" : "FAILED",
             s_boot.wake ? "OK" : "FAILED");
    ESP_LOGI(TAG, " ws=%s  wifi=%s",
             jarvis_ws_connected() ? "connected" : "down",
             s_boot.wifi ? "started" : "disabled");
    ESP_LOGI(TAG, "--------------- end boot report ---------------");
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* --- confirm THIS image first, before anything that can crash --------
     * Rollback is decided by the bootloader physically in flash, on the NEXT
     * reset: an image that dies before it has confirmed itself is eaten and
     * the panel reappears on the version it came from. That is what has
     * happened to every OTA image since 0.1.17, and it made the crash
     * unobservable - the trail the dead boot wrote to NVS was read by the
     * old image, which has no black box. Confirming here means a boot that
     * reaches app_main at all sticks, the black box survives into the next
     * boot, and jarvis_diag names the stage that killed it. A boot that
     * never reaches app_main still rolls back, so the panel always comes
     * back reachable on the firmware it had.                              */
    jarvis_ota_mark_valid();

    /* --- NVS (required) --------------------------------------------------- */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(err);
    }

    /* Black box: log how the PREVIOUS boot died, then breadcrumb this one.
     * This also picks the bring-up mode: SAFE replays the order the panel has
     * always survived, RISKY is the diagnostic order under test. A boot that
     * died forces SAFE, so a failed experiment always leaves a panel that
     * comes back and reports what it saw.                                 */
    jarvis_diag_init();
    const bool safe = jarvis_diag_safeboot();

    if (!safe) {
        /* Log capture FIRST: /log.txt holds the whole bring-up, not just the
         * tail after the WebUI happens to start. */
        jarvis_webui_log_start();
    }

    jarvis_diag_stage(DIAG_STAGE_BANNER);
    banner();

    jarvis_diag_stage(DIAG_STAGE_SETTINGS);
    ESP_ERROR_CHECK(jarvis_settings_init());
    jarvis_diag_stage(DIAG_STAGE_STATE);
    jarvis_state_init();
    jarvis_diag_stage(DIAG_STAGE_OTA);
    try_log("ota", jarvis_ota_init(), &s_boot.ota);
    const jarvis_settings_t *cfg = jarvis_settings();

    /* --- network stack (needed by the WS client even without Wi-Fi) ------- */
    jarvis_diag_stage(DIAG_STAGE_NET);
    ESP_ERROR_CHECK(jarvis_net_init());

    if (!safe) {
        /* --- RISKY order: Wi-Fi + WebUI EARLY (observability) -------------
         * Join first and serve the console before the heavy display/audio
         * bring-up: if a later stage panics, the panel may still be reachable
         * long enough to read /log.txt from the dying boot. */
        jarvis_diag_stage(DIAG_STAGE_WIFI);
        try_log("wifi", jarvis_wifi_start(cfg->wifi_ssid, cfg->wifi_pass),
                &s_boot.wifi);
        jarvis_diag_stage(DIAG_STAGE_WEBUI);
        try_log("webui", jarvis_webui_start(), &s_boot.webui);
    }

    /* --- BSP bring-up (non-fatal) ---------------------------------------- */
#if !JARVIS_PROBE
    jarvis_diag_stage(DIAG_STAGE_DISPLAY);
    try_log("display", bsp_display_init(), &s_boot.display);
    jarvis_diag_stage(DIAG_STAGE_TOUCH);
    try_log("touch",   bsp_touch_init(),   &s_boot.touch);
    jarvis_diag_stage(DIAG_STAGE_LED);
    try_log("led",     bsp_led_init(),     &s_boot.led);
    jarvis_diag_stage(DIAG_STAGE_BATTERY);
    try_log("battery", bsp_battery_init(), &s_boot.battery);

    /* --- renderer + audio + turn engine ---------------------------------- */
    jarvis_diag_stage(DIAG_STAGE_UI);
    try_log("ui",    jarvis_ui_init(), &s_boot.ui);
    jarvis_diag_stage(DIAG_STAGE_AUDIO);
    try_log("audio", jarvis_audio_init(), &s_boot.audio);
    jarvis_diag_stage(DIAG_STAGE_TURN);
    jarvis_turn_init();
#endif

    /* --- connect to the brain -------------------------------------------- */
    jarvis_diag_stage(DIAG_STAGE_WS);
    try_log("ws", jarvis_ws_start(cfg->server_url), &s_boot.ws);

    if (safe) {
        /* --- SAFE order: Wi-Fi where it has always run ------------------- */
        jarvis_diag_stage(DIAG_STAGE_WIFI);
        try_log("wifi", jarvis_wifi_start(cfg->wifi_ssid, cfg->wifi_pass),
                &s_boot.wifi);
    }

    /* --- triggers (touch tap + serial console) --------------------------- */
#if !JARVIS_PROBE
    jarvis_diag_stage(DIAG_STAGE_WAKE);
    try_log("wake", jarvis_wake_init(), &s_boot.wake);
#endif

    /* --- housekeeping ----------------------------------------------------- */
    jarvis_diag_stage(DIAG_STAGE_TASKS);
#if !JARVIS_PROBE
    if (xTaskCreatePinnedToCore(battery_task, "jarvis_bat", 3072, NULL, 3,
                                NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "battery task not started");
    }
#endif
    if (xTaskCreatePinnedToCore(boot_recap_task, "jarvis_recap", 4096, NULL, 2,
                                NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "boot report task not started");
    }

    ESP_LOGI(TAG, "boot complete: state=%s server=%s",
             jarvis_state_name(jarvis_state_get()), cfg->server_url);

    /* --- look for an update ----------------------------------------------
     * This image was already confirmed healthy at the top of app_main; what
     * is left is the check for a newer one.                              */
    jarvis_diag_stage(DIAG_STAGE_MARKOK);
    jarvis_diag_stage(DIAG_STAGE_AUTOCHK);
    jarvis_ota_autocheck_start();

    if (safe) {
        /* --- SAFE order: the on-device WebUI LAST, exactly as it has always
         * run. Its start installs the log-capture hook. */
        jarvis_diag_stage(DIAG_STAGE_WEBUI);
        try_log("webui", jarvis_webui_start(), &s_boot.webui);
    }

    jarvis_diag_stage(DIAG_STAGE_DONE);
    /* app_main may return; all work runs in the tasks above. */
}
