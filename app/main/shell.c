/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file shell.c
 * @brief The top level: the tiles, the mini app on the glass, and the agent's hands.
 */
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "kode.h"

#define FRAME_MS   40
#define ERROR_MS   4000  /* how long a failure stays on the glass */
#define DARK_MS    60000 /* the glass sleeps after this long untouched */
#define QUIET_MS   25000 /* or this, while a story plays */
#define TILE       150
#define TILE_X(i)  (((i) & 1) ? 215 : 45)
#define TILE_Y(i)  (((i) & 2) ? 256 : 92)
#define PAGE       4     /* tiles on a page */
#define SWIPE      60    /* px a finger slides to turn the page */

static const pal_app_t *const s_apps[] = { &app_buddy, &app_music, &app_routine, &app_story, &app_pet, &app_silly, &app_wand, &app_phone, &app_robot, &app_order,
                                          &app_egg, &app_fish, &app_cake, &app_marble, &app_band };
#define N_APPS (sizeof(s_apps) / sizeof(s_apps[0]))

typedef enum { EV_BTN, EV_BACK, EV_TAP, EV_LIFT, EV_VOICE, EV_SOUND, EV_ACT, EV_MANIFEST } ev_kind_t;

typedef struct {
    ev_kind_t kind;
    int       a, b;
    char      text[PAL_TEXT];
    char      mood[16];
} ev_t;

static char s_open_schema[400]; /* the names of all the apps; made at the start */

static const pal_action_t s_own[] = {
    { "open", "Show a mini app on the screen, or 'home' for the tiles.",
      s_open_schema, "[\"app\"]", false },
    { "volume", "Set how loud everything is.",
      "{\"level\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}}", "[\"level\"]", false },
};

static QueueHandle_t     s_q;
static SemaphoreHandle_t s_answered;
static const pal_app_t  *s_app;       /* NULL: the tiles */
static int               s_sel;
static bool              s_dirty = true, s_acting;
static pal_voice_t       s_voice;
static char              s_say[PAL_TEXT];
static uint32_t          s_error_at, s_used_at;
static bool              s_dark;
static int               s_tap_x = -1, s_tap_y; /* where a finger landed on the tiles */
static atomic_bool       s_stay;

static struct { /* what shell_act() asks for, one at a time: only the voice task calls it */
    const char  *tool;
    const cJSON *args;
    char        *out;
    size_t       cap;
    bool         ok;
    char        *json;
} s_req;

/* ---- Posts, from any task ---- */

static void post(ev_kind_t k, int a, int b)
{
    ev_t const e = { .kind = k, .a = a, .b = b };
    (void)xQueueSend(s_q, &e, pdMS_TO_TICKS(100));
}

void shell_post_ok(void) { post(EV_BTN, BTN_OK, 0); }
void shell_post_sound_end(snd_kind_t k, bool ok) { post(EV_SOUND, ok, (int)k); }

void shell_post_voice(pal_voice_t v, const char *text, const char *mood)
{
    ev_t e = { .kind = EV_VOICE, .a = (int)v };
    strlcpy(e.text, (NULL != text) ? text : "", sizeof(e.text));
    strlcpy(e.mood, (NULL != mood) ? mood : "", sizeof(e.mood));
    (void)xQueueSend(s_q, &e, portMAX_DELAY);
}

bool shell_act(const char *tool, const cJSON *args, char *out, size_t cap)
{
    s_req.tool = tool;
    s_req.args = args;
    s_req.out  = out;
    s_req.cap  = cap;
    ev_t const e = { .kind = EV_ACT };
    (void)xQueueSend(s_q, &e, portMAX_DELAY);
    xSemaphoreTake(s_answered, portMAX_DELAY);
    return s_req.ok;
}

char *shell_manifest(void)
{
    ev_t const e = { .kind = EV_MANIFEST };
    (void)xQueueSend(s_q, &e, portMAX_DELAY);
    xSemaphoreTake(s_answered, portMAX_DELAY);
    return s_req.json;
}

static void on_button(const kode_event_t *e)
{
    static const char *const names[] = { "up", "down", "left", "right" };
    if (0 == strcmp(e->source, "bottom")) {
        post(EV_BACK, 0, 0);
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (0 == strcmp(e->source, names[i])) {
            post(EV_BTN, i, 0);
        }
    }
}

static void on_touch(const kode_event_t *e) { post(EV_TAP, e->x, e->y); }
static void on_lift(const kode_event_t *e) { post(EV_LIFT, e->x, e->y); }
void        shell_stay_awake(void) { atomic_store(&s_stay, true); }

/* ---- UI task ---- */

void shell_redraw(void) { s_dirty = true; }
bool shell_agent_acting(void) { return s_acting; }

static void go(const pal_app_t *app)
{
    if (app != s_app) {
        if (NULL != s_app && NULL != s_app->close) {
            s_app->close();
        }
        s_app = app;
        if (NULL != app && NULL != app->open) {
            app->open();
        }
        kode_print("shell: on %s", (NULL != app) ? app->id : "home");
    }
    s_dirty = true;
}

static const pal_app_t *find(const char *id, size_t n)
{
    for (size_t i = 0; i < N_APPS; i++) {
        if (strlen(s_apps[i]->id) == n && 0 == strncmp(s_apps[i]->id, id, n)) {
            return s_apps[i];
        }
    }
    return NULL;
}

static bool own_act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "volume")) {
        cJSON const *const v = cJSON_GetObjectItem(args, "level");
        if (!cJSON_IsNumber(v)) {
            strlcpy(out, "level is missing", cap);
            return false;
        }
        (void)snprintf(out, cap, "The volume is %d.", audio_set_volume(v->valueint));
        return true;
    }
    cJSON const *const a = cJSON_GetObjectItem(args, "app");
    if (0 != strcmp(name, "open") || !cJSON_IsString(a)) {
        strlcpy(out, "no such action", cap);
        return false;
    }
    pal_app_t const *const app = find(a->valuestring, strlen(a->valuestring));
    if (NULL == app && 0 != strcmp(a->valuestring, "home")) {
        strlcpy(out, "no such app", cap);
        return false;
    }
    go(app);
    (void)snprintf(out, cap, "%s is on the screen.", (NULL != app) ? app->title : "The home screen");
    return true;
}

/* Only an action of the table runs, whatever name comes back from the network. */
static const pal_action_t *known(const pal_action_t *t, size_t n, const char *name)
{
    for (size_t i = 0; i < n; i++) {
        if (0 == strcmp(t[i].name, name)) {
            return &t[i];
        }
    }
    return NULL;
}

static bool act(const char *tool, const cJSON *args, char *out, size_t cap)
{
    char const *const sep = strchr(tool, '_');
    if (NULL != sep) {
        size_t const           n   = (size_t)(sep - tool);
        pal_app_t const *const app = find(tool, n);
        if (n == 4 && 0 == strncmp(tool, "home", 4) && NULL != known(s_own, 2, sep + 1)) {
            return own_act(sep + 1, args, out, cap);
        }
        pal_action_t const *const a = (NULL != app) ? known(app->actions, app->n_actions, sep + 1) : NULL;
        if (NULL != a) {
            if (a->shows) {
                go(app);
            }
            return app->act(sep + 1, args, out, cap);
        }
    }
    strlcpy(out, "no such action", cap);
    return false;
}

static void add_actions(cJSON *list, const char *id, const pal_action_t *t, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char         name[48];
        cJSON *const o = cJSON_CreateObject();
        (void)snprintf(name, sizeof(name), "%s_%s", id, t[i].name);
        cJSON_AddStringToObject(o, "name", name);
        cJSON_AddStringToObject(o, "about", t[i].about);
        cJSON_AddRawToObject(o, "properties", t[i].schema);
        cJSON_AddRawToObject(o, "required", t[i].needs);
        cJSON_AddItemToArray(list, o);
    }
}

static char *manifest(void)
{
    cJSON *const root  = cJSON_CreateObject();
    cJSON *const acts  = cJSON_AddArrayToObject(root, "actions");
    cJSON *const state = cJSON_AddObjectToObject(root, "state");
    add_actions(acts, "home", s_own, sizeof(s_own) / sizeof(s_own[0]));
    cJSON_AddStringToObject(state, "on_screen", (NULL != s_app) ? s_app->id : "home");
    cJSON_AddNumberToObject(state, "volume", audio_volume());
    for (size_t i = 0; i < N_APPS; i++) {
        add_actions(acts, s_apps[i]->id, s_apps[i]->actions, s_apps[i]->n_actions);
        cJSON *const o = cJSON_AddObjectToObject(state, s_apps[i]->id);
        if (NULL != s_apps[i]->state) {
            s_apps[i]->state(o);
        }
    }
    char *const text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return text;
}

static void draw_home(void)
{
    gfx_text(&gfx_font_title, GFX_W / 2, 36, 230, "Hello!", GFX_WHITE);
    int const page = s_sel / PAGE;
    for (int i = page * PAGE; i < (page + 1) * PAGE && i < (int)N_APPS; i++) {
        int const x = TILE_X(i), y = TILE_Y(i);
        if (i == s_sel) {
            gfx_rrect((float)x - 6, (float)y - 6, TILE + 12, TILE + 12, 40, GFX_WHITE);
            gfx_rrect((float)x - 2, (float)y - 2, TILE + 4, TILE + 4, 36, GFX_BLACK);
        }
        gfx_rrect((float)x, (float)y, TILE, TILE, 34, s_apps[i]->color);
        s_apps[i]->icon((float)x + TILE / 2, (float)y + 60);
        gfx_text(&gfx_font_body, x + TILE / 2, y + 110, TILE - 12, s_apps[i]->title, 0x10141EU);
    }
    for (int p = 0; p < (int)((N_APPS + PAGE - 1) / PAGE); p++) {
        gfx_ellipse(390, 240 + (float)p * 22, 6, 6, (p == page) ? GFX_WHITE : GFX_GREY);
    }
    if (s_voice == VOICE_IDLE) {
        gfx_ellipse(118, 441, 10, 10, GFX_SKY);
        gfx_text(&gfx_font_body, 215, 425, 220, "Hold to talk", GFX_GREY);
    }
}

static void draw_voice(uint32_t now)
{
    static const char *const   label[] = { "", "Listening", "Thinking", "", "" };
    static const gfx_color_t   col[]   = { 0, GFX_CORAL, GFX_YELLOW, GFX_MINT, GFX_CORAL };
    if (s_voice == VOICE_IDLE || (s_voice == VOICE_SPEAK && (s_app == &app_buddy || s_say[0] == '\0'))) {
        return;
    }
    if (s_voice == VOICE_SPEAK || s_voice == VOICE_ERROR) {
        gfx_rrect(40, 364, 330, 106, 30, GFX_PANEL);
        (void)gfx_wrap(&gfx_font_small, GFX_W / 2, 374, 290, 3, s_say, GFX_WHITE);
        return;
    }
    gfx_rrect(95, 404, 220, 52, 26, GFX_PANEL);
    float const beat = (float)((now / FRAME_MS) % 20);
    gfx_ellipse(127, 430, 7 + ((beat > 10) ? 20 - beat : beat) * 0.4f, 7 + ((beat > 10) ? 20 - beat : beat) * 0.4f, col[s_voice]);
    gfx_text(&gfx_font_body, 217, 412, 150, label[s_voice], GFX_WHITE);
}

static void on_voice(const ev_t *e, uint32_t now)
{
    static const kode_color_t led[] = { 0x000000, 0xFF0000, 0xFF9000, 0x00FF40, 0x000000 };
    s_voice = (pal_voice_t)e->a;
    strlcpy(s_say, e->text, sizeof(s_say));
    s_error_at = now;
    (void)kode_led_set_color(led[s_voice]); /* red means the microphone is open */
    if (s_voice == VOICE_SPEAK) {
        kode_print("shell: says [%s] %.120s", e->mood, e->text);
    } else if (s_voice == VOICE_ERROR) {
        kode_print("shell: error %s", e->text);
    }
    if (NULL != s_app && NULL != s_app->voice) {
        s_app->voice(s_voice, e->mood);
    }
    s_dirty = true;
}

static void on_home_button(int b)
{
    if (b == BTN_OK) {
        go(s_apps[s_sel]);
    } else if (b == BTN_UP || b == BTN_DOWN) {
        s_sel = (s_sel + ((b == BTN_DOWN) ? 2 : (int)N_APPS - 2)) % (int)N_APPS;
    } else {
        s_sel = (s_sel + ((b == BTN_RIGHT) ? 1 : (int)N_APPS - 1)) % (int)N_APPS;
    }
    s_dirty = true;
}

/* A finger that stayed opens the tile under it; one that slid turns the page. */
static void on_home_lift(int x, int y)
{
    int const n = (int)N_APPS, page = s_sel / PAGE, dx = x - s_tap_x, dy = y - s_tap_y;
    if (abs(dx) > SWIPE || abs(dy) > SWIPE) {
        bool const next = (abs(dx) > abs(dy)) ? dx < 0 : dy < 0;
        int const  last = (n - 1) / PAGE;
        s_sel           = PAGE * (next ? ((page < last) ? page + 1 : 0) : ((page > 0) ? page - 1 : last));
        s_dirty         = true;
        return;
    }
    for (int i = page * PAGE; i < (page + 1) * PAGE && i < n; i++) {
        if (s_tap_x >= TILE_X(i) && s_tap_x < TILE_X(i) + TILE && s_tap_y >= TILE_Y(i) && s_tap_y < TILE_Y(i) + TILE) {
            s_sel = i;
            go(s_apps[i]);
            return;
        }
    }
}

/* The glass sleeps by itself, so that a story is only heard, and the battery lasts. */
static void dark(bool on)
{
    if (on != s_dark && kode_display_sleep(on)) {
        s_dark  = on;
        s_dirty = true;
        kode_print("shell: display %s", on ? "off" : "on");
    }
}

static void handle(const ev_t *e, uint32_t now)
{
    if (e->kind != EV_SOUND && e->kind != EV_MANIFEST) {
        bool const was = s_dark;
        s_used_at      = now;
        dark(false);
        if (was && (e->kind == EV_BTN || e->kind == EV_TAP || e->kind == EV_BACK)) {
            return; /* it only woke the glass */
        }
    }
    switch (e->kind) {
    case EV_BTN:
        if (NULL == s_app) {
            on_home_button(e->a);
        } else if (NULL != s_app->button) {
            s_app->button((pal_btn_t)e->a);
        }
        break;
    case EV_BACK:
        go(NULL);
        break;
    case EV_TAP:
        if (NULL != s_app) {
            if (NULL != s_app->tap) {
                s_app->tap(e->a, e->b);
            }
            break;
        }
        s_tap_x = e->a;
        s_tap_y = e->b;
        break;
    case EV_LIFT:
        if (NULL != s_app) {
            if (NULL != s_app->lift) {
                s_app->lift();
            }
        } else if (s_tap_x >= 0) {
            on_home_lift(e->a, e->b);
        }
        s_tap_x = -1;
        break;
    case EV_VOICE:
        on_voice(e, now);
        break;
    case EV_SOUND: /* the program belongs to the music or the story, on the glass or not */
        ((e->b == (int)SND_MP3) ? &app_music : &app_story)->sound_end(e->a != 0);
        break;
    case EV_ACT:
        s_acting = true;
        s_req.ok = act(s_req.tool, s_req.args, s_req.out, s_req.cap);
        s_acting = false;
        s_dirty  = true;
        xSemaphoreGive(s_answered);
        break;
    case EV_MANIFEST:
        s_req.json = manifest();
        xSemaphoreGive(s_answered);
        break;
    default:
        break;
    }
}

void shell_run(void)
{
    static ev_t e;
    s_q        = xQueueCreate(12, sizeof(ev_t));
    s_answered = xSemaphoreCreateBinary();
    if (!gfx_init()) {
        kode_print("shell: no screen: %s", kode_error());
    }
    gfx_clear(GFX_BLACK);
    gfx_text(&gfx_font_title, GFX_W / 2, 220, 300, "Good to see you!", GFX_YELLOW);
    gfx_show();
    size_t at = strlcpy(s_open_schema, "{\"app\":{\"type\":\"string\",\"enum\":[", sizeof(s_open_schema));
    for (size_t i = 0; i < N_APPS; i++) {
        at += (size_t)snprintf(s_open_schema + at, sizeof(s_open_schema) - at, "\"%s\",", s_apps[i]->id);
    }
    (void)strlcat(s_open_schema, "\"home\"]}}", sizeof(s_open_schema));
    link_init();
    audio_init();
    motion_init();
    band_init();
    for (size_t i = 0; i < N_APPS; i++) {
        if (NULL != s_apps[i]->init) {
            s_apps[i]->init();
        }
    }
    static const char *const presses[] = { KODE_EVENT_BUTTON_UP_PRESSED, KODE_EVENT_BUTTON_DOWN_PRESSED,
                                           KODE_EVENT_BUTTON_LEFT_PRESSED, KODE_EVENT_BUTTON_RIGHT_PRESSED,
                                           KODE_EVENT_BUTTON_BOTTOM_RELEASED }; /* Back acts on release: a hold is kodeOS's */
    for (size_t i = 0; i < sizeof(presses) / sizeof(presses[0]); i++) {
        (void)kode_event_add_listener(presses[i], &on_button);
    }
    (void)kode_event_add_listener(KODE_EVENT_TOUCH_PRESSED, &on_touch);
    (void)kode_event_add_listener(KODE_EVENT_TOUCH_RELEASED, &on_lift);
    voice_init();
    kode_print("shell: ready");

    for (;;) {
        TickType_t wait = pdMS_TO_TICKS(FRAME_MS);
        while (pdTRUE == xQueueReceive(s_q, &e, wait)) {
            handle(&e, kode_uptime_ms());
            wait = 0;
        }
        uint32_t const now = kode_uptime_ms();
        if (s_voice == VOICE_ERROR && ms_since(now, s_error_at) > ERROR_MS) {
            s_voice = VOICE_IDLE;
            s_dirty = true;
            if (NULL != s_app && NULL != s_app->voice) {
                s_app->voice(VOICE_IDLE, "");
            }
        }
        if (NULL != s_app && NULL != s_app->tick && s_app->tick(now)) {
            s_dirty = true;
        }
        if (s_voice == VOICE_LISTEN || s_voice == VOICE_THINK) {
            s_dirty = true; /* the beating dot */
        }
        if (atomic_exchange(&s_stay, false)) {
            s_used_at = now;
        }
        uint32_t const idle = ms_since(now, s_used_at);
        if (s_voice == VOICE_IDLE
            && idle > ((audio_playing() && NULL != s_app && s_app->quiet) ? QUIET_MS : DARK_MS)) {
            dark(true);
        }
        if (s_dirty && !s_dark) {
            s_dirty = false;
            gfx_clear(GFX_BLACK);
            if (NULL != s_app) {
                s_app->draw(now);
            } else {
                draw_home();
            }
            draw_voice(now);
            gfx_show();
            if (NULL != s_app && NULL != s_app->photo) {
                s_app->photo(gfx_canvas());
            }
        }
    }
}
