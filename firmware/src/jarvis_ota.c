#include "jarvis_ota.h"
#include "jarvis_config.h"
#include "jarvis_settings.h"
#include "jarvis_state.h"
#include "jarvis_wifi.h"
#include "jarvis_ws.h"
#include "jarvis_diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_bootloader_desc.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ota";

/* Guards s_busy: only one check/flash at a time (console + auto-check). */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_busy;
static char s_running_ver[32];

/* The OTA needs to know the version of the image that is RUNNING, not a
 * number a previous build might have stamped - so the version is read from
 * the image's own app descriptor. release.sh stamps it deterministically
 * (firmware/version.txt -> PROJECT_VER -> descriptor = the release number).
 * Dev builds fall back to git describe ("v0.1.7-5-g..."), which is still
 * truthful; only when the descriptor is empty do we fall back to the
 * compile-time JARVIS_FW_VERSION macro. Nothing is remembered across
 * updates - what was on the panel before never matters.                  */
const char *jarvis_ota_running_version(void)
{
    if (!s_running_ver[0]) {
        const esp_app_desc_t *desc = esp_app_get_description();
        const char *real = (desc && desc->version[0]) ? desc->version : "";
        strlcpy(s_running_ver, real[0] ? real : JARVIS_FW_VERSION,
                sizeof(s_running_ver));
    }
    return s_running_ver;
}

/* ------------------------------------------------------------------------- */
/* what the flash actually says (boot black-box for the update path)         */
/* ------------------------------------------------------------------------- */

static jarvis_ota_report_t s_rep;
static bool s_rep_ready;

static const char *img_state_name(esp_ota_img_states_t s)
{
    switch (s) {
    case ESP_OTA_IMG_VALID:          return "VALID";
    case ESP_OTA_IMG_INVALID:        return "INVALID";
    case ESP_OTA_IMG_NEW:            return "NEW";
    case ESP_OTA_IMG_ABORTED:        return "ABORTED";
    case ESP_OTA_IMG_PENDING_VERIFY: return "PENDING_VERIFY";
    default:                         return "UNDEFINED";
    }
}

/* What version is physically sitting in a slot, without booting it - the only
 * way to see the image a rollback left behind, and the only way to prove the
 * slot holds what we think we just wrote. IDF's own reader is used here rather
 * than a hand-rolled read: the app descriptor sits at
 * sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) from the
 * start of the partition (esp_ota_ops.c: esp_ota_get_partition_description),
 * and its magic word is 0xABCD5432, not anything spelled "EPL". */
static bool slot_app_desc(const esp_partition_t *p, esp_app_desc_t *out)
{
    return p && esp_ota_get_partition_description(p, out) == ESP_OK;
}

static void state_of(const esp_partition_t *p, char *dst, size_t cap)
{
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    if (p && esp_ota_get_state_partition(p, &st) == ESP_OK) {
        strlcpy(dst, img_state_name(st), cap);
    } else {
        strlcpy(dst, "UNDEFINED", cap);
    }
}

void jarvis_ota_refresh_report(void)
{
    const esp_partition_t *run  = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    const esp_partition_t *idle = esp_ota_get_next_update_partition(NULL);
    esp_app_desc_t desc;

    memset(&s_rep, 0, sizeof(s_rep));
    s_rep_ready = true;

    if (run) {
        strlcpy(s_rep.running_part, run->label, sizeof(s_rep.running_part));
        s_rep.running_addr = run->address;
    } else {
        strlcpy(s_rep.running_part, "?", sizeof(s_rep.running_part));
    }
    state_of(run, s_rep.running_state, sizeof(s_rep.running_state));

    if (boot) {
        strlcpy(s_rep.boot_part, boot->label, sizeof(s_rep.boot_part));
        s_rep.boot_addr = boot->address;
    } else {
        strlcpy(s_rep.boot_part, "?", sizeof(s_rep.boot_part));
    }
    state_of(boot, s_rep.boot_state, sizeof(s_rep.boot_state));

    /* The slot this boot did NOT run from: what is still sitting in it. */
    if (idle && idle->address == s_rep.running_addr) {
        idle = esp_ota_get_next_update_partition(run);
    }
    if (idle) {
        strlcpy(s_rep.other_part, idle->label, sizeof(s_rep.other_part));
        s_rep.other_addr = idle->address;
        strlcpy(s_rep.other_ver,
                slot_app_desc(idle, &desc) ? desc.version : "-",
                sizeof(s_rep.other_ver));
    } else {
        strlcpy(s_rep.other_part, "-", sizeof(s_rep.other_part));
        strlcpy(s_rep.other_ver, "-", sizeof(s_rep.other_ver));
    }

    /* The bootloader binary itself. esp_https_ota only ever writes an app
     * slot, so this is the part of the boot chain no OTA can change. */
    esp_bootloader_desc_t bl;
    if (esp_ota_get_bootloader_description(NULL, &bl) == ESP_OK) {
        strlcpy(s_rep.bl_idf, bl.idf_ver, sizeof(s_rep.bl_idf));
        strlcpy(s_rep.bl_built, bl.date_time, sizeof(s_rep.bl_built));
    } else {
        strlcpy(s_rep.bl_idf, "unreadable", sizeof(s_rep.bl_idf));
        strlcpy(s_rep.bl_built, "-", sizeof(s_rep.bl_built));
    }
}

const jarvis_ota_report_t *jarvis_ota_report(void)
{
    if (!s_rep_ready) {
        jarvis_ota_refresh_report();
    }
    return &s_rep;
}

/* ------------------------------------------------------------------------- */
/* helpers                                                                   */
/* ------------------------------------------------------------------------- */

/* Joins a base URL (with or without a trailing '/') and an asset name. */
static void url_join(char *dst, size_t cap, const char *base, const char *name)
{
    size_t n = base ? strlen(base) : 0;
    bool slash = n > 0 && base[n - 1] == '/';
    snprintf(dst, cap, "%s%s%s", base ? base : "", slash ? "" : "/", name);
}/* Returns <0 / 0 / >0 for a vs b, comparing up to four numeric components.
 * Non-numeric strings (e.g. "dev") compare as 0.0.0.0 — i.e. never "newer". */
static int version_cmp(const char *a, const char *b)
{
    if (*a == 'v' || *a == 'V') a++;
    if (*b == 'v' || *b == 'V') b++;

    const char *pa = a, *pb = b;
    for (int i = 0; i < 4; i++) {
        long va = strtol(pa, (char **)&pa, 10);
        long vb = strtol(pb, (char **)&pb, 10);
        if (va != vb) {
            return va < vb ? -1 : 1;
        }
        if (*pa == '.') pa++;
        if (*pb == '.') pb++;
    }
    return 0;
}

static bool net_up(void)
{
    return jarvis_wifi_connected() || jarvis_ws_connected();
}

/* ------------------------------------------------------------------------- */
/* the check + flash task                                                    */
/* ------------------------------------------------------------------------- */
static void ota_task(void *arg)
{
    (void)arg;
    const char *base = jarvis_settings()->ota_url;

    if (!base || !*base) {
        ESP_LOGI(TAG, "no OTA URL configured; skipping");
        goto done;
    }

    char img_url[240];
    url_join(img_url, sizeof(img_url), base, "firmware.bin");

    const char *running = jarvis_ota_running_version();

    /* esp_https_ota streams the image; its FIRST bytes carry the app
     * descriptor — the same self-stamped version the running image reports.
     * No auxiliary version file, no server-side state: the incoming image
     * itself says what it is, so check and payload are one single GET.     */
    ESP_LOGI(TAG, "checking %s (running %s)", img_url, running);
    esp_http_client_config_t http = {
        .url = img_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = JARVIS_OTA_HTTP_TIMEOUT_MS,
        .keep_alive_enable = true,
        .buffer_size = 4096,
        .user_agent = JARVIS_OTA_USER_AGENT,
        .max_redirection_count = 10,
    };
    esp_https_ota_config_t ota_cfg = { .http_config = &http };

    /* esp_ota_begin(NULL) writes the slot this call names, so pin it here:
     * the landing check afterwards has to compare against the same slot.  */
    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (!target) {
        ESP_LOGE(TAG, "no inactive OTA slot available");
        goto done;
    }

    esp_https_ota_handle_t h = NULL;
    esp_app_desc_t inc;
    esp_err_t err = esp_https_ota_begin(&ota_cfg, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "update check failed: %s", esp_err_to_name(err));
        goto done;
    }

    /* Nothing has been written to flash yet: get_img_desc inspects the
     * stream only, so a same-version image costs a few KB of traffic.     */
    err = esp_https_ota_get_img_desc(h, &inc);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "incoming image has no valid app descriptor");
        esp_https_ota_abort(h);
        goto done;
    }
    if (version_cmp(inc.version, running) <= 0) {
        ESP_LOGI(TAG, "image %s is not newer than running %s - up to date",
                 inc.version, running);
        esp_https_ota_abort(h);
        goto done;
    }

    /* perform() must be LOOPED. It returns ESP_ERR_HTTPS_OTA_IN_PROGRESS
     * both while streaming and when the CDN closed the stream and the
     * library resumed with a Range request. The AUTHORITATIVE completion
     * check is is_complete_data_received() + finish() — NOT the last
     * perform() return code: v0.1.16's first loop demanded err==ESP_OK
     * and rejected a fully-downloaded image whose last call returned
     * IN_PROGRESS ("call again") after the resumed connection finished. */
    ESP_LOGW(TAG, "updating %s -> %s from %s into <%s>@0x%08lx",
             running, inc.version, img_url, target->label,
             (unsigned long)target->address);
    jarvis_state_status("Updating firmware...");
    int64_t deadline_us = esp_timer_get_time() + (int64_t)120 * 1000000;
    for (;;) {
        err = esp_https_ota_perform(h);
        if (esp_https_ota_is_complete_data_received(h)) {
            break;
        }
        if (err != ESP_OK && err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }
        if (esp_timer_get_time() > deadline_us) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
    }
    if (esp_https_ota_is_complete_data_received(h)) {
        err = esp_https_ota_finish(h);
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            ESP_LOGE(TAG, "new image failed validation");
            jarvis_state_error("Firmware update failed validation");
            goto done;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "could not close the update: %s", esp_err_to_name(err));
            jarvis_state_error("Firmware update failed");
            goto done;
        }

        /* "finish() returned OK" is NOT the landing. Re-read the flash: the
         * slot has to physically hold the image we wrote, and otadata has to
         * point the bootloader at that same slot. If either is false the
         * reboot would take the panel back to the firmware it came from -
         * exactly the failure shown here since 0.1.17 - so it is logged, and
         * the panel stays on the image it is actually running.            */
        jarvis_ota_refresh_report();
        const jarvis_ota_report_t *r = jarvis_ota_report();
        esp_app_desc_t back = { 0 };
        bool written = slot_app_desc(target, &back) &&
                       !strcmp(back.version, inc.version);
        bool armed = strcmp(r->boot_part, target->label) == 0;
        ESP_LOGI(TAG, "landing check: <%s>@0x%08lx holds %s; otadata boots "
                      "<%s> state=%s; this boot ran <%s>",
                 target->label, (unsigned long)target->address,
                 written ? back.version : "NOTHING VALID",
                 r->boot_part, r->boot_state, r->running_part);
        if (!written || !armed) {
            ESP_LOGE(TAG, "update NOT armed (%s) - not rebooting, staying on %s",
                     written ? "otadata points at another slot"
                             : "written slot does not hold the new image",
                     running);
            jarvis_state_error("Update written but not armed");
            goto done;
        }

        ESP_LOGI(TAG, "update applied; rebooting into %s", inc.version);
        jarvis_state_status("Update installed - rebooting");
        vTaskDelay(pdMS_TO_TICKS(800));
        esp_restart();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "update failed: %s", esp_err_to_name(err));
        esp_https_ota_abort(h);
        jarvis_state_error("Firmware update failed");
    }

done:
    taskENTER_CRITICAL(&s_mux);
    s_busy = false;
    taskEXIT_CRITICAL(&s_mux);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------------------- */
/* public API                                                                */
/* ------------------------------------------------------------------------- */
esp_err_t jarvis_ota_init(void)
{
    jarvis_ota_refresh_report();
    const jarvis_ota_report_t *r = jarvis_ota_report();

    ESP_LOGI(TAG, "running fw=%s from <%s>@0x%08lx state=%s",
             jarvis_ota_running_version(), r->running_part,
             (unsigned long)r->running_addr, r->running_state);
    ESP_LOGI(TAG, "otadata boots <%s>@0x%08lx state=%s | idle slot <%s>@0x%08lx holds %s",
             r->boot_part, (unsigned long)r->boot_addr, r->boot_state,
             r->other_part, (unsigned long)r->other_addr, r->other_ver);
    ESP_LOGI(TAG, "bootloader in flash: IDF %s built %s (OTA cannot replace this)",
             r->bl_idf, r->bl_built);
    if (strcmp(r->running_part, r->boot_part) != 0) {
        ESP_LOGW(TAG, "otadata points at <%s> but this boot came from <%s>: "
                      "the bootloader picked a different slot than the update asked for",
                 r->boot_part, r->running_part);
    }
    return ESP_OK;
}

void jarvis_ota_mark_valid(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;

    if (!run || esp_ota_get_state_partition(run, &st) != ESP_OK) {
        return;
    }
    if (st != ESP_OTA_IMG_PENDING_VERIFY) {
        return;   /* normal boot, or rollback disabled */
    }

    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "confirmed <%s> running %s as healthy: %s",
             run->label, jarvis_ota_running_version(), esp_err_to_name(err));
}

bool jarvis_ota_check_async(void)
{
    taskENTER_CRITICAL(&s_mux);
    if (s_busy) {
        taskEXIT_CRITICAL(&s_mux);
        ESP_LOGW(TAG, "an update check is already running");
        return false;
    }
    s_busy = true;
    taskEXIT_CRITICAL(&s_mux);

    if (xTaskCreate(ota_task, "jarvis_ota", 20480, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "could not start OTA task");
        taskENTER_CRITICAL(&s_mux);
        s_busy = false;
        taskEXIT_CRITICAL(&s_mux);
        return false;
    }
    return true;
}

static void autocheck_task(void *arg)
{
    (void)arg;
    /* Check whenever the panel is online, then every 30 minutes. Wi-Fi comes
     * up after boot (or later, via the setup page), so a single check at boot
     * would never run on a panel that joins the network afterwards.          */
    while (true) {
        if (!jarvis_diag_autocheck()) {
            /* /api/cmd {"action":"autocheck","value":false} parks the panel
             * on its current image - the loop-breaker while a crashing
             * probe image is still on the OTA server. */
            vTaskDelay(pdMS_TO_TICKS(60 * 1000));
            continue;
        }
        if (net_up()) {
            jarvis_ota_check_async();
            vTaskDelay(pdMS_TO_TICKS(30 * 60 * 1000));
        } else {
            vTaskDelay(pdMS_TO_TICKS(15 * 1000));
        }
    }
}

void jarvis_ota_autocheck_start(void)
{
    const char *base = jarvis_settings()->ota_url;
    if (!base || !*base) {
        ESP_LOGI(TAG, "OTA disabled (no URL); set JARVIS_DEFAULT_OTA_URL");
        return;
    }
    if (xTaskCreate(autocheck_task, "jarvis_ota_chk", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "could not start auto-check task");
    }
}
