#include "hashboard.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "data.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net.h"
#include "settings.h"

#define SEND_MS 20000          // wie der frühere ESP32: alle 20 s
#define FETCH_MS (5 * 60000)   // Zusammenfassung alle 5 min
#define SUM_MAX 8192           // die Antwort hat etwa 1,5 KB

static const char *TAG = "hashboard";
static hb_data_t s_hb;
static SemaphoreHandle_t s_mtx;
static bool s_running;

void hb_lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
void hb_unlock(void) { xSemaphoreGive(s_mtx); }
const hb_data_t *hb_get(void) { return &s_hb; }
bool hb_configured(void) { return g_settings.hb_url[0] != 0; }
bool hb_has_key(void) { return strstr(g_settings.hb_url, "/deck/") != NULL; }

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

typedef struct { char *buf; int len; } resp_t;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    resp_t *r = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && r && r->buf && r->len + e->data_len < SUM_MAX) {
        memcpy(r->buf + r->len, e->data, e->data_len);
        r->len += e->data_len;
        r->buf[r->len] = 0;
    }
    return ESP_OK;
}

static void set_err(const char *s)
{
    hb_lock();
    if (strcmp(s_hb.err, s)) {
        strlcpy(s_hb.err, s, sizeof(s_hb.err));
        s_hb.ver++;
    }
    hb_unlock();
}

// Letzte echte Messung in das Format bringen, das die Datenbank erwartet (Hashrate in TH/s).
// Ist der Miner aus, gehen die Zählerstände mit, aber Hashrate und Leistung 0.
static char *payload(const miner_t *m, bool off)
{
    cJSON *j = cJSON_CreateObject();
    double th = off ? 0 : round(m->hashrate_gh) / 1000.0;
    double temp = off ? 0 : round(m->temp * 100) / 100.0, power = off ? 0 : round(m->power * 100) / 100.0;
    cJSON_AddNumberToObject(j, "hashrate", th);
    cJSON_AddNumberToObject(j, "expectedHashrate", round(m->expected_gh) / 1000.0);
    cJSON_AddNumberToObject(j, "coreTemp", temp);
    cJSON_AddNumberToObject(j, "temperature", temp);
    cJSON_AddNumberToObject(j, "power", power);
    cJSON_AddNumberToObject(j, "efficiency", th > 0 ? round(power / th * 100) / 100.0 : 0);
    cJSON_AddNumberToObject(j, "fanSpeed", off ? 0 : m->fan_pct);
    cJSON_AddNumberToObject(j, "fanRPM", off ? 0 : m->fan_rpm);
    cJSON_AddNumberToObject(j, "shares", m->shares_acc);
    cJSON_AddNumberToObject(j, "sharesRejected", m->shares_rej);
    cJSON_AddNumberToObject(j, "bestDiff", m->best_diff);
    cJSON_AddNumberToObject(j, "bestSessionDiff", m->session_diff);
    cJSON_AddNumberToObject(j, "uptime", m->uptime_s);
    char pool[56];
    strlcpy(pool, m->pool, sizeof(pool));
    char *colon = strrchr(pool, ':'); // ohne Port
    if (colon) *colon = 0;
    cJSON_AddStringToObject(j, "stratumURL", pool);
    cJSON_AddStringToObject(j, "stratumUser", m->user);
    cJSON_AddStringToObject(j, "wifiStatus", "Connected!");
    cJSON_AddStringToObject(j, "error", off ? "Bitaxe nicht erreichbar" : "");
    cJSON_AddNumberToObject(j, "timestamp", (double)(esp_timer_get_time() / 1000000)); // Laufzeit des Decks
    char *s = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    return s;
}

static hb_ev_t ev_kind(const char *k)
{
    static const struct { const char *k; hb_ev_t v; } M[] = {
        {"bitaxe_restart", HB_BITAXE_RESTART}, {"esp_restart", HB_DECK_RESTART},   {"outage", HB_OUTAGE},
        {"hashrate_lost", HB_HASH_LOST},       {"hashrate_back", HB_HASH_BACK},    {"session_best", HB_SESSION_BEST},
        {"alltime_best", HB_ALLTIME_BEST},     {"esp_error", HB_ERROR},
    };
    for (unsigned i = 0; k && i < sizeof(M) / sizeof(M[0]); i++)
        if (!strcmp(k, M[i].k)) return M[i].v;
    return HB_OTHER;
}

static double num(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static bool parse_summary(const char *txt)
{
    cJSON *j = cJSON_Parse(txt);
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(j, "h"), *it;
    if (!cJSON_IsArray(h)) { // „null“: noch nichts bereitgestellt
        cJSON_Delete(j);
        return false;
    }
    hb_lock();
    memset(s_hb.h, 0, sizeof(s_hb.h));
    int n = cJSON_GetArraySize(h), i = 0;
    cJSON_ArrayForEach(it, h) {
        int k = HB_HOURS - n + i++; // rechtsbündig, falls es einmal weniger sind
        if (k >= 0 && k < HB_HOURS && cJSON_IsNumber(it)) s_hb.h[k] = (float)it->valuedouble;
    }
    s_hb.ts = (int64_t)num(j, "ts");
    s_hb.avg = num(j, "avg");
    s_hb.cov = num(j, "cov");
    s_hb.kwh = num(j, "kwh");
    s_hb.shares = (uint32_t)num(j, "sa");
    s_hb.top_n = s_hb.ev_n = 0;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(j, "top")) {
        if (s_hb.top_n >= HB_TOP) break;
        s_hb.top[s_hb.top_n].diff = num(it, "d");
        s_hb.top[s_hb.top_n++].ts = (int64_t)num(it, "t");
    }
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(j, "ev")) {
        if (s_hb.ev_n >= HB_EVENTS) break;
        const cJSON *k = cJSON_GetObjectItemCaseSensitive(it, "k");
        int e = s_hb.ev_n++;
        s_hb.ev[e].kind = ev_kind(cJSON_IsString(k) ? k->valuestring : NULL);
        s_hb.ev[e].ts = (int64_t)num(it, "t");
        s_hb.ev[e].diff = num(it, "d");
        s_hb.ev[e].secs = (uint32_t)num(it, "s");
    }
    s_hb.ok = true;
    s_hb.ver++;
    hb_unlock();
    cJSON_Delete(j);
    return true;
}

// Eine Verbindung für alles: so fällt der teure TLS-Aufbau nicht alle 20 s an
static esp_http_client_handle_t s_cl;

static int request(const char *url, esp_http_client_method_t method, const char *body, resp_t *resp)
{
    if (!s_cl) {
        esp_http_client_config_t cfg = {
            .url = url,
            .event_handler = on_http,
            .timeout_ms = 10000,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .user_agent = "satoshi-deck/1.0",
            .keep_alive_enable = true,
            .buffer_size = 1024,
            .buffer_size_tx = 1024,
        };
        s_cl = esp_http_client_init(&cfg);
        if (!s_cl) return 0;
    }
    esp_http_client_set_url(s_cl, url);
    esp_http_client_set_method(s_cl, method);
    esp_http_client_set_user_data(s_cl, resp);
    esp_http_client_set_post_field(s_cl, body, body ? strlen(body) : 0);
    if (body) esp_http_client_set_header(s_cl, "Content-Type", "application/json");
    esp_err_t r = esp_http_client_perform(s_cl);
    int st = esp_http_client_get_status_code(s_cl);
    if (r != ESP_OK) { // Verbindung verworfen: beim nächsten Mal neu aufbauen
        esp_http_client_cleanup(s_cl);
        s_cl = NULL;
        return 0;
    }
    return st;
}

// Adresse der Datenbank (Link ohne „/deck/…“)
static void base_url(char *out, size_t len)
{
    strlcpy(out, g_settings.hb_url, len);
    char *p = strstr(out, "/deck/");
    if (p) *p = 0;
    for (size_t n = strlen(out); n && out[n - 1] == '/'; n--) out[n - 1] = 0;
}

static void hb_task(void *arg)
{
    int64_t next_send = 0, next_fetch = 0;
    static miner_t m;      // letzte echte Werte (die Oberfläche zeigt offline Demo-Werte – die nie übertragen)
    bool have = false;
    char cur[sizeof(g_settings.hb_url)] = "", url[sizeof(g_settings.hb_url) + 40];
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        if (!hb_configured() || net_state() != NET_CONNECTED || !net_time_valid()) continue;
        data_lock(); // Einstellungen werden unter dieser Sperre geändert
        if (strcmp(cur, g_settings.hb_url)) {
            strlcpy(cur, g_settings.hb_url, sizeof(cur));
            next_send = next_fetch = 0;
        }
        base_url(url, sizeof(url));
        const miner_t *src = &data_get()->miners[0];
        miner_mode_t mode = src->mode;
        if (mode == MINER_ONLINE && src->last_online) {
            m = *src;
            have = true;
        } else if (mode == MINER_DEMO) have = false; // kein Gerät eingetragen
        data_unlock();
        int64_t now = now_ms();

        if (have && now >= next_send) {
            next_send = now + SEND_MS;
            bool off = mode != MINER_ONLINE;
            char *body = payload(&m, off);
            strlcat(url, "/miner.json?print=silent", sizeof(url));
            int st = body ? request(url, HTTP_METHOD_PUT, body, NULL) : 0;
            free(body);
            if (st == 200 || st == 204) {
                hb_lock();
                s_hb.sent_ms = now_ms();
                s_hb.miner_off = off;
                hb_unlock();
                set_err("");
            } else {
                char e[40];
                if (st) snprintf(e, sizeof(e), "Datenbank: HTTP %d", st);
                else strlcpy(e, "Datenbank nicht erreichbar", sizeof(e));
                ESP_LOGW(TAG, "Übertragung: %s", e);
                set_err(e);
            }
        } else if (hb_has_key() && now >= next_fetch) {
            next_fetch = now + 60000; // bei Fehlern in einer Minute noch einmal
            resp_t r = {.buf = heap_caps_calloc(1, SUM_MAX, MALLOC_CAP_SPIRAM)};
            snprintf(url, sizeof(url), "%s.json", cur);
            if (r.buf && request(url, HTTP_METHOD_GET, NULL, &r) == 200 && parse_summary(r.buf)) next_fetch = now + FETCH_MS;
            free(r.buf);
        }
    }
}

void hb_start(void)
{
    if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
    if (s_running || !hb_configured()) return; // ohne Link kein Speicher für die Task
    s_running = xTaskCreatePinnedToCore(hb_task, "hashboard", 8192, NULL, 2, NULL, 0) == pdPASS;
}
