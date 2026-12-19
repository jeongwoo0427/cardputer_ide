/*
 * Browser side of the network settings, and the captive portal.
 *
 *   GET  /               web IDE if installed (CardputerIDE/www), else the setup page
 *   GET  /wifi           setup page (status, saved networks, scan + join)
 *   GET  /wifi/status    JSON status
 *   GET  /wifi/scan      JSON list of networks in range (takes a few seconds)
 *   POST /wifi/join      form body ssid=&pass=  -> {"id":N}; poll /wifi/status
 *   POST /wifi/forget    form body ssid=
 *
 * Any other URL that arrives over the hotspot is redirected to "/", which
 * is what makes phones open the page by themselves after joining CardputerIDE-xxxx.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "pf_net.h"
#include "pf_net_priv.h"

static const char *TAG = "pf_web";

static const char PAGE[] =
"<!doctype html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>CardputerIDE Wi-Fi</title><style>"
"body{font:15px system-ui,sans-serif;margin:0;background:#111;color:#eee}"
"main{max-width:520px;margin:auto;padding:16px}h1{font-size:20px;color:#e87518;margin:4px 0 12px}"
"h2{font-size:15px;color:#aaa;margin:20px 0 6px}.card{background:#1d1d1d;border-radius:8px;padding:10px 12px}"
".row{display:flex;justify-content:space-between;align-items:center;padding:9px 4px;border-bottom:1px solid #2a2a2a}"
".row:last-child{border:0}.net{cursor:pointer}.net:hover{background:#262626}.dim{color:#888;font-size:13px}"
"button{background:#e87518;color:#000;border:0;border-radius:6px;padding:8px 14px;font-weight:600}"
"button.ghost{background:#333;color:#ddd}input{width:100%;box-sizing:border-box;padding:9px;margin:6px 0;"
"background:#000;color:#eee;border:1px solid #444;border-radius:6px;font-size:15px}"
".ok{color:#4c4}.bad{color:#f55}#form{display:none}"
"</style></head><body><main><h1>CardputerIDE Wi-Fi</h1>"
"<div class=card id=st>...</div>"
"<h2>Saved networks</h2><div class=card id=saved></div>"
"<h2>Join a network <button class=ghost onclick=scan() id=sb>Scan</button></h2>"
"<div class=card id=list><span class=dim>press Scan</span></div>"
"<div class=card id=form><b id=fs></b><input id=pw type=password placeholder=password autocomplete=off>"
"<label class=dim><input type=checkbox style=width:auto onchange=\"pw.type=this.checked?'text':'password'\"> show</label> "
"<button onclick=join()>Connect</button> <button class=ghost onclick=\"form.style.display='none'\">Cancel</button>"
"<div id=msg></div></div>"
"<p class=dim>The password is stored on the device (NVS), not on the SD card.</p>"
"</main><script>"
"const Q='';"
"async function login(){const p=prompt('Web password');if(p===null)throw 0;await fetch('/auth/login',{method:'POST',body:p})}"
"const $=id=>document.getElementById(id),E=s=>s.replace(/[&<>\"']/g,c=>'&#'+c.charCodeAt(0)+';');"
"let sel='',jid=0;"
"async function J(u,b){const r=await fetch(u+Q,b?{method:'POST',body:new URLSearchParams(b)}:{});if(r.status==401){await login();return J(u,b)}return r.json()}"
"function bars(r){return r>-55?'\\u2582\\u2584\\u2586\\u2588':r>-67?'\\u2582\\u2584\\u2586':r>-78?'\\u2582\\u2584':'\\u2582'}"
"async function status(){try{const s=await J('/wifi/status');"
"let h='<div class=row><span>Router</span><span class='+(s.state=='connected'?'ok':'dim')+'>'"
"+(s.state=='connected'?E(s.ssid)+' &middot; '+s.ip:s.state=='connecting'?'joining '+E(s.ssid)+'...':s.state)+'</span></div>';"
"if(s.state=='connected')h+='<div class=row><span>Address</span><span>http://'+E(s.host)+'.local</span></div>';"
"h+='<div class=row><span>Hotspot</span><span class=dim>'+(s.ap_on?E(s.ap_ssid):'off')+'</span></div>';"
"if(!s.nvs_ok)h+='<div class=bad>settings storage unavailable: not saved after reboot</div>';$('st').innerHTML=h;"
"$('saved').innerHTML=s.saved.length?s.saved.map(n=>'<div class=row><span>'+E(n)+'</span><button class=ghost onclick=\"forget(this)\" data-s=\"'+E(n)+'\">Forget</button></div>').join(''):'<span class=dim>none</span>';"
"if(jid&&s.join_done_id>=jid){$('msg').innerHTML=s.join_ok?'<span class=ok>connected: '+s.ip+'</span>':'<span class=bad>failed: '+E(s.reason)+'</span>';jid=0}"
"}catch(e){}}"
"async function scan(){$('sb').disabled=1;$('list').innerHTML='<span class=dim>scanning...</span>';"
"try{const l=await J('/wifi/scan');$('list').innerHTML=l.length?l.map(n=>'<div class=\"row net\" data-s=\"'+E(n.ssid)+'\" data-o='+(n.open?1:0)+' onclick=pick(this)><span>'+E(n.ssid)+(n.saved?' <span class=dim>(saved)</span>':'')+'</span><span class=dim>'+(n.open?'open ':'')+bars(n.rssi)+'</span></div>').join(''):'<span class=dim>no networks found</span>'}"
"catch(e){$('list').innerHTML='<span class=bad>scan failed</span>'}$('sb').disabled=0}"
"function pick(el){sel=el.dataset.s;$('fs').textContent=sel;$('pw').value='';$('pw').style.display=el.dataset.o=='1'?'none':'';$('msg').innerHTML='';$('form').style.display='block';$('pw').focus()}"
"async function join(){$('msg').innerHTML='<span class=dim>connecting... (the hotspot may drop for a moment)</span>';"
"const r=await J('/wifi/join',{ssid:sel,pass:$('pw').value});jid=r.id||0}"
"async function forget(b){await J('/wifi/forget',{ssid:b.dataset.s});status()}"
"status();setInterval(status,1500);"
"</script></body></html>";

/* ---- helpers ---- */

/* Append @p s as a JSON string literal. */
static void json_str(char *out, size_t max, const char *s)
{
    size_t n = strlen(out);
    if (n + 1 < max) {
        out[n++] = '"';
    }
    for (; *s && n + 7 < max; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = c;
        } else if (c < 0x20) {
            n += snprintf(out + n, max - n, "\\u%04x", c);
        } else {
            out[n++] = c;
        }
    }
    if (n + 1 < max) {
        out[n++] = '"';
    }
    out[n] = '\0';
}

static void cat(char *out, size_t max, const char *s)
{
    strlcat(out, s, max);
}

/* Decode application/x-www-form-urlencoded value in place. */
static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') {
            *o++ = ' ';
        } else if (*s == '%' && s[1] && s[2]) {
            char hex[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = '\0';
}

/* Read a small form body and pull one field (decoded). */
static bool form_field(const char *body, const char *key, char *out, size_t max)
{
    char raw[200];
    if (httpd_query_key_value(body, key, raw, sizeof(raw)) != ESP_OK) {
        return false;
    }
    url_decode(raw);
    if (strlen(raw) >= max) {
        return false;
    }
    strcpy(out, raw);
    return true;
}

static int read_body(httpd_req_t *req, char *buf, size_t max)
{
    if (req->content_len >= max) {
        return -1;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n <= 0) {
            return -1;
        }
        got += n;
    }
    buf[got] = '\0';
    return (int)got;
}

static const char *state_name(pf_net_state_t s)
{
    switch (s) {
    case PF_NET_SEARCHING:  return "searching";
    case PF_NET_CONNECTING: return "connecting";
    case PF_NET_CONNECTED:  return "connected";
    case PF_NET_FAILED:     return "failed";
    default:                return "not set up";
    }
}

static esp_err_t send_json(httpd_req_t *req, const char *json)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

/* ---- handlers ---- */

static esp_err_t h_wifi_page(httpd_req_t *req);

/* "/": the web IDE when it is installed on the SD card, else Wi-Fi setup. */
static esp_err_t h_root(httpd_req_t *req)
{
    if (pf_files_have_ide() && pf_files_send_static(req, "index.html") != ESP_ERR_NOT_FOUND) {
        return ESP_OK;
    }
    return h_wifi_page(req);
}

static esp_err_t h_wifi_page(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, PAGE, sizeof(PAGE) - 1);
}

static esp_err_t h_status(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    pf_net_status_t s;
    pf_net_get_status(&s);
    char saved[PF_NET_MAX_SAVED][33];
    int ns = pf_net_saved(saved, PF_NET_MAX_SAVED);

    char *j = malloc(1024);
    if (!j) {
        return ESP_ERR_NO_MEM;
    }
    snprintf(j, 1024, "{\"state\":\"%s\",\"ssid\":", state_name(s.state));
    json_str(j, 1024, s.ssid);
    char tmp[160];
    snprintf(tmp, sizeof(tmp), ",\"ip\":\"%s\",\"rssi\":%d,\"host\":", s.ip, s.rssi);
    cat(j, 1024, tmp);
    json_str(j, 1024, s.host);
    cat(j, 1024, ",\"reason\":");
    json_str(j, 1024, pf_net_reason_str(s.last_reason));
    snprintf(tmp, sizeof(tmp), ",\"mode\":\"%s\",\"ap_on\":%s,\"ap_clients\":%d,\"ap_off_in\":%d,\"ap_ssid\":",
             pf_net_mode_name(s.mode), s.ap_on ? "true" : "false", s.ap_clients, s.ap_off_in);
    cat(j, 1024, tmp);
    json_str(j, 1024, s.ap_ssid);
    snprintf(tmp, sizeof(tmp), ",\"nvs_ok\":%s,\"join_done_id\":%lu,\"join_ok\":%s,\"saved\":[",
             s.nvs_ok ? "true" : "false", (unsigned long)s.join_done_id, s.join_ok ? "true" : "false");
    cat(j, 1024, tmp);
    for (int i = 0; i < ns; i++) {
        if (i) {
            cat(j, 1024, ",");
        }
        json_str(j, 1024, saved[i]);
    }
    cat(j, 1024, "]}\n");
    esp_err_t err = send_json(req, j);
    free(j);
    return err;
}

static esp_err_t h_scan(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    const int max = 20;
    pf_net_ap_t *aps = calloc(max, sizeof(*aps));
    char *j = malloc(2048);
    if (!aps || !j) {
        free(aps);
        free(j);
        return ESP_ERR_NO_MEM;
    }
    int n = pf_net_scan(aps, max);
    if (n < 0) {
        free(aps);
        free(j);
        httpd_resp_set_status(req, "503 Service Unavailable");
        return send_json(req, "{\"error\":\"scan failed\"}\n");
    }
    strcpy(j, "[");
    for (int i = 0; i < n; i++) {
        char tmp[64];
        cat(j, 2048, i ? ",{\"ssid\":" : "{\"ssid\":");
        json_str(j, 2048, aps[i].ssid);
        snprintf(tmp, sizeof(tmp), ",\"rssi\":%d,\"open\":%s,\"saved\":%s}", aps[i].rssi,
                 aps[i].open ? "true" : "false", aps[i].saved ? "true" : "false");
        cat(j, 2048, tmp);
    }
    cat(j, 2048, "]\n");
    esp_err_t err = send_json(req, j);
    free(aps);
    free(j);
    return err;
}

static esp_err_t h_join(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char body[512], ssid[33], pass[65] = "";
    if (read_body(req, body, sizeof(body)) < 0 || !form_field(body, "ssid", ssid, sizeof(ssid))) {
        httpd_resp_set_status(req, "400 Bad Request");
        return send_json(req, "{\"error\":\"ssid required\"}\n");
    }
    form_field(body, "pass", pass, sizeof(pass));
    uint32_t id = 0;
    if (pf_net_join(ssid, pass, &id) != ESP_OK) {
        httpd_resp_set_status(req, "400 Bad Request");
        return send_json(req, "{\"error\":\"bad ssid or password\"}\n");
    }
    ESP_LOGI(TAG, "join '%s' requested from the web page", ssid);
    char out[32];
    snprintf(out, sizeof(out), "{\"id\":%lu}\n", (unsigned long)id);
    return send_json(req, out);
}

static esp_err_t h_forget(httpd_req_t *req)
{
    if (!pf_http_authorized(req)) {
        return ESP_OK;
    }
    char body[128], ssid[33];
    if (read_body(req, body, sizeof(body)) < 0 || !form_field(body, "ssid", ssid, sizeof(ssid))) {
        httpd_resp_set_status(req, "400 Bad Request");
        return send_json(req, "{\"error\":\"ssid required\"}\n");
    }
    esp_err_t err = pf_net_forget(ssid);
    return send_json(req, err == ESP_OK ? "{\"ok\":true}\n" : "{\"ok\":false}\n");
}

/* Unknown URL: over the hotspot, send the browser to "/" (captive portal);
 * on the router side a plain 404. */
esp_err_t pf_web_not_found(httpd_req_t *req)
{
    struct sockaddr_in6 local;
    socklen_t len = sizeof(local);
    bool via_ap = false;
    int fd = httpd_req_to_sockfd(req);
    if (getsockname(fd, (struct sockaddr *)&local, &len) == 0) {
        uint32_t ap = inet_addr(PF_NET_AP_IP);
        if (local.sin6_family == AF_INET) {
            via_ap = ((struct sockaddr_in *)&local)->sin_addr.s_addr == ap;
        } else if (local.sin6_family == AF_INET6) {
            /* IPv4-mapped IPv6 (::ffff:a.b.c.d) */
            via_ap = memcmp(&local.sin6_addr.s6_addr[12], &ap, 4) == 0;
        }
    }
    if (!via_ap) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
        return ESP_FAIL;
    }
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" PF_NET_AP_IP "/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, "");
    return ESP_OK;
}

static esp_err_t on_404(httpd_req_t *req, httpd_err_code_t code)
{
    return pf_web_not_found(req);
}

void pf_web_register(httpd_handle_t srv)
{
    const httpd_uri_t uris[] = {
        {.uri = "/",             .method = HTTP_GET,  .handler = h_root},
        {.uri = "/wifi",         .method = HTTP_GET,  .handler = h_wifi_page},
        {.uri = "/wifi/status",  .method = HTTP_GET,  .handler = h_status},
        {.uri = "/wifi/scan",    .method = HTTP_GET,  .handler = h_scan},
        {.uri = "/wifi/join",    .method = HTTP_POST, .handler = h_join},
        {.uri = "/wifi/forget",  .method = HTTP_POST, .handler = h_forget},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, on_404);
}
