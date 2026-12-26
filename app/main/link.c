/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file link.c
 * @brief HTTPS to the gateway: its address, token and CA come from the card.
 *
 * Only the gateway's own CA is trusted, and plain http:// is refused. The
 * token is a device token the gateway can revoke, never a provider's key.
 */
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "kode.h"

#define ANSWER_MAX 32768 /* largest JSON answer */
#define CLOCK_MS   15000 /* how long a join may take to set the clock */

static char        s_url[128];
static char        s_auth[160];
static char       *s_ca;
static int         s_max_volume = 80;
static atomic_bool s_config;
static const char *s_error = "";
static int         s_bedtime = 20 * 60, s_wake = 6 * 60 + 30; /* minutes since midnight */

const char *link_error(void) { return s_error; }
int link_max_volume(void) { return s_max_volume; }

static bool fail(const char *why)
{
    s_error = why;
    kode_print("link: %s", why);
    return false;
}

/* "20:00" as minutes since midnight. */
static void clock_of(const cJSON *j, int *out)
{
    int h = 0, m = 0;
    if (cJSON_IsString(j) && 2 == sscanf(j->valuestring, "%d:%d", &h, &m) && h >= 0 && h < 24 && m >= 0 && m < 60) {
        *out = h * 60 + m;
    }
}

bool link_local_time(int *now_min)
{
    time_t const t = (time_t)kode_time_unix();
    struct tm    tm;
    if (t < 0 || NULL == localtime_r(&t, &tm)) {
        return false;
    }
    *now_min = tm.tm_hour * 60 + tm.tm_min;
    return true;
}

bool link_night(bool *soon)
{
    int now = 0;
    *soon   = false;
    if (!link_local_time(&now)) {
        return false;
    }
    int const day = 24 * 60, since = (now - s_bedtime + day) % day;
    *soon = since >= day - 30;
    return since < (s_wake - s_bedtime + day) % day;
}

static bool load_config(void)
{
    cJSON *const j     = cJSON_Parse(kode_file_read("sd/pal/config.json"));
    cJSON *const url   = cJSON_GetObjectItem(j, "url");
    cJSON *const token = cJSON_GetObjectItem(j, "token");
    cJSON *const max   = cJSON_GetObjectItem(j, "max_volume");
    bool         ok    = cJSON_IsString(url) && cJSON_IsString(token);

    if (cJSON_IsNumber(max) && max->valueint >= 0 && max->valueint <= 100) {
        s_max_volume = max->valueint;
    }
    cJSON *const zone = cJSON_GetObjectItem(j, "zone");
    clock_of(cJSON_GetObjectItem(j, "bedtime"), &s_bedtime);
    clock_of(cJSON_GetObjectItem(j, "wake"), &s_wake);
    if (cJSON_IsString(zone) && zone->valuestring[0] != '\0') {
        (void)setenv("TZ", zone->valuestring, 1); /* in this app only; kodeOS keeps its own */
        tzset();
    }
    if (ok) {
        ok = 0 == strncmp(url->valuestring, "https://", 8) && strlen(url->valuestring) < sizeof(s_url)
             && strlen(token->valuestring) < sizeof(s_auth) - 8;
    }
    if (ok) {
        strcpy(s_url, url->valuestring);
        (void)snprintf(s_auth, sizeof(s_auth), "Bearer %s", token->valuestring);
        s_ca = strdup(kode_file_read("sd/pal/ca.pem"));
        ok   = NULL != s_ca && NULL != strstr(s_ca, "BEGIN CERTIFICATE");
    }
    cJSON_Delete(j);
    return ok;
}

bool link_ready(void)
{
    if (!atomic_load(&s_config)) {
        return fail("Set-up files are missing on the card");
    }
    if (!kode_wifi_is_connected() && !kode_wifi_connect(NULL, NULL)) {
        return fail("No Wi-Fi");
    }
    for (int t = 0; kode_time_unix() < 0; t += 200) { /* certificates need the date */
        if (t >= CLOCK_MS) {
            return fail("The clock is not set yet");
        }
        kode_delay(200);
    }
    return true;
}

static void join(void *arg)
{
    (void)arg;
    if (atomic_load(&s_config)) {
        kode_print("link: wifi %s", kode_wifi_connect(NULL, NULL) ? "up" : kode_error());
    }
    vTaskDelete(NULL);
}

void link_init(void)
{
    atomic_store(&s_config, load_config());
    kode_print("link: config %s", atomic_load(&s_config) ? "ok" : "missing or bad");
    (void)xTaskCreate(&join, "pal_join", 6144, NULL, 2, NULL);
}

static esp_http_client_handle_t request(const char *path, esp_http_client_method_t m, int timeout_ms)
{
    char                           url[256];
    esp_http_client_config_t const cfg = {
        .url = url, .cert_pem = s_ca, .method = m, .timeout_ms = timeout_ms,
        .buffer_size = 4096, .buffer_size_tx = 1024, .disable_auto_redirect = true,
    };
    esp_http_client_handle_t h = NULL;

    if (path[0] == '/' && snprintf(url, sizeof(url), "%s%s", s_url, path) < (int)sizeof(url)) {
        h = esp_http_client_init(&cfg);
    }
    if (NULL != h) {
        (void)esp_http_client_set_header(h, "Authorization", s_auth);
    }
    return h;
}

static bool write_all(esp_http_client_handle_t h, const char *p, size_t n)
{
    while (n > 0) {
        int const w = esp_http_client_write(h, p, (n > 8192) ? 8192 : (int)n);
        if (w <= 0) {
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

static bool status_ok(int st)
{
    if (st == 200) {
        return true;
    }
    return fail((st == 401) ? "The gateway refused this device" : (st == 429) ? "Too many questions, wait a little"
                                                                             : "The gateway had a problem");
}

cJSON *link_post(const char *path, const char *type, const void *a, size_t an, const void *b, size_t bn)
{
    cJSON *j = NULL;

    if (!link_ready()) {
        return NULL;
    }
    esp_http_client_handle_t const h = request(path, HTTP_METHOD_POST, 90000);
    char *const                    buf = malloc(ANSWER_MAX);
    if (NULL != h && NULL != buf) {
        (void)esp_http_client_set_header(h, "Content-Type", type);
        if (ESP_OK == esp_http_client_open(h, (int)(an + bn)) && write_all(h, a, an) && write_all(h, b, bn)
            && esp_http_client_fetch_headers(h) >= 0) {
            int const n = esp_http_client_read_response(h, buf, ANSWER_MAX - 1);
            if (status_ok(esp_http_client_get_status_code(h))) {
                j = (n > 0) ? cJSON_ParseWithLength(buf, (size_t)n) : NULL;
                if (NULL == j) {
                    (void)fail("The gateway's answer was cut");
                }
            }
        } else {
            (void)fail("Cannot reach the gateway");
        }
    }
    if (NULL != h) {
        (void)esp_http_client_cleanup(h);
    }
    free(buf);
    return j;
}

void *link_open(const char *path, uint32_t from)
{
    char p[128];

    if (!link_ready()) {
        return NULL;
    }
    (void)snprintf(p, sizeof(p), "%s?from=%lu", path, (unsigned long)from);
    esp_http_client_handle_t h = request(p, HTTP_METHOD_GET, 10000);
    if (NULL != h) {
        if (ESP_OK != esp_http_client_open(h, 0) || esp_http_client_fetch_headers(h) < 0) {
            (void)fail("Cannot reach the gateway");
        } else if (status_ok(esp_http_client_get_status_code(h))) {
            /* short from here on, so that a stop is heard while a story is still being written */
            (void)esp_http_client_set_timeout_ms(h, 300);
            return h;
        }
        (void)esp_http_client_cleanup(h);
    }
    return NULL;
}

int link_read(void *h, void *buf, int cap)
{
    int const n = esp_http_client_read(h, buf, cap);
    if (n > 0) {
        return n;
    }
    if (n == -ESP_ERR_HTTP_EAGAIN) {
        return -2;
    }
    return (n == 0 && esp_http_client_is_complete_data_received(h)) ? 0 : -1;
}

void link_close(void *h)
{
    if (NULL != h) {
        (void)esp_http_client_cleanup(h);
    }
}
