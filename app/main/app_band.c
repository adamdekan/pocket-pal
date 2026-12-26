/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_band.c
 * @brief Pocket band: every button is an instrument, and the band plays the child's tune back.
 *
 * The bell and the trumpet step through a nursery tune, so that any presses
 * make music.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define N_TUNE 40
#define GAP_MS 1200U /* no longer pause than this in a tune */
#define NEW_MS 7000U /* after this long the next press starts a new tune */
#define DARK   0x2A2140U
#define X      205.0f
#define Y      226.0f

typedef struct {
    uint8_t  what, midi;
    uint16_t gap; /* since the one before */
} beat_t;

static const char *const s_names[BAND_COUNT] = { "bell", "drum", "shaker", "trumpet" };
static const uint8_t     s_bell[] = { 72, 72, 79, 79, 81, 81, 79, 77, 77, 76, 76, 74, 74, 72 };                 /* Twinkle, twinkle */
static const uint8_t     s_horn[] = { 64, 62, 60, 62, 64, 64, 64, 62, 62, 62, 64, 67, 67, 64, 62, 60, 62, 64, 64, 64, 64, 62, 62, 64, 62, 60 }; /* Mary had a little lamb */

static beat_t      s_tune[N_TUNE];
static int         s_n, s_next;      /* s_next: the one to play back */
static int         s_bell_at, s_horn_at;
static bool        s_back, s_wanted; /* playing it; it was asked for */
static uint32_t    s_last;           /* the last press, or the last note played back */
static uint32_t    s_hit[BAND_COUNT];
static pal_voice_t s_voice;

static int pitch(band_t w)
{
    if (w == BAND_BELL) {
        return s_bell[s_bell_at++ % (int)sizeof(s_bell)];
    }
    return (w == BAND_HORN) ? s_horn[s_horn_at++ % (int)sizeof(s_horn)] : 60;
}

static void sound(int what, int midi)
{
    s_hit[what] = kode_uptime_ms();
    band_note((band_t)what, midi);
    shell_redraw();
}

static void press(band_t w)
{
    uint32_t const now = kode_uptime_ms();
    if (s_voice == VOICE_LISTEN || s_voice == VOICE_THINK) {
        return;
    }
    if (s_voice != VOICE_IDLE) {
        voice_hush(); /* music goes first */
    }
    if (s_back || s_n == 0 || ms_since(now, s_last) > NEW_MS) {
        s_back = false;
        s_n = s_bell_at = s_horn_at = 0;
    }
    if (s_n == N_TUNE) { /* keep the newest */
        memmove(&s_tune[0], &s_tune[1], sizeof(s_tune) - sizeof(s_tune[0]));
        s_n--;
    }
    int const midi  = pitch(w);
    uint32_t  gap   = (s_n == 0) ? 0 : ms_since(now, s_last);
    s_tune[s_n++]   = (beat_t){ .what = (uint8_t)w, .midi = (uint8_t)midi, .gap = (uint16_t)((gap > GAP_MS) ? GAP_MS : gap) };
    s_last          = now;
    s_wanted        = false;
    kode_print("band: %s %d", s_names[w], midi);
    sound(w, midi);
}

/* A first tune, for a child who has not played yet. */
static void teach(void)
{
    for (s_n = 0; s_n < 14; s_n++) {
        s_tune[s_n] = (beat_t){ .what = BAND_BELL, .midi = s_bell[s_n], .gap = (s_n == 0) ? 0 : (s_n == 7) ? 900 : 450 };
    }
}

static void back(void)
{
    if (s_n == 0) {
        teach();
    }
    s_wanted = true;
}

static const pal_action_t s_actions[] = {
    { "again", "Play back the tune that the child has made, or play it once more.", "{}", "[]", true },
    { "play", "Play one instrument of the band.",
      "{\"instrument\":{\"type\":\"string\",\"enum\":[\"bell\",\"drum\",\"shaker\",\"trumpet\"]}}", "[\"instrument\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "again")) {
        bool const own = s_n > 0;
        back();
        strlcpy(out, own ? "It plays after you. Tell the child: Here is your tune!" : "It plays after you. Tell the child: Listen to the bell! Then you play.", cap);
        return true;
    }
    const char *const w = cJSON_GetStringValue(cJSON_GetObjectItem(args, "instrument"));
    for (int i = 0; NULL != w && i < BAND_COUNT; i++) {
        if (0 == strcmp(w, s_names[i])) {
            s_n = s_bell_at = s_horn_at = 0;
            for (; s_n < 4; s_n++) {
                s_tune[s_n] = (beat_t){ .what = (uint8_t)i, .midi = (uint8_t)pitch((band_t)i), .gap = (s_n == 0) ? 0 : 420 };
            }
            s_wanted = true;
            (void)snprintf(out, cap, "It plays after you. Tell the child: Here comes the %s!", w);
            return true;
        }
    }
    strlcpy(out, "Say bell, drum, shaker or trumpet.", cap);
    return false;
}

static void state(cJSON *o)
{
    cJSON_AddNumberToObject(o, "notes", s_n);
    cJSON_AddBoolToObject(o, "playing", s_back);
}

static void open_band(void)
{
    static bool met;
    s_back = s_wanted = false;
    if (!met && !shell_agent_acting()) {
        met = true;
        voice_narrate("We are your band! Press the buttons, and make some music.");
    }
}

static void close_band(void)
{
    s_back = s_wanted = false;
    voice_hush();
}

static void button(pal_btn_t b)
{
    static const band_t of[] = { [BTN_UP] = BAND_BELL, [BTN_DOWN] = BAND_DRUM, [BTN_LEFT] = BAND_SHAKER, [BTN_RIGHT] = BAND_HORN };
    if (b == BTN_OK) {
        back();
    } else {
        press(of[b]);
    }
}

static void tap(int x, int y)
{
    float const dx = (float)x - X, dy = (float)y - Y;
    if (dx * dx + dy * dy < 45 * 45) {
        button(BTN_OK);
    } else if (fabsf(dx) > fabsf(dy)) {
        button((dx > 0) ? BTN_RIGHT : BTN_LEFT);
    } else {
        button((dy > 0) ? BTN_DOWN : BTN_UP);
    }
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
    if (v == VOICE_LISTEN) {
        s_back = false;
    }
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    if (s_wanted && s_voice == VOICE_IDLE) { /* after what the agent says */
        s_wanted = false;
        s_back   = true;
        s_next   = 0;
        s_last   = now;
        kode_print("band: plays back %d", s_n);
    }
    if (s_back) {
        shell_stay_awake();
        if (s_next < s_n && ms_since(now, s_last) >= s_tune[s_next].gap) {
            s_last += s_tune[s_next].gap; /* in time, though a frame was late */
            sound(s_tune[s_next].what, s_tune[s_next].midi);
            s_next++;
        } else if (s_next == s_n && ms_since(now, s_last) > 900) {
            s_back = false;
            s_last = now;
            kode_print("band: over");
        }
    }
    if (now - last > 45) {
        last = now;
        return true;
    }
    return false;
}

/* ---- The players ---- */

static void face(float x, float y, float k, bool sings)
{
    for (int i = -1; i <= 1; i += 2) {
        gfx_ellipse(x + (float)i * 15 * k, y, 5.5f * k, 7 * k, DARK);
        gfx_ellipse(x + (float)i * 15 * k + 2 * k, y - 3 * k, 2.2f * k, 2.2f * k, GFX_WHITE);
        gfx_ellipse(x + (float)i * 27 * k, y + 10 * k, 6 * k, 4 * k, GFX_PINK);
    }
    if (sings) {
        gfx_ellipse(x, y + 14 * k, 7 * k, 9 * k, DARK);
    } else {
        gfx_curve(x - 9 * k, y + 10 * k, x + 9 * k, y + 10 * k, 8 * k, 4 * k, DARK);
    }
}

static void bell(float x, float y, float k, float a, bool on)
{
    float const s = 16 * a * k;
    float const skirt[] = { x - 30 * k + s * 0.4f, y - 16 * k, x + 30 * k + s * 0.4f, y - 16 * k, x + 50 * k - s, y + 36 * k, x - 50 * k - s, y + 36 * k };
    gfx_ellipse(x - s * 1.8f, y + 44 * k, 11 * k, 11 * k, 0xC98F1EU);
    gfx_ellipse(x + s * 0.4f, y - 14 * k, 31 * k, 32 * k, GFX_YELLOW);
    gfx_poly(skirt, 4, GFX_YELLOW);
    gfx_rrect(x - 56 * k - s, y + 28 * k, 112 * k, 14 * k, 7 * k, 0xF2B82EU);
    gfx_ellipse(x + s * 0.6f, y - 50 * k, 9 * k, 9 * k, 0xF2B82EU);
    face(x, y + 2 * k, k, on);
}

static void drum(float x, float y, float k, float a, bool on)
{
    float const h = 8 * a * k;
    gfx_rrect(x - 52 * k, y - 26 * k + h, 104 * k, 68 * k, 18 * k, 0xF25C5CU);
    gfx_ellipse(x, y - 24 * k + h, 52 * k, 16 * k, 0xFFF3DCU);
    gfx_line(x - 26 * k, y - 28 * k + h, x - 54 * k, y - (52 - 26 * a) * k, 7 * k, 0xDDAE73U);
    gfx_line(x + 26 * k, y - 28 * k + h, x + 54 * k, y - (52 - 26 * a) * k, 7 * k, 0xDDAE73U);
    face(x, y + 10 * k + h, k, on);
}

static void shaker(float x, float y, float k, float a, bool on)
{
    float const s = 12 * a * k;
    gfx_line(x, y + 20 * k, x, y + 56 * k, 13 * k, 0xDDAE73U);
    gfx_ellipse(x + s, y - 6 * k, 44 * k, 42 * k, 0x6BCB77U);
    gfx_curve(x - 40 * k + s, y - 20 * k, x + 40 * k + s, y - 20 * k, 9 * k, 6 * k, GFX_WHITE);
    face(x + s, y + 2 * k, k, on);
}

static void horn(float x, float y, float k, float a, bool on)
{
    float const o = 8 * a * k;
    float const cone[] = { x + 4 * k, y - 10 * k, x + 50 * k + o, y - 42 * k - o, x + 50 * k + o, y + 42 * k + o, x + 4 * k, y + 10 * k };
    gfx_rrect(x - 54 * k, y - 8 * k, 70 * k, 16 * k, 8 * k, 0xE79A2EU);
    gfx_poly(cone, 4, 0xFFB347U);
    gfx_ellipse(x + 50 * k + o, y, 13 * k, 42 * k + o, 0xFFD08AU);
    for (int i = 0; i < 3; i++) {
        gfx_line(x + (-34 + (float)i * 15) * k, y - 8 * k, x + (-34 + (float)i * 15) * k, y - (22 - 8 * a) * k, 8 * k, 0xFFD08AU);
    }
    gfx_ellipse(x - 14 * k, y + 14 * k, 34 * k, 28 * k, 0xFFB347U);
    face(x - 14 * k, y + 12 * k, 0.8f * k, on);
}

static void icon(float cx, float cy)
{
    drum(cx - 14, cy + 14, 0.72f, 0, false);
    bell(cx + 36, cy - 24, 0.5f, 0, false);
}

static void note(float x, float y, gfx_color_t c)
{
    gfx_ellipse(x, y, 9, 7, c);
    gfx_line(x + 7, y - 2, x + 7, y - 28, 4, c);
    gfx_line(x + 7, y - 28, x + 18, y - 22, 5, c);
}

static void draw(uint32_t now)
{
    static void (*const player[])(float, float, float, float, bool) = { &bell, &drum, &shaker, &horn };
    static const float        at[][2] = { { X, 96 }, { X, 366 }, { 80, Y }, { 326, Y } };
    static const gfx_color_t  tint[]  = { 0x3A3110U, 0x3F1C1CU, 0x1A3A20U, 0x40290FU };
    static const gfx_color_t  ink[]   = { GFX_YELLOW, GFX_CORAL, 0x6BCB77U, 0xFFB347U };
    float const               f       = (float)now / 1000.0f;
    for (int i = 0; i < BAND_COUNT; i++) {
        float const t  = (s_hit[i] == 0) ? 9 : (float)ms_since(now, s_hit[i]) / 1000.0f;
        float const a  = (t < 0.7f) ? cosf(t * 26) * expf(-t * 6) : 0;
        float const up = s_back ? 7 * sinf(f * 7 + (float)i * 1.5f) : 0; /* they dance */
        gfx_ellipse(at[i][0], at[i][1], 76, 66, tint[i]);
        player[i](at[i][0], at[i][1] + up, 1, a, t < 0.35f);
        if (t < 1.1f) {
            float const side = (i == BAND_SHAKER) ? -1 : 1;
            note(fmaxf(24, fminf(376, at[i][0] + side * (58 + 12 * sinf(t * 7)))), at[i][1] - 30 - 50 * t, ink[i]);
        }
    }
    /* the middle: hear it again */
    float const r = (s_n > 0 && !s_back) ? 35 + 3 * sinf(f * 4) : 32;
    float const tri[] = { X - 9, Y - 16, X + 18, Y, X - 9, Y + 16 };
    gfx_ellipse(X, Y, r, r, s_back ? GFX_LILAC : (s_n > 0) ? GFX_SKY : 0x34405AU);
    if (s_back) {
        note(X - 4, Y + 12, GFX_WHITE);
    } else {
        gfx_poly(tri, 3, GFX_WHITE);
    }
}

const pal_app_t app_band = {
    .id = "band", .title = "Band", .color = 0xB28DFFU,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_band, .close = &close_band, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
