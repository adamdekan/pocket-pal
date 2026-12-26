/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_pet.c
 * @brief The pocket pet: feed it, wash it, cuddle it, and put it to bed at the child's bedtime.
 *
 * It gets hungry, muddy and bored with real time, but never ill, and it never
 * calls for the child: when the app is closed it is silent. At night it only
 * sleeps, whatever is asked, so that it is no reason to stay up.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kode.h"

#define FILE_PET   "sd/pal/pet.json"
#define HUNGRY_S   (3 * 3600)
#define MUDDY_S    (6 * 3600)
#define BORED_S    (2 * 3600)
#define NAP_MS     40000 /* a nap by day */
#define YAWN_MS    60000 /* at night it falls asleep by itself after this */

typedef enum { D_NONE, D_EAT, D_WASH, D_CUDDLE } doing_t;

static struct { int64_t fed, washed, cuddled; } s_t;
static doing_t     s_doing;
static uint32_t    s_since;  /* when it started that */
static bool        s_asleep, s_night, s_soon, s_loaded;
static uint32_t    s_slept_at, s_awake_at, s_shh;
static pal_voice_t s_voice;

/* Real time once the clock is set; until then it feels fine. */
static bool past(int64_t when, int64_t s)
{
    int64_t const now = kode_time_unix();
    return now >= 0 && when > 0 && now - when > s;
}

static bool hungry(void) { return past(s_t.fed, HUNGRY_S); }
static bool muddy(void) { return past(s_t.washed, MUDDY_S); }
static bool bored(void) { return past(s_t.cuddled, BORED_S); }

static void save(void)
{
    char text[112];
    if (kode_time_unix() >= 0) {
        (void)snprintf(text, sizeof(text), "{\"fed\":%lld,\"washed\":%lld,\"cuddled\":%lld}", (long long)s_t.fed,
                       (long long)s_t.washed, (long long)s_t.cuddled);
        if (!kode_file_write(FILE_PET, text)) {
            kode_print("pet: not saved: %s", kode_error());
        }
    }
}

/* A time from the file; one in the future, from a wrong clock, becomes now. */
static int64_t when(const cJSON *j, const char *key, int64_t now)
{
    cJSON const *const v = cJSON_GetObjectItem(j, key);
    return (cJSON_IsNumber(v) && v->valuedouble > 0 && v->valuedouble <= (double)now) ? (int64_t)v->valuedouble : now;
}

static void load(void)
{
    int64_t const now = kode_time_unix();
    if (!s_loaded && now >= 0) {
        cJSON *const j = kode_file_exists(FILE_PET) ? cJSON_Parse(kode_file_read(FILE_PET)) : NULL;
        s_t.fed     = when(j, "fed", now);
        s_t.washed  = when(j, "washed", now);
        s_t.cuddled = when(j, "cuddled", now);
        s_loaded    = true;
        cJSON_Delete(j);
        save();
    }
}

static void look_at_clock(void)
{
    bool const was = s_night;
    s_night        = link_night(&s_soon);
    if (was != s_night) {
        kode_print("pet: %s", s_night ? "it is bedtime" : "good morning");
        s_awake_at = kode_uptime_ms();
        if (!s_night) {
            s_asleep = false;
        }
    }
}

static const char *mood(void)
{
    return s_asleep ? "asleep" : (s_night || s_soon) ? "sleepy" : hungry() ? "hungry" : muddy() ? "muddy" : bored() ? "bored" : "happy";
}

static void sleep_now(void)
{
    s_asleep   = true;
    s_doing    = D_NONE;
    s_slept_at = kode_uptime_ms();
    kode_print("pet: asleep");
    if (s_voice == VOICE_IDLE || shell_agent_acting()) {
        fx_play(FX_LULLABY);
    }
    shell_redraw();
}

/* True when it did it; at night it does not. */
static bool care(doing_t d)
{
    static const fx_t        fx[]   = { FX_GIGGLE, FX_MUNCH, FX_SPLASH, FX_GIGGLE };
    static const char *const what[] = { "", "eats", "has a bath", "gets a cuddle" };
    int64_t const            now    = kode_time_unix();
    look_at_clock();
    if (s_night || s_asleep) {
        if (s_night && !s_asleep) {
            sleep_now();
        }
        s_shh = kode_uptime_ms() + 2500;
        kode_print("pet: shh");
        shell_redraw();
        return false;
    }
    s_doing = d;
    s_since = kode_uptime_ms();
    *((d == D_EAT) ? &s_t.fed : (d == D_WASH) ? &s_t.washed : &s_t.cuddled) = (now >= 0) ? now : 0;
    kode_print("pet: %s", what[d]);
    save();
    fx_play(fx[d]);
    (void)kode_haptic_play(KODE_HAPTIC_CLICK);
    shell_redraw();
    return true;
}

static const pal_action_t s_actions[] = {
    { "feed", "Give the pet Momo an apple.", "{}", "[]", true },
    { "wash", "Give the pet Momo a bath.", "{}", "[]", true },
    { "cuddle", "Cuddle or play with the pet Momo.", "{}", "[]", true },
    { "bed", "Put the pet Momo to bed.", "{}", "[]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    (void)args;
    if (0 == strcmp(name, "bed")) {
        sleep_now();
        strlcpy(out, "Momo is asleep in bed. Tell the child: Good night, Momo. Sleep tight.", cap);
        return true;
    }
    doing_t const d = (0 == strcmp(name, "feed")) ? D_EAT : (0 == strcmp(name, "wash")) ? D_WASH : D_CUDDLE;
    if (care(d)) {
        (void)snprintf(out, cap, "Done. Tell the child: %s", (d == D_EAT) ? "Yum yum! Momo loves apples." :
                       (d == D_WASH) ? "Splish splash! Now Momo is nice and clean." : "Aww, Momo loves cuddles.");
        return true;
    }
    strlcpy(out, s_night ? "It is bedtime. Tell the child: Shh, Momo is asleep now. Sleepy time for you too."
                         : "Momo is having a nap. Tell the child: Shh, Momo is having a little nap.", cap);
    return true;
}

static void state(cJSON *o)
{
    look_at_clock();
    cJSON_AddStringToObject(o, "name", "Momo");
    cJSON_AddStringToObject(o, "feels", mood());
}

static void open_pet(void)
{
    load();
    look_at_clock();
    s_awake_at = kode_uptime_ms();
    kode_print("pet: %s", mood());
}

static void close_pet(void)
{
    s_doing = D_NONE;
    voice_hush();
}

static void button(pal_btn_t b)
{
    if (b == BTN_RIGHT) {
        sleep_now();
    } else {
        (void)care((b == BTN_LEFT) ? D_EAT : (b == BTN_OK) ? D_CUDDLE : D_WASH);
    }
}

static void tap(int x, int y)
{
    button((y < 350) ? BTN_OK : (x < 150) ? BTN_LEFT : (x > 260) ? BTN_RIGHT : BTN_DOWN);
}

static void voice(pal_voice_t v, const char *m)
{
    (void)m;
    s_voice = v;
}

static bool tick(uint32_t now)
{
    static uint32_t last, clock;
    if (now - clock > 5000) {
        clock = now;
        load();
        look_at_clock();
    }
    if (s_doing != D_NONE && ms_since(now, s_since) > 3000) {
        s_doing = D_NONE;
    }
    if (s_asleep && !s_night && ms_since(now, s_slept_at) > NAP_MS) {
        s_asleep = false;
        kode_print("pet: awake");
    }
    if (s_night && !s_asleep && ms_since(now, s_awake_at) > YAWN_MS) {
        sleep_now();
    }
    if (now - last > 60) {
        last = now;
        return true;
    }
    return false;
}

#define FUR   0xFFB26BU
#define BELLY 0xFFE3C2U
#define DARK  0x3A2418U

static void face(float x, float y, float k, const char *m, uint32_t now, float chew)
{
    bool const asleep = 0 == strcmp(m, "asleep"), tired = 0 == strcmp(m, "sleepy");
    for (int i = -1; i <= 1; i += 2) {
        float const s = (float)i;
        float const ear[] = { x + s * 88 * k, y - 104 * k, x + s * 94 * k, y - 20 * k, x + s * 30 * k, y - 74 * k };
        float const in[]  = { x + s * 80 * k, y - 86 * k, x + s * 82 * k, y - 38 * k, x + s * 46 * k, y - 68 * k };
        gfx_poly(ear, 3, FUR);
        gfx_poly(in, 3, GFX_PINK);
    }
    gfx_ellipse(x, y, 100 * k, 86 * k, FUR);
    gfx_ellipse(x, y + 32 * k, 48 * k, 36 * k, BELLY);
    for (int i = -1; i <= 1; i += 2) {
        float const ex = x + (float)i * 42 * k, ey = y - 12 * k;
        if (asleep || (tired && (now / 400) % 6 == 0)) {
            gfx_curve(ex - 15 * k, ey, ex + 15 * k, ey, 9 * k, 7 * k, DARK);
        } else {
            gfx_ellipse(ex, ey, 14 * k, (tired ? 9 : 18) * k, DARK);
            gfx_ellipse(ex + 4 * k, ey - (tired ? 2 : 7) * k, 5 * k, (tired ? 3 : 5) * k, GFX_WHITE);
        }
        gfx_ellipse(x + (float)i * 72 * k, y + 18 * k, 13 * k, 9 * k, GFX_PINK);
    }
    gfx_ellipse(x, y + 14 * k, 10 * k, 7 * k, DARK);
    if (chew > 0) {
        gfx_ellipse(x, y + 38 * k, 15 * k, (4 + 9 * chew) * k, 0x8C2F48U);
    } else if (tired && (now / 1000) % 4 == 0) { /* a yawn */
        gfx_ellipse(x, y + 42 * k, 17 * k, 21 * k, 0x8C2F48U);
    } else if (0 == strcmp(m, "hungry") || 0 == strcmp(m, "bored")) {
        gfx_ellipse(x, y + 38 * k, 8 * k, 7 * k, 0x8C2F48U);
    } else {
        gfx_curve(x - 20 * k, y + 30 * k, x, y + 30 * k, 10 * k, 6 * k, DARK);
        gfx_curve(x, y + 30 * k, x + 20 * k, y + 30 * k, 10 * k, 6 * k, DARK);
    }
}

static void apple(float x, float y, float r)
{
    if (r > 3) {
        gfx_ellipse(x - r * 0.35f, y, r * 0.75f, r * 0.9f, GFX_CORAL);
        gfx_ellipse(x + r * 0.35f, y, r * 0.75f, r * 0.9f, GFX_CORAL);
        gfx_line(x, y - r * 0.7f, x + r * 0.15f, y - r * 1.25f, r * 0.16f, 0x7A4A2AU);
        gfx_ellipse(x + r * 0.5f, y - r * 1.1f, r * 0.35f, r * 0.18f, 0x6BCB77U);
    }
}

static void crescent(float x, float y, float r, gfx_color_t bg)
{
    gfx_ellipse(x, y, r, r, GFX_YELLOW);
    gfx_ellipse(x + r * 0.45f, y - r * 0.2f, r * 0.85f, r * 0.85f, bg);
}

static void icon(float cx, float cy) { face(cx, cy + 8, 0.42f, "happy", 1000, 0); }

static void draw(uint32_t now)
{
    float const       t = (float)ms_since(now, s_since) / 1000.0f, bob = (s_asleep ? 3 : 5) * sinf((float)now * (s_asleep ? 0.0015f : 0.003f));
    const char *const m = mood();
    float const       y = 196 + bob;

    if (s_night) {
        crescent(92, 92, 26, GFX_BLACK);
        gfx_star(322, 84, 10, GFX_YELLOW);
        gfx_star(352, 134, 7, GFX_YELLOW);
    }
    gfx_ellipse(205, y + 96, 74, 46, FUR); /* the body behind the blanket */
    face(205, y, 1, (s_doing == D_CUDDLE) ? "happy" : m, now, (s_doing == D_EAT) ? 0.5f + 0.5f * sinf(t * 18) : 0);
    if (muddy() && s_doing != D_WASH && !s_asleep) {
        gfx_ellipse(134, y + 44, 17, 11, 0x7A5230U);
        gfx_ellipse(270, y - 46, 13, 9, 0x7A5230U);
        gfx_ellipse(246, y + 66, 15, 9, 0x7A5230U);
    }
    if (s_asleep) {
        gfx_rrect(88, 262, 234, 74, 26, GFX_SKY);
        for (int i = 0; i < 5; i++) {
            gfx_star(118 + (float)i * 44, 300, 9, GFX_WHITE);
        }
        gfx_text(&gfx_font_title, 330, 96 - (int)bob, 60, "Z", GFX_LILAC);
        gfx_text(&gfx_font_body, 304, 132 - (int)bob, 60, "z", GFX_LILAC);
    }
    if (s_doing == D_EAT) {
        apple(205, y + 52, 32 * (1 - t / 2.4f));
    }
    for (int i = 0; s_doing == D_WASH && i < 16; i++) {
        float const u = fmodf(t * 0.6f + (float)i * 0.13f, 1);
        gfx_ellipse(100 + (float)((i * 53) % 210) + 8 * sinf(t * 3 + (float)i), y + 90 - 190 * u, 8 + (float)(i % 4) * 4, 8 + (float)(i % 4) * 4,
                    (i % 3) ? 0xBFE6FFU : GFX_WHITE);
    }
    for (int i = 0; s_doing == D_CUDDLE && i < 6; i++) {
        float const u = fmodf(t * 0.5f + (float)i * 0.17f, 1);
        gfx_heart(80 + (float)i * 50, y + 20 - 170 * u, 17 * (1 - u) + 4, GFX_CORAL);
    }
    if (0 == strcmp(m, "hungry") && s_doing == D_NONE) { /* it thinks of an apple */
        gfx_ellipse(304, 108, 5, 5, GFX_WHITE);
        gfx_ellipse(320, 92, 8, 8, GFX_WHITE);
        gfx_ellipse(346, 66, 26, 22, GFX_WHITE);
        apple(346, 68, 13);
    }
    if (s_voice != VOICE_IDLE && s_voice != VOICE_ERROR) {
        return;
    }
    if ((int32_t)(s_shh - now) > 0) {
        gfx_text(&gfx_font_title, 205, 372, 330, "Shh...", GFX_LILAC);
        return;
    }
    if (s_night && s_asleep) {
        gfx_text(&gfx_font_body, 205, 376, 330, "Good night, Momo", GFX_LILAC);
        return;
    }
    gfx_ellipse(112, 392, 38, 38, GFX_PANEL);
    gfx_ellipse(205, 400, 38, 38, GFX_PANEL);
    gfx_ellipse(298, 392, 38, 38, GFX_PANEL);
    apple(112, 396, 18);
    gfx_ellipse(196, 406, 13, 13, 0xBFE6FFU);
    gfx_ellipse(216, 398, 10, 10, GFX_WHITE);
    gfx_ellipse(208, 420, 6, 6, 0xBFE6FFU);
    crescent(294, 392, 19, GFX_PANEL);
}

const pal_app_t app_pet = {
    .id = "pet", .title = "Momo", .color = 0x6BCB77U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_pet, .close = &close_pet, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
