/*
 * On-device WebUI — the panel hosts its own console at http://<panel-ip>/
 * (advertised via mDNS as jarvis-panel.local).
 *
 * Why: the USB console ties the panel to a computer. Every management
 * action the USB console offers — state snapshot, log tail, Wi-Fi join,
 * volume, Open Line toggle, OTA check, reboot — is available from any
 * browser on the LAN. The page polls /api/state every 2 s and the log tail
 * every 2 s; actions are POSTs to /api/cmd and /api/wifi.
 *
 * Trust model: LAN-only, no authentication (matches the log collector
 * decision). Wi-Fi secrets are only ever written, never echoed back.
 */
#include "jarvis_webui.h"

#include <string.h>
#include <stdio.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <esp_http_server.h>
#include <esp_timer.h>
#include "esp_netif.h"
#include <arpa/inet.h>
#include "bsp_guition.h"
#include "mdns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "jarvis_state.h"
#include "jarvis_ota.h"
#include "jarvis_ws.h"
#include "jarvis_wifi.h"
#include "jarvis_audio.h"
#include "jarvis_settings.h"
#include "jarvis_diag.h"

static const char *TAG = "webui";

/* ---- log ring: capture esp_log output for the /log.txt tail ------------- */
#define LOG_RING_SIZE (16 * 1024)
static char    s_log_ring[LOG_RING_SIZE];
static size_t  s_log_head;             /* write position */
static bool    s_log_wrapped;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_log_prev;

static void log_ring_append(const char *line, size_t len)
{
    portENTER_CRITICAL(&s_log_mux);
    for (size_t i = 0; i < len; i++) {
        s_log_ring[s_log_head] = line[i];
        s_log_head = (s_log_head + 1) % LOG_RING_SIZE;
        if (s_log_head == 0) {
            s_log_wrapped = true;
        }
    }
    portEXIT_CRITICAL(&s_log_mux);
}

static int log_capture_vprintf(const char *fmt, va_list args)
{
    char tmp[512];
    /* va_copy BEFORE the first consumption: re-using a consumed va_list is
     * undefined behavior and corrupted whatever task was logging - the
     * Wi-Fi join path most visibly (0.1.14 could not join with saved
     * credentials). Capture the ring copy first, then chain the console
     * print on the COPY.                                          */
    va_list copy;
    va_copy(copy, args);
    int r = s_log_prev ? s_log_prev(fmt, copy) : vprintf(fmt, copy);
    va_end(copy);

    int n = vsnprintf(tmp, sizeof(tmp), fmt, args);
    if (n > 0) {
        log_ring_append(tmp, (size_t)(n > (int)sizeof(tmp) - 1
                                      ? (int)sizeof(tmp) - 1 : n));
    }
    return r;
}

/* ---- state JSON ---------------------------------------------------------- */

static int64_t uptime_s(void)
{
    return esp_timer_get_time() / 1000000;
}

static esp_err_t state_json(char *out, size_t cap)
{
    jarvis_snapshot_t s;
    jarvis_state_copy(&s);
    int rssi = 0;
    wifi_ap_record_t ap;
    bool have_ap = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    if (have_ap) {
        rssi = ap.rssi;
    }
    esp_netif_ip_info_t ip = { 0 };
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif) {
        esp_netif_get_ip_info(netif, &ip);
    }

    jarvis_settings_t cfg = *jarvis_settings();
    float mic = jarvis_audio_mic_level();
    const jarvis_ota_report_t *o = jarvis_ota_report();

    int n = snprintf(out, cap,
        "{\"fw\": \"%s\", \"state\": \"%s\", \"status\": \"%.90s\","
        " \"wifi\": {\"ssid\": \"%.60s\", \"rssi\": %d, \"ip\": \"%s\"},"
        " \"ws\": %s, \"battery\": %d, \"mic\": %.3f, \"volume\": %d,"
        " \"open_line\": %s, \"uptime\": %lld,"
        " \"diag\": {\"last_stage\": %d, \"last_stage_name\": \"%s\","
        " \"last_stage_ms\": %lu, \"reset\": \"%s\", \"boots\": %lu,"
        " \"mode\": \"%s\"},"
        " \"ota\": {\"ran_from\": \"%s\", \"boot_slot\": \"%s\","
        " \"boot_state\": \"%s\", \"idle_slot\": \"%s\", \"idle_ver\": \"%s\","
        " \"bootloader_idf\": \"%s\", \"bootloader_built\": \"%.24s\"},"
        " \"user_text\": \"%.100s\", \"reply_text\": \"%.200s\"}",
        jarvis_ota_running_version(),
        jarvis_state_name(s.state),
        s.status,
        cfg.wifi_ssid,
        rssi,
        ip.ip.addr ? inet_ntoa(ip.ip.addr) : "",
        s.ws_connected ? "true" : "false",
        s.battery_pct,
        (double)mic,
        cfg.volume,
        cfg.open_line ? "true" : "false",
        (long long)uptime_s(),
        jarvis_diag_last_stage(),
        jarvis_diag_stage_name(jarvis_diag_last_stage()),
        (unsigned long)jarvis_diag_last_stage_ms(),
        jarvis_diag_reset_reason(),
        (unsigned long)jarvis_diag_boot_count(),
        jarvis_diag_safeboot() ? "safe" : "risky",
        o->running_part, o->boot_part, o->boot_state,
        o->other_part, o->other_ver, o->bl_idf, o->bl_built,
        s.user_text,
        s.reply_text);
    return (n < 0 || (size_t)n >= cap) ? ESP_FAIL : ESP_OK;
}

/* ---- handlers ------------------------------------------------------------ */

#define CHECK(httpd, ok) do { if (!(ok)) { \
    httpd_resp_send_err(httpd, HTTPD_500_INTERNAL_SERVER_ERROR, "fail"); \
    return ESP_FAIL; } } while (0)

static esp_err_t h_state(httpd_req_t *req)
{
    char buf[2048];
    CHECK(req, state_json(buf, sizeof(buf)) == ESP_OK);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t h_log(httpd_req_t *req)
{
    char *buf = malloc(LOG_RING_SIZE + 1);
    if (!buf) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    portENTER_CRITICAL(&s_log_mux);
    size_t n = 0;
    if (s_log_wrapped) {
        memcpy(buf, s_log_ring + s_log_head, LOG_RING_SIZE - s_log_head);
        n = LOG_RING_SIZE - s_log_head;
    }
    memcpy(buf + n, s_log_ring, s_log_head);
    n += s_log_head;
    portEXIT_CRITICAL(&s_log_mux);
    buf[n] = '\0';
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, buf, (ssize_t)n);
    free(buf);
    return ESP_OK;
}

static esp_err_t h_scan(httpd_req_t *req)
{
    jarvis_wifi_ap_t aps[8];
    size_t n = 0;
    if (!jarvis_wifi_started()) {
        jarvis_wifi_start(jarvis_settings()->wifi_ssid,
                          jarvis_settings()->wifi_pass);
    }
    esp_err_t e = jarvis_wifi_scan(aps, &n, 8);
    if (e != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "scan failed");
    }
    char out[16 * 64];
    size_t used = 0;
    out[used++] = '[';
    for (size_t i = 0; i < n && used < sizeof(out) - 24; i++) {
        used += (size_t)snprintf(out + used, sizeof(out) - used,
                                 "%s{\"ssid\":\"%.32s\",\"rssi\":%d}",
                                 i ? "," : "", aps[i].ssid, aps[i].rssi);
    }
    used += (size_t)snprintf(out + used, sizeof(out) - used, "]");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, out, (ssize_t)used);
}

/* Minimal JSON string extraction for the two flat bodies this API accepts:
 * finds "key" : "value" and copies value with the standard \ escapes undone.
 * (cJSON is deliberately NOT used: the registry espressif/cjson pulled in by
 * esp-sr and IDF's own json component would both provide cJSON symbols.) */
static bool json_str(const char *body, const char *key, char *out, size_t cap)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(body, pat);
    if (!p) {
        return false;
    }
    p += strlen(pat);
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) {
        char c = *p++;
        if (c == '\\' && *p) {
            c = *p++;   /* takes care of \" and \\ well enough here */
        }
        out[n++] = c;
    }
    out[n] = '\0';
    return true;
}

static bool json_num(const char *body, const char *key, int *out)
{
    char pat[24];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(body, pat);
    if (!p) {
        return false;
    }
    *out = (int)strtol(p + strlen(pat), NULL, 10);
    return true;
}

/* Reads a small JSON body ({"k": "v"...}) into out; cap bounded. */
static bool read_json_body(httpd_req_t *req, char *out, size_t cap)
{
    int total = req->content_len;
    if (total <= 0 || (size_t)total >= cap) {
        return false;
    }
    int got = httpd_req_recv(req, out, total);
    out[got > 0 ? got : 0] = '\0';
    return got == total;
}

static esp_err_t h_cmd(httpd_req_t *req)
{
    char body[320];
    if (!read_json_body(req, body, sizeof(body))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    char action[24] = "";
    json_str(body, "action", action, sizeof(action));
    const char *resp = "ok";
    if (!action[0]) {
        resp = "no action";
    } else if (!strcmp(action, "ota")) {
        jarvis_ota_check_async();
        resp = "update check started";
    } else if (!strcmp(action, "reboot")) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":true,\"msg\":\"rebooting\"}",
                        HTTPD_RESP_USE_STRLEN);
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    } else if (!strcmp(action, "volume")) {
        int v = -1;
        if (json_num(body, "value", &v) && v >= 0 && v <= 100) {
            jarvis_settings_set_volume(v);
            bsp_audio_set_volume(v);
        }
    } else if (!strcmp(action, "openline")) {
        bool on = strstr(body, "\"value\":true") != NULL ||
                  strstr(body, "\"value\": true") != NULL;
        jarvis_settings_set_open_line(on);
    } else if (!strcmp(action, "reconnect")) {
        jarvis_ws_start(jarvis_settings()->server_url);
        resp = "reconnecting";
    } else if (!strcmp(action, "ota_url")) {
        /* Point the OTA updater at any base URL ("" disables updates). A
         * local http:// server is fine: esp_https_ota defers the scheme to
         * esp_http_client. This is how a probe image is served from the NAS
         * without waiting on GitHub + Pages. */
        char url[200] = "";
        json_str(body, "value", url, sizeof(url));
        esp_err_t e = jarvis_settings_set_ota_url(url);
        resp = (e == ESP_OK) ? "ota_url updated" : "ota_url rejected";
    } else if (!strcmp(action, "autocheck")) {
        bool on = strstr(body, "\"value\":true") != NULL ||
                  strstr(body, "\"value\": true") != NULL;
        jarvis_diag_set_autocheck(on);
        resp = on ? "autocheck on" : "autocheck off";
    } else if (!strcmp(action, "safeboot")) {
        /* Bring-up mode for the NEXT boot. safe = the order the panel has
         * always survived; risky = Wi-Fi/WebUI first + log hook at the top.
         * A risky boot that crashes forces the following boot safe.        */
        bool safe = strstr(body, "\"value\":true") != NULL ||
                    strstr(body, "\"value\": true") != NULL;
        jarvis_diag_set_safeboot(safe);
        resp = safe ? "next boot: SAFE bring-up" : "next boot: RISKY bring-up";
    } else {
        resp = "unknown action";
    }
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"msg\":\"%s\"}", resp);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t h_wifi(httpd_req_t *req)
{
    char body[256];
    if (!read_json_body(req, body, sizeof(body))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    char ssid[64] = "", pass[64] = "";
    json_str(body, "ssid", ssid, sizeof(ssid));
    json_str(body, "pass", pass, sizeof(pass));
    esp_err_t e = ESP_ERR_INVALID_ARG;
    if (ssid[0]) {
        e = jarvis_settings_set_wifi(ssid, pass);
        if (e == ESP_OK) {
            e = jarvis_wifi_start(ssid, pass);
        }
    }
    char out[128];
    snprintf(out, sizeof(out),
             "{\"ok\":%s,\"msg\":\"wifi set (%s)\"}",
             e == ESP_OK ? "true" : "false", esp_err_to_name(e));
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
}

/* ---- the page ------------------------------------------------------------ */

static const char PAGE[] =
"<!doctype html><html><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>J.A.R.V.I.S. panel</title><style>"
":root{color-scheme:dark}*{box-sizing:border-box}"
"body{margin:0;font:14px/1.5 system-ui,sans-serif;background:#0b0f1a;color:#c9d4f2}"
".wrap{max-width:760px;margin:0 auto;padding:20px}"
"h1{color:#7fd4ff;font-size:20px;margin:0 0 2px}"
".sub{color:#7a89b8;font-size:12px;margin-bottom:18px}"
".grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}"
".card{background:#101a33;border:1px solid #23335e;border-radius:10px;padding:14px}"
".k{color:#7a89b8;font-size:11px;text-transform:uppercase;letter-spacing:.08em}"
".v{font-size:15px;color:#eaf2ff;margin-top:2px;word-break:break-all}"
"button,select,input{font:inherit;background:#141f3d;color:#dbe4ff;"
"border:1px solid #2b3c6e;border-radius:6px;padding:6px 10px}"
"button{cursor:pointer}button:hover{background:#1b2a52}"
".row{display:flex;gap:8px;align-items:center;margin-top:8px;flex-wrap:wrap}"
"pre{background:#0d1530;border:1px solid #23335e;border-radius:8px;"
"padding:10px;height:240px;overflow:auto;font-size:11px;white-space:pre-wrap}"
".ok{color:#7fdc9c}.bad{color:#ff7a90}"
"</style></head><body><div class='wrap'>"
"<h1>J.A.R.V.I.S. panel</h1>"
"<div class='sub' id='sub'>on-device console</div>"
"<div class='grid'>"
"<div class='card'><div class='k'>firmware</div><div class='v' id='fw'>-</div>"
"<div class='k' style='margin-top:8px'>state</div><div class='v' id='st'>-</div>"
"<div class='k' style='margin-top:8px'>status</div><div class='v' id='stat'>-</div></div>"
"<div class='card'><div class='k'>wifi</div><div class='v' id='wifi'>-</div>"
"<div class='k' style='margin-top:8px'>brain link</div><div class='v' id='ws'>-</div>"
"<div class='k' style='margin-top:8px'>battery</div><div class='v' id='bat'>-</div></div>"
"</div>"
"<div class='card' style='margin-top:12px'>"
"<div class='row'>"
"<button onclick='cmd(\"ota\")'>Check for update</button>"
"<button onclick='cmd(\"reconnect\")'>Reconnect brain</button>"
"<button onclick='cmd(\"reboot\")'>Reboot</button>"
"<span>volume <input id='vol' type='number' min='0' max='100' style='width:64px'>"
"<button onclick='setvol()'>set</button></span>"
"<label><input id='ol' type='checkbox'> Open Line</label>"
"</div>"
"<div class='row'>"
"<button onclick='scan()'>Scan wifi</button>"
"<select id='nets'></select>"
"<input id='pass' type='password' placeholder='password' style='width:140px'>"
"<button onclick='join()'>Join</button>"
"</div><div class='row' id='msg' style='color:#7fd4ff'></div></div>"
"<div class='card' style='margin-top:12px'><div class='k'>log tail</div>"
"<pre id='log'>loading…</pre></div>"
"</div><script>"
"function msg(t){document.getElementById('msg').textContent=t;}"
"async function j(url,body){const r=await fetch(url,body?{method:'POST',"
"headers:{'Content-Type':'application/json'},body:JSON.stringify(body)}:undefined);"
"const d=await r.json().catch(()=>({}));return d;}"
"async function cmd(a,v){const d=await j('/api/cmd',{action:a,value:v});msg(d.msg||'');"
"if(a==='reboot')setTimeout(()=>location.reload(),4000);refresh();}"
"async function setvol(){await cmd('volume',+document.getElementById('vol').value);}"
"document.getElementById('ol').onchange=e=>cmd('openline',e.target.checked);"
"async function scan(){msg('scanning…');const d=await j('/api/scan');"
"const s=document.getElementById('nets');s.innerHTML='';"
"(d||[]).forEach(n=>{const o=document.createElement('option');"
"o.value=n.ssid;o.textContent=n.ssid+' ('+n.rssi+' dBm)';s.appendChild(o);});"
"msg(d?d.length+' networks':'no networks');}"
"async function join(){const s=document.getElementById('nets');"
"if(!s.value){msg('scan first');return;}"
"msg('joining '+s.value+'…');"
"const d=await j('/api/wifi',{ssid:s.value,pass:document.getElementById('pass').value});"
"msg(d.msg||'');setTimeout(refresh,3000);}"
"async function refresh(){try{const d=await j('/api/state');"
"document.getElementById('fw').textContent=d.fw;"
"document.getElementById('st').textContent=d.state;"
"document.getElementById('stat').textContent=d.status;"
"document.getElementById('wifi').textContent=d.wifi.ssid+' '+d.wifi.rssi+' dBm — '+d.wifi.ip;"
"const ws=document.getElementById('ws');"
"ws.textContent=d.ws?'connected':'down';ws.className='v '+(d.ws?'ok':'bad');"
"document.getElementById('bat').textContent=(d.battery<0?'?':d.battery+'%');"
"document.getElementById('vol').value=d.volume;"
"document.getElementById('ol').checked=d.open_line;"
"document.getElementById('sub').textContent='uptime '+d.uptime+' s — mic '+(d.mic*100).toFixed(0)+'%';"
"}catch(e){document.getElementById('st').textContent='panel unreachable';}}"
"async function pull(){try{const r=await fetch('/log.txt');"
"document.getElementById('log').textContent=await r.text();"
"const p=document.getElementById('log');p.scrollTop=p.scrollHeight;}catch(e){}}"
"refresh();setInterval(refresh,2000);pull();setInterval(pull,2000);"
"</script></body></html>";

static esp_err_t h_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, PAGE, HTTPD_RESP_USE_STRLEN);
}

static httpd_handle_t s_httpd;
static bool s_log_hooked;

void jarvis_webui_log_start(void)
{
    if (s_log_hooked) {
        return;
    }
    s_log_hooked = true;
    /* capture the log for the tail endpoint (chained to the console) */
    s_log_prev = esp_log_set_vprintf(log_capture_vprintf);
}

esp_err_t jarvis_webui_start(void)
{
    if (s_httpd) {
        return ESP_OK;
    }
    jarvis_webui_log_start();

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    /* The default 4 KB httpd stack is not survivable for these handlers:
     * h_state copies a ~1.5 KB state snapshot + settings + wifi info and
     * formats a JSON body on it - the field-confirmed crash was a stack
     * protection fault in the httpd task the moment the WebUI was opened
     * (stack bounds were exactly 4096). 16 KB covers every handler.      */
    cfg.stack_size = 16384;
    cfg.max_uri_handlers = 10;
    esp_err_t e = httpd_start(&s_httpd, &cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed: %s", esp_err_to_name(e));
        return e;
    }
    httpd_uri_t uris[] = {
        { "/",      HTTP_GET,  h_index, NULL },
        { "/api/state", HTTP_GET,  h_state, NULL },
        { "/log.txt",   HTTP_GET,  h_log,   NULL },
        { "/api/scan",  HTTP_GET,  h_scan,  NULL },
        { "/api/cmd",   HTTP_POST, h_cmd,   NULL },
        { "/api/wifi",  HTTP_POST, h_wifi,  NULL },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }

    /* announce jarvis-panel.local on the LAN */
    esp_err_t me = mdns_init();
    if (me == ESP_OK) {
        mdns_hostname_set("jarvis-panel");
        mdns_instance_name_set("JARVIS Panel");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
    ESP_LOGI(TAG, "WebUI up: http://jarvis-panel.local/ (mDNS %s)",
             me == ESP_OK ? "on" : "failed");
    return ESP_OK;
}
