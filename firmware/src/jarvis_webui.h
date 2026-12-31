/*
 * On-device WebUI — see jarvis_webui.c.
 */
#pragma once

#include "esp_err.h"

/* Installs the log-ring capture hook ONLY (no httpd). Call at the very top
 * of app_main so /log.txt holds the whole bring-up, not just its tail.
 * Idempotent; jarvis_webui_start() also calls it. */
void jarvis_webui_log_start(void);

/* Starts the HTTP server (port 80) + mDNS (jarvis-panel.local). Safe to call
 * once at boot; the page is reachable once the STA has an IP. */
esp_err_t jarvis_webui_start(void);
