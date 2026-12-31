/* jarvis_diag — boot black-box.
 *
 * Every bring-up stage is written to NVS *before* it runs. If an image
 * crashes early (before Wi-Fi gives it an IP, before the WebUI can answer),
 * the next healthy boot can still read how far the dead boot got and what
 * reset reason it left behind. That is the only remote witness we have for
 * an image that dies inside its first seconds.
 *
 * NVS namespace "diag":
 *   stage   u8   last stage the previous boot started (0 = never recorded)
 *   stage_ms u32 ms since boot when that stage was written
 *   boots   u32  boot counter (increments every app_main)
 *   reason  u8   esp_reset_reason() at start of this boot (= why the
 *                 previous boot ended)
 *   autocheck u8 OTA auto-check gate (default 1; /api/cmd can turn it off)
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

/* Stage ids: written before the corresponding bring-up step runs. */
#define DIAG_STAGE_NONE      0
#define DIAG_STAGE_NVS       1
#define DIAG_STAGE_BANNER    2
#define DIAG_STAGE_SETTINGS  3
#define DIAG_STAGE_STATE     4
#define DIAG_STAGE_OTA       5
#define DIAG_STAGE_NET       6
#define DIAG_STAGE_DISPLAY   7
#define DIAG_STAGE_TOUCH     8
#define DIAG_STAGE_LED       9
#define DIAG_STAGE_BATTERY  10
#define DIAG_STAGE_UI       11
#define DIAG_STAGE_AUDIO    12
#define DIAG_STAGE_TURN     13
#define DIAG_STAGE_WS       14
#define DIAG_STAGE_WIFI     15
#define DIAG_STAGE_WAKE     16
#define DIAG_STAGE_TASKS    17
#define DIAG_STAGE_MARKOK   18
#define DIAG_STAGE_AUTOCHK  19
#define DIAG_STAGE_WEBUI    20
#define DIAG_STAGE_DONE     21
#define DIAG_STAGE_UIFRAME  22   /* ui_task completed its very first frame */

/* Reads the previous boot's trail (logs it), then starts this boot's.
 * Call right after nvs_flash_init(). */
void jarvis_diag_init(void);

/* Breadcrumb: this boot is about to run `stage`. */
void jarvis_diag_stage(int stage);

const char *jarvis_diag_stage_name(int stage);
const char *jarvis_diag_reset_reason(void);  /* text for THIS boot's reset */
int jarvis_diag_last_stage(void);            /* previous boot's last stage */
uint32_t jarvis_diag_last_stage_ms(void);
uint32_t jarvis_diag_boot_count(void);

bool jarvis_diag_autocheck(void);            /* default true */
void jarvis_diag_set_autocheck(bool on);

/* Bring-up mode for THIS boot:
 *   safe  = the known-good order (Wi-Fi and WebUI last; the WebUI installs
 *           the log hook when it starts)
 *   risky = join + serve first, log hook at the top of app_main
 * A boot that died mid-bring-up forces the NEXT boot safe: an experiment can
 * never brick the panel, because the conservative boot always comes back,
 * reports the dead boot's trail, and waits for the switch to be set again. */
bool jarvis_diag_safeboot(void);
void jarvis_diag_set_safeboot(bool safe);
