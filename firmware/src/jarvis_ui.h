/*
 * JARVIS satellite UI — a direct-to-framebuffer aurora-canvas renderer.
 *
 * No LVGL: the app owns a single RGB565 framebuffer supplied by the BSP and
 * paints the night gradient, the VU-meter aurora ribbons, the colossal clock
 * and the speech pill straight into it.
 *
 * The ui_* API is intentionally small so a richer (LVGL) renderer can replace
 * this module later without touching the rest of the firmware.
 */
#pragma once

#include "esp_err.h"

esp_err_t jarvis_ui_init(void);

/* Route a touch tap (screen coordinates) — the wake task forwards every tap
 * here; the UI decides: open/close settings, settings widgets, or start a
 * turn. Keeps all of the panel's interaction on the panel. */
void jarvis_ui_tap(uint16_t x, uint16_t y);
