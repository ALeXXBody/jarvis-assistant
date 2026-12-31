#include "jarvis_diag.h"

#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "diag";
static const char *NVS_NS = "diag";

static nvs_handle_t s_h;
static bool s_open;

static int              s_last_stage;   /* previous boot's trail  */
static uint32_t         s_last_ms;
static uint32_t         s_boots;
static uint32_t         s_skipmask;     /* stages this boot must skip */
static esp_reset_reason_t s_reason;     /* why THIS boot started  */

static const char *const s_stage_names[] = {
    [DIAG_STAGE_NONE]     = "none",
    [DIAG_STAGE_NVS]      = "nvs",
    [DIAG_STAGE_BANNER]   = "banner",
    [DIAG_STAGE_SETTINGS] = "settings",
    [DIAG_STAGE_STATE]    = "state",
    [DIAG_STAGE_OTA]      = "ota",
    [DIAG_STAGE_NET]      = "net",
    [DIAG_STAGE_DISPLAY]  = "display",
    [DIAG_STAGE_TOUCH]    = "touch",
    [DIAG_STAGE_LED]      = "led",
    [DIAG_STAGE_BATTERY]  = "battery",
    [DIAG_STAGE_UI]       = "ui",
    [DIAG_STAGE_AUDIO]    = "audio",
    [DIAG_STAGE_TURN]     = "turn",
    [DIAG_STAGE_WS]       = "ws",
    [DIAG_STAGE_WIFI]     = "wifi",
    [DIAG_STAGE_WAKE]     = "wake",
    [DIAG_STAGE_TASKS]    = "tasks",
    [DIAG_STAGE_MARKOK]   = "mark_valid",
    [DIAG_STAGE_AUTOCHK]  = "autocheck",
    [DIAG_STAGE_WEBUI]    = "webui",
    [DIAG_STAGE_UIFRAME]  = "first_frame",
    [DIAG_STAGE_DONE]     = "done",
};
#define DIAG_STAGE_MAX ((int)(sizeof(s_stage_names) / sizeof(s_stage_names[0])))

/* Stages it is safe to skip: bring-up steps whose absence degrades one
 * subsystem but still lets the panel reach /api/state. NVS, settings, state,
 * the network stack and the OTA bookkeeping are never skipped - without them
 * there is nothing to report.                                        */
static bool skippable(int stage)
{
    switch (stage) {
    case DIAG_STAGE_BANNER:
    case DIAG_STAGE_DISPLAY:
    case DIAG_STAGE_TOUCH:
    case DIAG_STAGE_LED:
    case DIAG_STAGE_BATTERY:
    case DIAG_STAGE_UI:
    case DIAG_STAGE_AUDIO:
    case DIAG_STAGE_TURN:
    case DIAG_STAGE_WS:
    case DIAG_STAGE_WAKE:
    case DIAG_STAGE_TASKS:
    case DIAG_STAGE_AUTOCHK:
    case DIAG_STAGE_WEBUI:
        return true;
    default:
        return false;
    }
}

#define DIAG_SKIP_MAX 6

const char *jarvis_diag_stage_name(int stage)
{
    if (stage < 0 || stage >= DIAG_STAGE_MAX || !s_stage_names[stage]) {
        return "?";
    }
    return s_stage_names[stage];
}

const char *jarvis_diag_reset_reason(void)
{
    switch (s_reason) {
    case ESP_RST_UNKNOWN:    return "UNKNOWN";
    case ESP_RST_POWERON:    return "POWERON";
    case ESP_RST_EXT:        return "EXTERNAL";
    case ESP_RST_SW:         return "SOFTWARE";
    case ESP_RST_PANIC:      return "PANIC";
    case ESP_RST_INT_WDT:    return "INT_WDT";
    case ESP_RST_TASK_WDT:   return "TASK_WDT";
    case ESP_RST_DEEPSLEEP:  return "DEEPSLEEP";
    case ESP_RST_BROWNOUT:   return "BROWNOUT";
    default:                 return "OTHER";
    }
}

static uint32_t boot_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int popcount32(uint32_t v)
{
    int n = 0;
    while (v) {
        n += (int)(v & 1u);
        v >>= 1;
    }
    return n;
}

static void diag_write_stage(int stage)
{
    if (!s_open) {
        return;
    }
    nvs_set_u8(s_h, "stage", (uint8_t)stage);
    nvs_set_u32(s_h, "stage_ms", boot_ms());
    nvs_commit(s_h);   /* durability: a crash must not eat the breadcrumb */
}

void jarvis_diag_init(void)
{
    s_reason = esp_reset_reason();

    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &s_h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open(diag) failed: %s", esp_err_to_name(err));
        return;
    }
    s_open = true;

    /* Read the PREVIOUS boot's trail before overwriting it. */
    uint8_t st = 0;
    uint32_t ms = 0, boots = 0, skip = 0;
    nvs_get_u8(s_h, "stage", &st);
    nvs_get_u32(s_h, "stage_ms", &ms);
    nvs_get_u32(s_h, "boots", &boots);
    nvs_get_u32(s_h, "skipmask", &skip);
    s_last_stage = st;
    s_last_ms = ms;
    s_boots = boots + 1;
    s_skipmask = skip;

    ESP_LOGW(TAG, "=== previous boot trail: stage=%d(%s) at %lu ms, "
                  "reset=%s, boot #%lu ===",
             s_last_stage, jarvis_diag_stage_name(s_last_stage),
             (unsigned long)s_last_ms, jarvis_diag_reset_reason(),
             (unsigned long)s_boots);

    bool died = (s_last_stage != DIAG_STAGE_NONE &&
                 s_last_stage != DIAG_STAGE_DONE) ||
                s_reason == ESP_RST_PANIC ||
                s_reason == ESP_RST_INT_WDT ||
                s_reason == ESP_RST_TASK_WDT;
    if (died) {
        ESP_LOGE(TAG, "previous boot DIED in stage %d (%s), reset=%s",
                 s_last_stage, jarvis_diag_stage_name(s_last_stage),
                 jarvis_diag_reset_reason());

        /* Name the crash AND survive it: disable the stage that killed the
         * previous boot so this boot can come up and be read over HTTP.   */
        if (skippable(s_last_stage) &&
            !(s_skipmask & (1u << s_last_stage)) &&
            popcount32(s_skipmask) < DIAG_SKIP_MAX) {
            s_skipmask |= (1u << s_last_stage);
            nvs_set_u32(s_h, "skipmask", s_skipmask);
            nvs_commit(s_h);
            ESP_LOGE(TAG, "AUTO-SKIP: stage '%s' will be SKIPPED on this boot "
                          "so the panel can come up and report",
                     jarvis_diag_stage_name(s_last_stage));
        } else if (!skippable(s_last_stage)) {
            /* The fatal stage is one this image cannot live without, so the
             * image cannot be made reachable. Put the previous image back in
             * the boot slot and reboot into it: a probe that fails in a core
             * stage still leaves the panel running the image it came from.  */
            const esp_partition_t *run   = esp_ota_get_running_partition();
            const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
            if (run && other && other->subtype < run->subtype) {
                ESP_LOGE(TAG, "stage '%s' cannot be skipped: rolling back to "
                              "%s, rebooting now",
                         jarvis_diag_stage_name(s_last_stage), other->label);
                if (esp_ota_set_boot_partition(other) == ESP_OK) {
                    esp_restart();
                }
            }
        }
    }
    if (s_skipmask) {
        ESP_LOGW(TAG, "skipped stages:");
        for (int s = 0; s < DIAG_STAGE_MAX; s++) {
            if (s_skipmask & (1u << s)) {
                ESP_LOGW(TAG, "  - %s", jarvis_diag_stage_name(s));
            }
        }
        ESP_LOGW(TAG, "clear with: POST /api/cmd {\"action\":\"skips\",\"value\":false}");
    }

    nvs_set_u32(s_h, "boots", s_boots);
    nvs_set_u32(s_h, "reason", (uint32_t)s_reason);
    diag_write_stage(DIAG_STAGE_NVS);
}

void jarvis_diag_stage(int stage)
{
    ESP_LOGI(TAG, "stage %d: %s", stage, jarvis_diag_stage_name(stage));
    diag_write_stage(stage);
}

bool jarvis_diag_skip_p(int stage)
{
    return stage >= 0 && stage < 32 && (s_skipmask & (1u << stage)) != 0;
}

int jarvis_diag_last_stage(void)
{
    return s_last_stage;
}

const char *jarvis_diag_last_stage_name(void)
{
    return jarvis_diag_stage_name(s_last_stage);
}

uint32_t jarvis_diag_last_stage_ms(void)
{
    return s_last_ms;
}

uint32_t jarvis_diag_boot_count(void)
{
    return s_boots;
}

uint32_t jarvis_diag_skipmask(void)
{
    return s_skipmask;
}

void jarvis_diag_clear_skips(void)
{
    s_skipmask = 0;
    if (s_open) {
        nvs_set_u32(s_h, "skipmask", 0);
        nvs_commit(s_h);
    }
    ESP_LOGW(TAG, "skipped stages cleared: every stage runs again on the "
                  "next boot");
}
