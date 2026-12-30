/*
 * On-device WebUI — see jarvis_webui.c.
 */
#pragma once

#include "esp_err.h"

/* Starts the HTTP server (port 80) + mDNS (jarvis-panel.local). Safe to call
 * once at boot; the page is reachable once the STA has an IP. */
esp_err_t jarvis_webui_start(void);
