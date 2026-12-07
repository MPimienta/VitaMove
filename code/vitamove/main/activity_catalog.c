#include "activity_catalog.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "cJSON.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "nvs.h"
static const char *TAG = "VitaMove_ActCat";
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

#define NVS_NAMESPACE   "act_cat"
#define NVS_KEY_LIST    "list"          // the last accepted JSON, as received
#define JSON_MAX_LEN    3072

#define COLOR_DEFAULT   0x3FB950

static const char *const k_icon_names[VM_ICON_COUNT] = VM_ACTIVITY_ICON_NAMES;

// Built-in list: used until a caregiver sends one. "walk" is always kept.
static const vm_activity_def_t k_defaults[] = {
    { "walk",    "Caminar",            VM_ICON_WALK,    0x3FB950, 30, 120, 10 },
    { "stretch", "Estiramientos",      VM_ICON_STRETCH, 0x58A6FF, 10,  45,  0 },
    { "bike",    "Bicicleta estática", VM_ICON_BIKE,    0xFFA657, 20,  60,  0 },
};
#define N_DEFAULTS (sizeof(k_defaults) / sizeof(k_defaults[0]))

static vm_activity_def_t s_list[VM_ACTIVITY_MAX];
static size_t   s_count;
static uint32_t s_version = 1;

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------
static bool valid_id(const char *id)
{
    size_t n = strlen(id);
    if (n == 0 || n >= VM_ACTIVITY_ID_LEN) return false;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

// Copies a UTF-8 name, trimming spaces and never cutting a character in half
static bool copy_name(char *dst, const char *src)
{
    while (*src == ' ') src++;
    size_t n = strlen(src);
    while (n > 0 && src[n - 1] == ' ') n--;
    if (n == 0) return false;
    if (n >= VM_ACTIVITY_NAME_LEN) {
        n = VM_ACTIVITY_NAME_LEN - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;   // continuation byte
    }
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)src[i] < 0x20) return false;                 // control chars
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
    return true;
}

static uint8_t icon_from_name(const char *s)
{
    if (s) {
        for (int i = 0; i < VM_ICON_COUNT; i++) {
            if (strcmp(s, k_icon_names[i]) == 0) return (uint8_t)i;
        }
    }
    return VM_ICON_OTHER;
}

static uint32_t color_from_text(const char *s, uint32_t def)
{
    if (!s) return def;
    if (s[0] == '#') s++;
    if (strlen(s) != 6) return def;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    return (end && *end == '\0') ? (uint32_t)v : def;
}

static uint16_t clamp_num(const cJSON *item, const char *key, int def, int lo, int hi)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(item, key);
    if (!cJSON_IsNumber(v)) return (uint16_t)def;
    int n = v->valueint;
    if (n < lo) n = lo;
    if (n > hi) n = hi;
    return (uint16_t)n;
}

// Parses the JSON into out[]. Returns the number of valid items, -1 if not an array.
static int parse_list(const char *json, vm_activity_def_t *out, size_t max)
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
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "id");
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (!cJSON_IsString(id) || !cJSON_IsString(name) || !valid_id(id->valuestring)) continue;

        vm_activity_def_t d = {0};
        strcpy(d.id, id->valuestring);
        if (!copy_name(d.name, name->valuestring)) continue;

        bool dup = false;
        for (size_t k = 0; k < n; k++) dup |= (strcmp(out[k].id, d.id) == 0);
        if (dup) continue;

        const cJSON *icon = cJSON_GetObjectItemCaseSensitive(item, "icon");
        const cJSON *color = cJSON_GetObjectItemCaseSensitive(item, "color");
        d.icon  = icon_from_name(cJSON_IsString(icon) ? icon->valuestring : NULL);
        d.color = color_from_text(cJSON_IsString(color) ? color->valuestring : NULL, COLOR_DEFAULT);
        d.goal_min       = clamp_num(item, "goal_min", 0, 0, 600);
        d.max_min        = clamp_num(item, "max_min", VM_ACTIVITY_DEFAULT_MAX_MIN, 0, 720);
        if (d.max_min == 0) d.max_min = VM_ACTIVITY_DEFAULT_MAX_MIN;
        d.idle_check_min = clamp_num(item, "idle_check_min", 0, 0, 120);
        out[n++] = d;
    }
    cJSON_Delete(root);
    return (int)n;
}

// Applies a parsed list (or the defaults when n == 0), keeping "walk" present
static void apply(const vm_activity_def_t *src, size_t n)
{
    vm_activity_def_t tmp[VM_ACTIVITY_MAX];
    size_t count = 0;

    if (n == 0) {
        for (size_t i = 0; i < N_DEFAULTS && count < VM_ACTIVITY_MAX; i++) tmp[count++] = k_defaults[i];
    } else {
        bool has_walk = false;
        for (size_t i = 0; i < n; i++) has_walk |= (strcmp(src[i].id, "walk") == 0);
        if (!has_walk) tmp[count++] = k_defaults[0];
        for (size_t i = 0; i < n && count < VM_ACTIVITY_MAX; i++) tmp[count++] = src[i];
    }

    LOCK();
    memcpy(s_list, tmp, count * sizeof(tmp[0]));
    s_count = count;
    s_version++;
    UNLOCK();
}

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
    if (nvs_get_str(h, NVS_KEY_LIST, NULL, &len) == ESP_OK && len > 1 && len <= JSON_MAX_LEN + 1) {
        buf = malloc(len);
        if (buf && nvs_get_str(h, NVS_KEY_LIST, buf, &len) != ESP_OK) { free(buf); buf = NULL; }
    }
    nvs_close(h);
    return buf;
}

static void nvs_save_json(const char *json)     // NULL = erase
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err = json ? nvs_set_str(h, NVS_KEY_LIST, json) : nvs_erase_key(h, NVS_KEY_LIST);
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) nvs_commit(h);
    else LOGW("No se pudo guardar la lista de actividades (%s).", esp_err_to_name(err));
    nvs_close(h);
}
#else
static char *nvs_load_json(void) { return NULL; }
static void nvs_save_json(const char *json) { (void)json; }
#endif

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void activity_catalog_init(void)
{
    vm_activity_def_t parsed[VM_ACTIVITY_MAX];
    int n = 0;
    char *json = nvs_load_json();
    if (json) {
        n = parse_list(json, parsed, VM_ACTIVITY_MAX);
        free(json);
    }
    apply(n > 0 ? parsed : NULL, n > 0 ? (size_t)n : 0);
    LOGI("%u actividades (%s).", (unsigned)s_count, n > 0 ? "lista guardada" : "lista por defecto");
}

size_t activity_catalog_get(vm_activity_def_t *out, size_t max)
{
    LOCK();
    size_t n = s_count < max ? s_count : max;
    memcpy(out, s_list, n * sizeof(s_list[0]));
    UNLOCK();
    return n;
}

uint32_t activity_catalog_version(void)
{
    LOCK();
    uint32_t v = s_version;
    UNLOCK();
    return v;
}

int activity_catalog_set_json(const char *json)
{
    if (!json || strlen(json) > JSON_MAX_LEN) return -1;
    vm_activity_def_t parsed[VM_ACTIVITY_MAX];
    int n = parse_list(json, parsed, VM_ACTIVITY_MAX);
    if (n < 0) {
        LOGW("Lista de actividades recibida no válida (no es un array JSON).");
        return -1;
    }
    nvs_save_json(n > 0 ? json : NULL);
    apply(parsed, (size_t)n);
    LOGI("Lista de actividades actualizada: %d válidas, %u en el reloj.", n, (unsigned)s_count);
    return n;
}

void activity_catalog_reset_defaults(void)
{
    nvs_save_json(NULL);
    apply(NULL, 0);
}
