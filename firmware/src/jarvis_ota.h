/*
 * OTA firmware updates — pull a release image over HTTPS.
 *
 * The panel fetches one asset from a base URL (`ota_url`, which must end in
 * '/') — by default the project's GitHub Pages mirror of the latest release:
 *
 *     <ota_url>firmware.bin    the application image
 *
 * The *incoming image* carries its own version in the app descriptor; the
 * updater reads it from the stream (esp_https_ota_get_img_desc) before
 * anything is written and compares it with the version of the image that is
 * actually running. Same or older: nothing is flashed. Newer: the inactive
 * OTA slot is written and the device reboots into it. One GET, one source
 * of truth — no auxiliary version file.
 *
 * Rollback safety: with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE the freshly
 * flashed image boots in "pending verify" state and the bootloader reverts to
 * the previous slot unless jarvis_ota_mark_valid() is called. That decision is
 * made by the BOOTLOADER physically in flash - not by this build's sdkconfig -
 * and it fires on the next reset, so an image that dies before it can confirm
 * itself is silently eaten and the panel reappears on the version it came
 * from. main.c therefore confirms the image as the FIRST thing it does: a boot
 * that reaches app_main at all sticks, and the black box (jarvis_diag) is what
 * reports the crash instead of the rollback hiding it.
 *
 * Landing is verified, not assumed: after esp_https_ota_finish() the updater
 * re-reads otadata (which slot the bootloader will boot next) and the app
 * descriptor back out of the slot it just wrote, and refuses to reboot unless
 * both name the image it wrote.
 *
 * Update checks are triggered manually (serial console 'u') and automatically
 * once after boot (jarvis_ota_autocheck_start()).
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* Logs the running partition and whether the image is pending verification.
 * Call early; does not touch the network. */
esp_err_t jarvis_ota_init(void);

/* Confirms the running image is healthy, cancelling any pending rollback.
 * No-op unless the running image is in "pending verify" state. */
void jarvis_ota_mark_valid(void);

/* Starts an update check in the background. Returns false if one is already
 * running (or the task could not be created). Safe to call from any task. */
bool jarvis_ota_check_async(void);

/* Waits for the network to come up, then runs a single check if `ota_url` is
 * configured. Returns immediately; work happens in a small task. */
void jarvis_ota_autocheck_start(void);

/* Version of the RUNNING image, read from the image's own app descriptor
 * (stamped at release time via firmware/version.txt -> PROJECT_VER; falls
 * back to the compile-time JARVIS_FW_VERSION macro on a bare build). This is
 * what the OTA check compares against version.txt, and what the UI reports -
 * the panel never needs to remember what it ran before. */
const char *jarvis_ota_running_version(void);

/* What the flash itself says about updates. Read once at startup, straight
 * out of the partitions (no memory of previous runs), because "the update was
 * applied" and "the panel is running it" are two different facts and only the
 * first one used to be logged:
 *
 *   running_*  the slot this boot was loaded from, and its otadata state
 *   boot_*     the slot otadata points at = what the bootloader will load
 *              on the NEXT reset. running != boot means a reboot is pending.
 *   other_*    the idle slot: the version still sitting in it, if it holds a
 *              valid image (this is where a rolled-back update leaves its
 *              corpse, and it is the proof of which slot OTA really wrote).
 *   bl_idf / bl_built   the bootloader's own descriptor read back out of
 *              flash. OTA can never replace this binary, so it is the one
 *              piece of the chain that a cable flash has to re-anchor.
 */
typedef struct {
    char     running_part[16];
    uint32_t running_addr;
    char     running_state[16];
    char     boot_part[16];
    uint32_t boot_addr;
    char     boot_state[16];
    char     other_part[16];
    uint32_t other_addr;
    char     other_ver[40];      /* "-" when the slot holds no valid image */
    char     bl_idf[16];
    char     bl_built[32];
} jarvis_ota_report_t;

/* Snapshot of the above (filled by jarvis_ota_init, refreshed by
 * jarvis_ota_refresh_report). Never NULL after jarvis_ota_init(). */
const jarvis_ota_report_t *jarvis_ota_report(void);
void jarvis_ota_refresh_report(void);
