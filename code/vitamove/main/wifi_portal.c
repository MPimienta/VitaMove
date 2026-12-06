#include "wifi_portal.h"
#include "portal_util.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"

static const char *TAG = "VitaMove_Portal";

#define MAX_SCAN_RESULTS    15
#define FORM_BODY_MAX       512
#define DNS_PORT            53

static const uint8_t k_portal_ip[4] = { 192, 168, 4, 1 };

static httpd_handle_t           s_httpd     = NULL;
static wifi_portal_submit_cb_t  s_on_submit = NULL;
static char                     s_notice[128];
static wifi_ap_record_t         s_scan[MAX_SCAN_RESULTS];
static uint16_t                 s_scan_count = 0;

static TaskHandle_t             s_dns_task = NULL;
static volatile bool            s_dns_run  = false;

// ============================================================================
// WiFi scan (APSTA mode allows scanning while the access point is up)
// ============================================================================
static void scan_networks(void)
{
    wifi_scan_config_t cfg = { .show_hidden = false };
    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) {
        ESP_LOGW(TAG, "No se pudo buscar redes WiFi.");
        s_scan_count = 0;
        return;
    }
    uint16_t n = MAX_SCAN_RESULTS;
    if (esp_wifi_scan_get_ap_records(&n, s_scan) != ESP_OK) n = 0;
    s_scan_count = n;
    ESP_LOGI(TAG, "%u redes encontradas.", (unsigned)n);
}

// ============================================================================
// HTML pages (built in a heap buffer, see page_t below)
// ============================================================================
static const char PAGE_HEAD[] =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>VitaMove WiFi</title><style>"
    "body{font-family:sans-serif;max-width:420px;margin:24px auto;padding:0 16px;"
    "background:#0d1117;color:#e6edf3}h1{font-size:1.35em}"
    "label{display:block;margin-top:14px}"
    "select,input{width:100%;box-sizing:border-box;padding:10px;font-size:1em;margin-top:6px;"
    "border-radius:6px;border:1px solid #30363d;background:#161b22;color:#e6edf3}"
    "button{margin-top:18px;width:100%;padding:12px;font-size:1.05em;border:0;"
    "border-radius:6px;background:#238636;color:#fff}"
    ".n{background:#3d1e20;border:1px solid #f85149;padding:10px;border-radius:6px}"
    ".s{color:#8b949e;font-size:.9em}a{color:#58a6ff}"
    "</style></head><body><h1>Configurar WiFi del reloj</h1>";

static const char PAGE_TAIL[] = "</body></html>";

static const char FORM_TAIL[] =
    "<option value=''>Otra red (escribir abajo)</option></select></label>"
    "<label>O escribe el nombre de la red <span class='s'>(redes ocultas)</span>"
    "<input name='ssid_txt' maxlength='32' autocapitalize='none' autocorrect='off'></label>"
    "<label>Contraseña <span class='s'>(vacía si la red es abierta)</span>"
    "<input name='pass' type='password' maxlength='63'></label>"
    "<button type='submit'>Guardar y conectar</button></form>"
    "<p><a href='/?scan=1'>Buscar redes otra vez</a></p>";

// Pages are built completely in a heap buffer and sent in ONE response with
// Content-Length. Sent piece by piece, a phone that drops the connection
// half-way (Android moving to mobile data, the sign-in pop-up closing) is left
// with a half-drawn form; this way the browser gets all of it or nothing.
#define PAGE_BUF_SIZE   8192

typedef struct {
    char  *buf;
    size_t len;
} page_t;

static bool page_begin(page_t *p)
{
    p->buf = malloc(PAGE_BUF_SIZE);
    p->len = 0;
    if (!p->buf) return false;
    p->buf[0] = '\0';
    return true;
}

// Appends if it fits; keeps 'reserve' bytes free for what must still follow.
static bool page_add(page_t *p, const char *s, size_t reserve)
{
    size_t n = strlen(s);
    if (p->len + n + reserve >= PAGE_BUF_SIZE) return false;
    memcpy(p->buf + p->len, s, n + 1);
    p->len += n;
    return true;
}

static esp_err_t page_finish(httpd_req_t *req, page_t *p)
{
    page_add(p, PAGE_TAIL, 0);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, p->buf, (ssize_t)p->len);
    free(p->buf);
    p->buf = NULL;
    return err;
}

static esp_err_t send_no_memory(httpd_req_t *req)
{
    ESP_LOGE(TAG, "Sin memoria para generar la página.");
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Sin memoria");
}

static esp_err_t send_form(httpd_req_t *req, const char *error)
{
    page_t p;
    if (!page_begin(&p)) return send_no_memory(req);

    char esc[200];
    char line[440];             // one <option>: 2 escaped SSIDs + markup
    const size_t reserve = sizeof(FORM_TAIL) + sizeof(PAGE_TAIL);

    page_add(&p, PAGE_HEAD, reserve);

    const char *msg = (error && error[0]) ? error : s_notice;
    if (msg[0]) {
        portal_html_escape(msg, esc, sizeof(esc));
        snprintf(line, sizeof(line), "<p class='n'>%s</p>", esc);
        page_add(&p, line, reserve);
    }

    page_add(&p, "<form method='POST' action='/save'>"
                 "<label>Red WiFi<select name='ssid_sel'>", reserve);

    // Visible networks, strongest first (scan order), without duplicates.
    // If the buffer gets full, the remaining (weakest) networks are left out,
    // but the rest of the form always fits.
    for (uint16_t i = 0; i < s_scan_count; i++) {
        const char *ssid = (const char *)s_scan[i].ssid;
        if (ssid[0] == '\0') continue;
        bool dup = false;
        for (uint16_t j = 0; j < i; j++) {
            if (strcmp(ssid, (const char *)s_scan[j].ssid) == 0) { dup = true; break; }
        }
        if (dup) continue;

        portal_html_escape(ssid, esc, sizeof(esc));
        snprintf(line, sizeof(line), "<option value=\"%s\">%s%s</option>", esc, esc,
                 s_scan[i].authmode == WIFI_AUTH_OPEN ? " (abierta)" : "");
        if (!page_add(&p, line, reserve)) break;
    }

    page_add(&p, FORM_TAIL, sizeof(PAGE_TAIL));
    return page_finish(req, &p);
}

static esp_err_t root_get_handler(httpd_req_t *req)
{
    char query[32];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        strstr(query, "scan=1") != NULL) {
        scan_networks();
    }
    return send_form(req, NULL);
}

// Reads one form field and URL-decodes it. Missing field -> empty string.
static void form_field(const char *body, const char *key, char *out, size_t out_len)
{
    char raw[200];
    out[0] = '\0';
    if (httpd_query_key_value(body, key, raw, sizeof(raw)) == ESP_OK) {
        if (!portal_url_decode(raw, out, out_len)) out[0] = '\0';
    }
}

static esp_err_t save_post_handler(httpd_req_t *req)
{
    char body[FORM_BODY_MAX + 1];
    int total = req->content_len;
    if (total <= 0 || total > FORM_BODY_MAX) {
        return send_form(req, "Datos no válidos.");
    }
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, total - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return ESP_FAIL;
        }
        got += r;
    }
    body[got] = '\0';

    char sel[33], txt[33], pass[64];
    form_field(body, "ssid_sel", sel, sizeof(sel));
    form_field(body, "ssid_txt", txt, sizeof(txt));
    form_field(body, "pass", pass, sizeof(pass));
    const char *ssid = txt[0] ? txt : sel;      // typed name wins over the list

    const char *err = portal_check_credentials(ssid, pass);
    if (err) {
        return send_form(req, err);
    }

    // The credentials arrived complete: apply them even if the phone does not
    // stay to read the confirmation page
    ESP_LOGI(TAG, "Credenciales recibidas para '%s'.", ssid);
    if (s_on_submit) s_on_submit(ssid, pass);

    page_t p;
    if (!page_begin(&p)) return send_no_memory(req);
    char esc[200], line[400];
    portal_html_escape(ssid, esc, sizeof(esc));
    page_add(&p, PAGE_HEAD, sizeof(PAGE_TAIL));
    snprintf(line, sizeof(line),
             "<p>Guardado. El reloj se va a conectar a <b>%s</b>.</p>"
             "<p class='s'>Esta red del reloj se cerrará en unos segundos. "
             "Si la contraseña no es correcta, volverá a aparecer para intentarlo de nuevo.</p>",
             esc);
    page_add(&p, line, sizeof(PAGE_TAIL));
    return page_finish(req, &p);
}

// Captive portal: any unknown URL (phone connectivity checks such as
// /generate_204 or /hotspot-detect.html) is redirected to the form.
static esp_err_t redirect_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" WIFI_PORTAL_IP_STR "/");
    httpd_resp_send(req, "Redirect", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

// ============================================================================
// Captive DNS: answers every name with the portal address, so the phone shows
// the setup page automatically after joining the watch's network.
// ============================================================================
static void dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "DNS: no se pudo crear el socket.");
        goto out;
    }
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "DNS: no se pudo usar el puerto 53.");
        close(sock);
        goto out;
    }
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };   // wake up to check s_dns_run
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t buf[512];
    while (s_dns_run) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int len = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (len <= 0) continue;
        size_t rlen = portal_dns_build_response(buf, (size_t)len, sizeof(buf), k_portal_ip);
        if (rlen > 0) {
            sendto(sock, buf, rlen, 0, (struct sockaddr *)&from, from_len);
        }
    }
    close(sock);
out:
    s_dns_task = NULL;
    vTaskDelete(NULL);
}

// ============================================================================
// PUBLIC API
// ============================================================================
esp_err_t wifi_portal_start(wifi_portal_submit_cb_t on_submit, const char *notice)
{
    if (s_httpd) return ESP_OK;

    s_on_submit = on_submit;
    strlcpy(s_notice, notice ? notice : "", sizeof(s_notice));
    scan_networks();

    // Phones drop connections early all the time (connectivity checks, closed
    // pop-ups); the HTTP server logs each one as a warning. Errors only.
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;
    cfg.lru_purge_enable = true;            // phones open many sockets for checks
    esp_err_t err = httpd_start(&s_httpd, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo arrancar el servidor web (%s).", esp_err_to_name(err));
        s_httpd = NULL;
        return err;
    }

    const httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = root_get_handler };
    const httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = save_post_handler };
    httpd_register_uri_handler(s_httpd, &root);
    httpd_register_uri_handler(s_httpd, &save);
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, redirect_handler);

    // Wait for a previous DNS task to finish before binding port 53 again
    for (int i = 0; i < 30 && s_dns_task != NULL; i++) vTaskDelay(pdMS_TO_TICKS(100));
    s_dns_run = true;
    if (xTaskCreate(dns_task, "portal_dns", 3072, NULL, 4, &s_dns_task) != pdPASS) {
        s_dns_run = false;
        s_dns_task = NULL;
        ESP_LOGW(TAG, "DNS no disponible: abre http://" WIFI_PORTAL_IP_STR " a mano.");
    }

    ESP_LOGI(TAG, "Portal de configuración activo en http://" WIFI_PORTAL_IP_STR);
    return ESP_OK;
}

void wifi_portal_stop(void)
{
    s_dns_run = false;      // the DNS task exits within ~1 s
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
        ESP_LOGI(TAG, "Portal de configuración cerrado.");
    }
}

bool wifi_portal_running(void)
{
    return s_httpd != NULL;
}
