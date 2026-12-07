#include "reminders.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "cJSON.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "nvs.h"
static const char *TAG = "VitaMove_Remind";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()      taskENTER_CRITICAL(&s_lock)
#define UNLOCK()    taskEXIT_CRITICAL(&s_lock)
#define LOGI(...)   ESP_LOGI(TAG, __VA_ARGS__)
#define LOGW(...)   ESP_LOGW(TAG, __VA_ARGS__)
#else   // host unit tests
#define LOCK()
#define UNLOCK()
#define LOGI(...)
#define LOGW(...)
#endif

#define NVS_NAMESPACE       "reminders"
#define NVS_KEY_LIST        "list"      // last accepted JSON ("[]" = none)
#define NVS_KEY_LAST_MIN    "last_min"  // last minute checked when one fired (no repeats after reboot)
#define JSON_MAX_LEN        4096

#define MIN_VALID_EPOCH_S   1704067200  // 2024-01-01: older = clock not set
#define ACTIVE_QUEUE_LEN    8
#define EVENT_QUEUE_LEN     16
#define REFIRE_GUARD_MIN    60          // never the same reminder twice within this
#define DAYS_ALL            0x7F

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static vm_reminder_def_t s_list[VM_REMINDER_MAX];
static int64_t  s_fired_min[VM_REMINDER_MAX];   // epoch minute each one last fired
static size_t   s_count;
static uint32_t s_version = 1;

static int64_t  s_last_min;         // last epoch minute checked (0 = not started)
static int64_t  s_nvs_last_min;

typedef struct {
    uint32_t seq;
    char     id[VM_REMINDER_ID_LEN];
    char     text[VM_REMINDER_TEXT_LEN];
    uint8_t  hour, min;
    bool     dynamic, missed_sent;
    int64_t  fired_ms;
} active_t;

static active_t s_active[ACTIVE_QUEUE_LEN];
static size_t   s_act_head, s_act_count;
static uint32_t s_act_next_seq = 1;

static vm_reminder_event_t s_events[EVENT_QUEUE_LEN];
static size_t   s_ev_head, s_ev_count;
static uint32_t s_ev_next_seq = 1;

// ---------------------------------------------------------------------------
// NVS
// ---------------------------------------------------------------------------
#ifdef ESP_PLATFORM
static char *nvs_load_json(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return NULL;
    size_t len = 0;
    char *buf = NULL;
    if (nvs_get_str(h, NVS_KEY_LIST, NULL, &len) == ESP_OK && len >= 1 && len <= JSON_MAX_LEN + 1) {
        buf = malloc(len);
        if (buf && nvs_get_str(h, NVS_KEY_LIST, buf, &len) != ESP_OK) { free(buf); buf = NULL; }
    }
    int64_t last = 0;
    if (nvs_get_i64(h, NVS_KEY_LAST_MIN, &last) == ESP_OK) s_nvs_last_min = last;
    nvs_close(h);
    return buf;
}

static void nvs_save_json(const char *json)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, NVS_KEY_LIST, json) == ESP_OK) nvs_commit(h);
    else LOGW("No se pudo guardar la lista de recordatorios.");
    nvs_close(h);
}

static void nvs_save_last_min(int64_t m)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_i64(h, NVS_KEY_LAST_MIN, m) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}
#else
static char *nvs_load_json(void) { return NULL; }
static void nvs_save_json(const char *json) { (void)json; }
static void nvs_save_last_min(int64_t m) { (void)m; }
#endif

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------
static bool valid_id(const char *id)
{
    size_t n = strlen(id);
    if (n == 0 || n >= VM_REMINDER_ID_LEN) return false;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

// UTF-8 text: trimmed, never cut inside a character, no control characters
static bool copy_text(char *dst, size_t cap, const char *src)
{
    while (*src == ' ') src++;
    size_t n = strlen(src);
    while (n > 0 && src[n - 1] == ' ') n--;
    if (n == 0) return false;
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    }
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)src[i] < 0x20) return false;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
    return true;
}

static bool parse_time(const char *s, uint8_t *h, uint8_t *m)
{
    int hh, mm;
    char extra;
    if (!s || sscanf(s, "%d:%d%c", &hh, &mm, &extra) != 2) return false;
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
    *h = (uint8_t)hh; *m = (uint8_t)mm;
    return true;
}

static bool parse_date(const char *s, uint16_t *y, uint8_t *mo, uint8_t *d)
{
    int yy, mm, dd;
    char extra;
    if (!s || sscanf(s, "%d-%d-%d%c", &yy, &mm, &dd, &extra) != 3) return false;
    if (yy < 2024 || yy > 2099 || mm < 1 || mm > 12 || dd < 1 || dd > 31) return false;
    *y = (uint16_t)yy; *mo = (uint8_t)mm; *d = (uint8_t)dd;
    return true;
}

// Day name -> bit (0 = Monday), -1 if unknown
static int day_bit(const char *s)
{
    static const char *const en[7] = { "mon", "tue", "wed", "thu", "fri", "sat", "sun" };
    static const char *const es[7] = { "lun", "mar", "mie", "jue", "vie", "sab", "dom" };
    for (int i = 0; i < 7; i++) {
        if (strcmp(s, en[i]) == 0 || strcmp(s, es[i]) == 0) return i;
    }
    if (strcmp(s, "mié") == 0) return 2;
    if (strcmp(s, "sáb") == 0) return 5;
    return -1;
}

// Returns the days mask, or 0 if the field is present but unusable
static uint8_t parse_days(const cJSON *days)
{
    if (!days) return DAYS_ALL;
    if (cJSON_IsString(days)) {
        const char *s = days->valuestring;
        if (strcmp(s, "daily") == 0 || strcmp(s, "diario") == 0) return DAYS_ALL;
        if (strcmp(s, "weekdays") == 0 || strcmp(s, "laborables") == 0) return 0x1F;
        if (strcmp(s, "weekend") == 0 || strcmp(s, "fin_de_semana") == 0) return 0x60;
        int b = day_bit(s);
        return b >= 0 ? (uint8_t)(1u << b) : 0;
    }
    if (cJSON_IsArray(days)) {
        uint8_t mask = 0;
        const cJSON *d;
        cJSON_ArrayForEach(d, days) {
            if (!cJSON_IsString(d)) continue;
            int b = day_bit(d->valuestring);
            if (b >= 0) mask |= (uint8_t)(1u << b);
        }
        return mask;
    }
    return 0;
}

static int parse_list(const char *json, vm_reminder_def_t *out, size_t max)
{
    cJSON *root = cJSON_Parse(json);
    if (!cJSON_IsArray(root)) {
        cJSON_Delete(root);
        return -1;
    }
    size_t n = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, root) {
        if (n >= max) break;
        if (!cJSON_IsObject(item)) continue;
        const cJSON *id   = cJSON_GetObjectItemCaseSensitive(item, "id");
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(item, "text");
        const cJSON *tm   = cJSON_GetObjectItemCaseSensitive(item, "time");
        const cJSON *date = cJSON_GetObjectItemCaseSensitive(item, "date");
        if (!cJSON_IsString(id) || !valid_id(id->valuestring)) continue;
        if (!cJSON_IsString(text) || !cJSON_IsString(tm)) continue;

        vm_reminder_def_t r = {0};
        strcpy(r.id, id->valuestring);
        if (!copy_text(r.text, sizeof(r.text), text->valuestring)) continue;
        if (!parse_time(tm->valuestring, &r.hour, &r.min)) continue;

        if (date) {
            if (!cJSON_IsString(date) || !parse_date(date->valuestring, &r.year, &r.month, &r.day)) continue;
        } else {
            r.days = parse_days(cJSON_GetObjectItemCaseSensitive(item, "days"));
            if (r.days == 0) continue;
        }

        bool dup = false;
        for (size_t k = 0; k < n; k++) dup |= (strcmp(out[k].id, r.id) == 0);
        if (dup) continue;
        out[n++] = r;
    }
    cJSON_Delete(root);
    return (int)n;
}

static void apply(const vm_reminder_def_t *src, size_t n)
{
    LOCK();
    if (n) memcpy(s_list, src, n * sizeof(src[0]));
    s_count = n;
    memset(s_fired_min, 0, sizeof(s_fired_min));
    s_version++;
    UNLOCK();
}

// ---------------------------------------------------------------------------
// Queues (call with LOCK held)
// ---------------------------------------------------------------------------
static void push_event_locked(uint8_t type, const active_t *a, int64_t now_ms)
{
    if (s_ev_count == EVENT_QUEUE_LEN) {
        s_ev_head = (s_ev_head + 1) % EVENT_QUEUE_LEN;
        s_ev_count--;
    }
    vm_reminder_event_t *e = &s_events[(s_ev_head + s_ev_count) % EVENT_QUEUE_LEN];
    s_ev_count++;
    memset(e, 0, sizeof(*e));
    e->seq = s_ev_next_seq++;
    e->type = type;
    e->dynamic = a->dynamic;
    e->t_ms = now_ms;
    e->delay_s = type == VM_REM_EVT_FIRED ? 0 : (uint32_t)((now_ms - a->fired_ms) / 1000);
    e->hour = a->hour;
    e->min = a->min;
    strcpy(e->id, a->id);
    strcpy(e->text, a->text);
}

static void push_active_locked(const char *id, const char *text, uint8_t h, uint8_t m,
                               bool dynamic, int64_t now_ms)
{
    if (s_act_count == ACTIVE_QUEUE_LEN) {
        // Full: drop the oldest waiting one (never the one on screen)
        for (size_t k = 1; k + 1 < s_act_count; k++) {
            s_active[(s_act_head + k) % ACTIVE_QUEUE_LEN] = s_active[(s_act_head + k + 1) % ACTIVE_QUEUE_LEN];
        }
        s_act_count--;
    }
    active_t *a = &s_active[(s_act_head + s_act_count) % ACTIVE_QUEUE_LEN];
    s_act_count++;
    memset(a, 0, sizeof(*a));
    a->seq = s_act_next_seq++;
    strlcpy(a->id, id, sizeof(a->id));
    strlcpy(a->text, text, sizeof(a->text));
    a->hour = h;
    a->min = m;
    a->dynamic = dynamic;
    a->fired_ms = now_ms;
    push_event_locked(VM_REM_EVT_FIRED, a, now_ms);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void reminders_init(void)
{
    vm_reminder_def_t parsed[VM_REMINDER_MAX];
    int n = 0;
    char *json = nvs_load_json();
    if (json) {
        n = parse_list(json, parsed, VM_REMINDER_MAX);
        free(json);
    }
    apply(n > 0 ? parsed : NULL, n > 0 ? (size_t)n : 0);
    LOGI("%u recordatorio(s) guardado(s).", (unsigned)s_count);
}

int reminders_set_json(const char *json)
{
    if (!json || strlen(json) > JSON_MAX_LEN) return -1;
    vm_reminder_def_t parsed[VM_REMINDER_MAX];
    int n = parse_list(json, parsed, VM_REMINDER_MAX);
    if (n < 0) {
        LOGW("Lista de recordatorios recibida no válida (no es un array JSON).");
        return -1;
    }
    nvs_save_json(n > 0 ? json : "[]");
    apply(parsed, (size_t)n);
    LOGI("Recordatorios actualizados: %d.", n);
    return n;
}

size_t reminders_get(vm_reminder_def_t *out, size_t max)
{
    LOCK();
    size_t n = s_count < max ? s_count : max;
    memcpy(out, s_list, n * sizeof(s_list[0]));
    UNLOCK();
    return n;
}

uint32_t reminders_version(void)
{
    LOCK();
    uint32_t v = s_version;
    UNLOCK();
    return v;
}

static bool matches(const vm_reminder_def_t *r, const struct tm *t)
{
    if (t->tm_hour != r->hour || t->tm_min != r->min) return false;
    if (r->year) {
        return t->tm_year + 1900 == r->year && t->tm_mon + 1 == r->month && t->tm_mday == r->day;
    }
    int bit = (t->tm_wday + 6) % 7;         // tm_wday 0 = Sunday -> bit 6
    return (r->days >> bit) & 1;
}

int reminders_tick(time_t now, int64_t now_ms)
{
    int fired = 0;

    LOCK();
    // "Missed": still on screen / waiting after VM_REMINDER_MISSED_MS
    for (size_t k = 0; k < s_act_count; k++) {
        active_t *a = &s_active[(s_act_head + k) % ACTIVE_QUEUE_LEN];
        if (!a->missed_sent && now_ms - a->fired_ms >= VM_REMINDER_MISSED_MS) {
            a->missed_sent = true;
            push_event_locked(VM_REM_EVT_MISSED, a, now_ms);
        }
    }
    UNLOCK();

    if (now < MIN_VALID_EPOCH_S) return 0;          // clock not set yet
    int64_t now_min = (int64_t)now / 60;

    if (s_last_min == 0) {
        // First check: look back a little (late boot / clock just set), but
        // never before the last minute already handled before a reboot
        s_last_min = now_min - VM_REMINDER_CATCHUP_MIN;
        if (s_nvs_last_min > s_last_min && s_nvs_last_min <= now_min) s_last_min = s_nvs_last_min;
    }
    if (now_min < s_last_min) {                      // clock moved back
        s_last_min = now_min;
        return 0;
    }
    if (now_min == s_last_min) return 0;

    int64_t from = s_last_min + 1;
    if (from < now_min - VM_REMINDER_CATCHUP_MIN + 1) from = now_min - VM_REMINDER_CATCHUP_MIN + 1;

    for (int64_t m = from; m <= now_min; m++) {
        time_t t = (time_t)(m * 60);
        struct tm lt;
        localtime_r(&t, &lt);
        LOCK();
        for (size_t i = 0; i < s_count; i++) {
            const vm_reminder_def_t *r = &s_list[i];
            if (!matches(r, &lt)) continue;
            if (s_fired_min[i] && m - s_fired_min[i] < REFIRE_GUARD_MIN) continue;
            s_fired_min[i] = m;
            push_active_locked(r->id, r->text, r->hour, r->min, false, now_ms);
            fired++;
        }
        UNLOCK();
    }
    s_last_min = now_min;
    if (fired) {
        nvs_save_last_min(now_min);
        LOGI("%d recordatorio(s) activado(s).", fired);
    }
    return fired;
}

bool reminders_fire_now(const char *id, const char *text, int64_t now_ms)
{
    char clean[VM_REMINDER_TEXT_LEN];
    if (!text || !copy_text(clean, sizeof(clean), text)) return false;
    time_t now = time(NULL);
    struct tm lt = {0};
    if (now >= MIN_VALID_EPOCH_S) localtime_r(&now, &lt);
    LOCK();
    push_active_locked(id && id[0] ? id : "dynamic", clean, (uint8_t)lt.tm_hour, (uint8_t)lt.tm_min,
                       true, now_ms);
    UNLOCK();
    return true;
}

bool reminders_get_active(vm_reminder_active_t *out)
{
    memset(out, 0, sizeof(*out));
    LOCK();
    if (s_act_count > 0) {
        const active_t *a = &s_active[s_act_head];
        out->active = true;
        out->seq = a->seq;
        strcpy(out->id, a->id);
        strcpy(out->text, a->text);
        out->hour = a->hour;
        out->min = a->min;
        out->dynamic = a->dynamic;
        out->fired_ms = a->fired_ms;
        out->pending = (uint8_t)(s_act_count - 1);
    }
    UNLOCK();
    return out->active;
}

void reminders_ack(uint32_t seq, int64_t now_ms)
{
    LOCK();
    if (s_act_count > 0 && s_active[s_act_head].seq == seq) {
        push_event_locked(VM_REM_EVT_ACK, &s_active[s_act_head], now_ms);
        s_act_head = (s_act_head + 1) % ACTIVE_QUEUE_LEN;
        s_act_count--;
        // The next one (if any) counts from now: the user only sees it now
        if (s_act_count > 0) s_active[s_act_head].fired_ms = now_ms;
    }
    UNLOCK();
}

size_t reminders_peek_events(vm_reminder_event_t *out, size_t max)
{
    LOCK();
    size_t n = s_ev_count < max ? s_ev_count : max;
    for (size_t i = 0; i < n; i++) out[i] = s_events[(s_ev_head + i) % EVENT_QUEUE_LEN];
    UNLOCK();
    return n;
}

void reminders_commit_events(uint32_t last_seq)
{
    LOCK();
    while (s_ev_count > 0 && (int32_t)(s_events[s_ev_head].seq - last_seq) <= 0) {
        s_ev_head = (s_ev_head + 1) % EVENT_QUEUE_LEN;
        s_ev_count--;
    }
    UNLOCK();
}

const char *reminders_event_name(uint8_t type)
{
    switch (type) {
    case VM_REM_EVT_FIRED:  return "fired";
    case VM_REM_EVT_ACK:    return "acknowledged";
    case VM_REM_EVT_MISSED: return "missed";
    default:                return "unknown";
    }
}
