/*
 * Boot black-box.
 *
 * The panel keeps dying inside bring-up before Wi-Fi has an IP, so the dying
 * boot is never reachable over HTTP and its log is lost with it. This module
 * writes a breadcrumb into NVS BEFORE each bring-up stage and commits it
 * immediately, so the NEXT boot can say exactly where the previous one
 * stopped and why the chip reset.
 *
 * It also auto-skips the stage that killed the previous boot: the crash names
 * itself, and the panel still comes back up healthy enough to be read over
 * HTTP. A diagnostic build therefore cannot brick the panel.
 *
 * Stage ids are stored in NVS, so they must stay stable across releases.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    DIAG_STAGE_NONE     = 0,
    DIAG_STAGE_NVS      = 1,
    DIAG_STAGE_BANNER   = 2,
    DIAG_STAGE_SETTINGS = 3,
    DIAG_STAGE_STATE    = 4,
    DIAG_STAGE_OTA      = 5,
    DIAG_STAGE_NET      = 6,
    DIAG_STAGE_DISPLAY  = 7,
    DIAG_STAGE_TOUCH    = 8,
    DIAG_STAGE_LED      = 9,
    DIAG_STAGE_BATTERY  = 10,
    DIAG_STAGE_UI       = 11,
    DIAG_STAGE_AUDIO    = 12,
    DIAG_STAGE_TURN     = 13,
    DIAG_STAGE_WS       = 14,
    DIAG_STAGE_WIFI     = 15,
    DIAG_STAGE_WAKE     = 16,
    DIAG_STAGE_TASKS    = 17,
    DIAG_STAGE_MARKOK   = 18,
    DIAG_STAGE_AUTOCHK  = 19,
    DIAG_STAGE_WEBUI    = 20,
    DIAG_STAGE_UIFRAME  = 21,
    DIAG_STAGE_DONE     = 22,
};

/* Called once, right after nvs_flash_init(). Reads the previous boot's trail,
 * reports it in the log, and decides which stages this boot must skip. */
void jarvis_diag_init(void);

/* Breadcrumb: "this boot reached <stage>". Written before the stage runs. */
void jarvis_diag_stage(int stage);

/* True when this stage must be skipped because the previous boot died in it. */
bool jarvis_diag_skip_p(int stage);

const char *jarvis_diag_stage_name(int stage);

/* The PREVIOUS boot's trail (as left in NVS). */
int jarvis_diag_last_stage(void);
const char *jarvis_diag_last_stage_name(void);
uint32_t jarvis_diag_last_stage_ms(void);
const char *jarvis_diag_reset_reason(void);
uint32_t jarvis_diag_boot_count(void);

/* Stages currently disabled by the auto-skip rule, and how to clear them. */
uint32_t jarvis_diag_skipmask(void);
void jarvis_diag_clear_skips(void);
