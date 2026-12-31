#include "jarvis_diag.h"

#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

static const char *TAG = "diag";
static const char *NVS_NS = "diag";

static nvs_handle_t s_h;
static bool s_open;

static int       s_last_stage;      /* previous boot's trail */
static uint32_t  s_last_ms;
static uint32_t  s_boots;
static esp_reset_reason_t s_reason; /* why THIS boot started */
static bool      s_safe = true;     /* bring-up mode for THIS boot */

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
    [DIAG_STAGE_DONE]     = "done",
    [DIAG_STAGE_UIFRAME]  = "first_frame",
};
#define DIAG_STAGE_MAX (int)(sizeof(s_stage_names) / sizeof(s_stage_names[0]))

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
    s_last_stage = 0;
    s_last_ms = 0;
    s_boots = 0;
    uint8_t st = 0;
    uint32_t ms = 0, boots = 0, reason = 0;
    nvs_get_u8(s_h, "stage", &st);
    nvs_get_u32(s_h, "stage_ms", &ms);
    nvs_get_u32(s_h, "boots", &boots);
    nvs_get_u32(s_h, "reason", &reason);
    s_last_stage = st;
    s_last_ms = ms;
    s_boots = boots + 1;

    ESP_LOGW(TAG, "=== previous boot trail: stage=%d(%s) at %lu ms, "
                  "reset=%s, boot #%lu ===",
             s_last_stage, jarvis_diag_stage_name(s_last_stage),
             (unsigned long)s_last_ms, jarvis_diag_reset_reason(),
             (unsigned long)s_boots);
    if (s_last_stage > 0 && s_last_stage < DIAG_STAGE_MAX &&
        s_last_stage != DIAG_STAGE_DONE) {
        ESP_LOGE(TAG, "previous boot DIED in stage %d (%s)",
                 s_last_stage, jarvis_diag_stage_name(s_last_stage));
    }

    /* Bring-up mode. A boot that never reached DONE, or that ended in a
     * panic/watchdog, forces the next one into the known-good order: an
     * experiment that crashes cannot brick the panel, because the
     * conservative boot always returns with the trail.                  */
    uint8_t sb = 1;
    nvs_get_u8(s_h, "safeboot", &sb);
    bool died = (s_last_stage != DIAG_STAGE_NONE &&
                 s_last_stage != DIAG_STAGE_DONE) ||
                s_reason == ESP_RST_PANIC ||
                s_reason == ESP_RST_INT_WDT ||
                s_reason == ESP_RST_TASK_WDT;
    s_safe = (sb != 0);
    if (died && !s_safe) {
        ESP_LOGE(TAG, "last boot crashed -> FORCING safe bring-up "
                      "(re-arm the experiment with /api/cmd safeboot=false)");
        s_safe = true;
    }
    ESP_LOGW(TAG, "bring-up mode: %s", s_safe ? "SAFE (known-good order)"
                                               : "RISKY (diagnostic order)");

    nvs_set_u32(s_h, "boots", s_boots);
    nvs_set_u32(s_h, "reason", (uint32_t)s_reason);
    diag_write_stage(DIAG_STAGE_NVS);
}

void jarvis_diag_stage(int stage)
{
    ESP_LOGI(TAG, "stage %d: %s", stage, jarvis_diag_stage_name(stage));
    diag_write_stage(stage);
}

int jarvis_diag_last_stage(void)
{
    return s_last_stage;
}

uint32_t jarvis_diag_last_stage_ms(void)
{
    return s_last_ms;
}

uint32_t jarvis_diag_boot_count(void)
{
    return s_boots;
}

bool jarvis_diag_autocheck(void)
{
    uint8_t v = 1;
    if (s_open) {
        nvs_get_u8(s_h, "autocheck", &v);
    }
    return v != 0;
}

bool jarvis_diag_safeboot(void)
{
    return s_safe;
}

void jarvis_diag_set_safeboot(bool safe)
{
    if (!s_open) {
        return;
    }
    nvs_set_u8(s_h, "safeboot", safe ? 1 : 0);
    nvs_commit(s_h);
    ESP_LOGW(TAG, "bring-up mode %s takes effect on the NEXT boot",
             safe ? "SAFE" : "RISKY");
}

void jarvis_diag_set_autocheck(bool on)
{
    if (!s_open) {
        return;
    }
    nvs_set_u8(s_h, "autocheck", on ? 1 : 0);
    nvs_commit(s_h);
    ESP_LOGW(TAG, "ota autocheck %s", on ? "ENABLED" : "DISABLED");
}
