/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_fish.c
 * @brief Gone fishing: hold still until there is a tug, then lift, and see what it is.
 *
 * The tug goes on until the child lifts, so nothing ever gets away. Moving
 * only keeps the fish shy; it comes when the hands are quiet again.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_random.h"

#define QUIET_MIN 2500U /* quiet hands before a tug, at least */
#define TUG_EVERY 1500U
#define DEAF_MS   450U  /* after a tug: the motor's own buzz is no lift */
#define SHY_MS    30000U /* after this it comes anyway */
#define WATER     214.0f
#define DARK      0x10243AU

typedef enum { P_WAIT, P_TUG, P_UP, P_SHOW } phase_t;

static void clown(float x, float y, float k);
static void crab(float x, float y, float k);
static void octopus(float x, float y, float k);
static void starfish(float x, float y, float k);
static void boot(float x, float y, float k);
static void whale(float x, float y, float k);

static const struct {
    const char *name;
    const char *say;
    void (*draw)(float x, float y, float k);
} s_what[] = {
    { "stripy fish", "You caught a stripy fish!", &clown },
    { "crab", "Snip snap! You caught a crab!", &crab },
    { "octopus", "Wow! An octopus, with so many arms!", &octopus },
    { "starfish", "Ooh, a starfish from the bottom of the sea!", &starfish },
    { "boot", "Ha ha! That is an old boot!", &boot },
    { "baby whale", "A baby whale! Splash!", &whale },
};
#define N_WHAT ((int)(sizeof(s_what) / sizeof(s_what[0])))

static int         s_at = -1;
static phase_t     s_phase;
static uint32_t    s_since, s_tug, s_need, s_moves;
static float       s_tilt_x, s_tilt_y;
static pal_voice_t s_voice;

static void phase(phase_t p)
{
    s_phase = p;
    s_since = kode_uptime_ms();
    shell_redraw();
}

static void cast(void)
{
    int const was = s_at;
    while (s_at == was) {
        s_at = (int)(esp_random() % (uint32_t)N_WHAT);
    }
    s_need = QUIET_MIN + esp_random() % 3000U;
    kode_print("fish: cast");
    fx_play(FX_PLOP);
    phase(P_WAIT);
}

static void tug(uint32_t now)
{
    motion_t const m = motion_read();
    s_tug    = now;
    s_moves  = m.moves;
    s_tilt_x = m.tilt_x;
    s_tilt_y = m.tilt_y;
    (void)kode_haptic_play(KODE_HAPTIC_DOUBLE);
    fx_play(FX_PLOP);
}

static void pull(void)
{
    kode_print("fish: a %s", s_what[s_at].name);
    fx_play(FX_SPLASH);
    phase(P_UP);
}

static const pal_action_t s_actions[] = {
    { "cast", "Go fishing: put the line in the water.", "{}", "[]", true },
    { "pull", "Pull up the fishing line, when the child says pull, lift or up.", "{}", "[]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    (void)args;
    if (0 == strcmp(name, "cast")) {
        cast();
        strlcpy(out, "The line is in the water. Tell the child: Shh! Hold still, and wait for a tug.", cap);
    } else if (s_phase == P_TUG) {
        pull();
        (void)snprintf(out, cap, "It is a %s. Tell the child: %s", s_what[s_at].name, s_what[s_at].say);
    } else {
        strlcpy(out, "There is no fish yet. Tell the child: Shh, not yet. Wait for the tug!", cap);
    }
    return true;
}

static void state(cJSON *o)
{
    cJSON_AddStringToObject(o, "line", (s_phase == P_WAIT) ? "waiting" : (s_phase == P_TUG) ? "something tugs" : "caught");
    if (s_phase >= P_UP) {
        cJSON_AddStringToObject(o, "caught", s_what[s_at].name);
    }
}

static void open_fish(void)
{
    static bool met;
    motion_start(NULL);
    cast();
    if (!met && !shell_agent_acting()) {
        met = true;
        voice_narrate("Let us go fishing! Hold very still. When you feel a tug, lift me up!");
    }
}

static void close_fish(void)
{
    motion_stop();
    voice_hush();
}

static void button(pal_btn_t b)
{
    if (s_phase == P_TUG && b != BTN_DOWN) {
        pull();
    } else if (s_phase == P_SHOW) {
        cast();
    }
}

static void tap(int x, int y)
{
    (void)x;
    (void)y;
    button(BTN_OK);
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    motion_t const  m = motion_read();
    uint32_t const  t = ms_since(now, s_since);
    if (s_phase == P_WAIT) {
        shell_stay_awake();
        if (s_voice != VOICE_IDLE) {
            s_since = now; /* the waiting starts after the talking */
        }
        bool const quiet = !m.ready || m.still_ms >= s_need; /* without the sensor it just comes */
        if (s_voice == VOICE_IDLE && t > s_need && (quiet || t > SHY_MS)) {
            kode_print("fish: tugs");
            phase(P_TUG);
            tug(now);
        }
    } else if (s_phase == P_TUG) {
        if (ms_since(now, s_tug) < DEAF_MS) {
            s_moves = m.moves;
        } else if (m.ready && (m.moves > s_moves + 4U || fabsf(m.tilt_x - s_tilt_x) + fabsf(m.tilt_y - s_tilt_y) > 0.25f)) {
            pull();
        } else if (ms_since(now, s_tug) > TUG_EVERY && s_voice == VOICE_IDLE) {
            tug(now);
        }
    } else if (s_phase == P_UP && t > 900) {
        fx_play(FX_TADA);
        if (s_voice != VOICE_THINK) { /* else the agent says it */
            voice_narrate(s_what[s_at].say);
        }
        phase(P_SHOW);
    }
    if (now - last > 45) {
        last = now;
        return true;
    }
    return false;
}

/* ---- The catch ---- */

static void eye(float x, float y, float r)
{
    gfx_ellipse(x, y, r, r, GFX_WHITE);
    gfx_ellipse(x + r * 0.2f, y, r * 0.55f, r * 0.6f, DARK);
}

static void clown(float x, float y, float k)
{
    float const w      = 14 * sinf((float)kode_uptime_ms() * 0.012f) * k;
    float const tail[] = { x + 58 * k, y, x + 108 * k, y - 40 * k + w, x + 96 * k, y, x + 108 * k, y + 40 * k + w };
    float const fin[]  = { x - 10 * k, y - 48 * k, x + 34 * k, y - 76 * k, x + 42 * k, y - 36 * k };
    gfx_poly(tail, 4, 0xFF8A3DU);
    gfx_poly(fin, 3, 0xFF8A3DU);
    gfx_ellipse(x, y, 76 * k, 52 * k, 0xFF9F45U);
    gfx_line(x - 18 * k, y - 38 * k, x - 18 * k, y + 38 * k, 15 * k, GFX_WHITE);
    gfx_line(x + 30 * k, y - 34 * k, x + 30 * k, y + 34 * k, 13 * k, GFX_WHITE);
    eye(x - 46 * k, y - 10 * k, 12 * k);
    gfx_curve(x - 66 * k, y + 16 * k, x - 44 * k, y + 18 * k, 7 * k, 5 * k, DARK);
}

static void crab(float x, float y, float k)
{
    float const s = 10 * sinf((float)kode_uptime_ms() * 0.014f) * k;
    for (int i = -1; i <= 1; i += 2) {
        float const d = (float)i;
        for (int j = 0; j < 3; j++) {
            gfx_line(x + d * 52 * k, y + (14 + (float)j * 14) * k, x + d * (92 + 2 * (float)j) * k, y + (22 + (float)j * 18) * k, 9 * k, 0xD94848U);
        }
        gfx_line(x + d * 58 * k, y - 8 * k, x + d * 92 * k, y - 40 * k + s * d, 13 * k, 0xD94848U);
        gfx_ellipse(x + d * 98 * k, y - 60 * k + s * d, 24 * k, 26 * k, 0xF25C5CU);
        float const cut[] = { x + d * 98 * k, y - 56 * k + s * d, x + d * 88 * k, y - 92 * k + s * d, x + d * 108 * k, y - 92 * k + s * d };
        gfx_poly(cut, 3, GFX_BLACK);
        gfx_line(x + d * 22 * k, y - 26 * k, x + d * 24 * k, y - 54 * k, 7 * k, 0xD94848U);
        eye(x + d * 24 * k, y - 60 * k, 13 * k);
    }
    gfx_ellipse(x, y + 8 * k, 74 * k, 46 * k, 0xF25C5CU);
    gfx_curve(x - 24 * k, y + 8 * k, x + 24 * k, y + 8 * k, 16 * k, 6 * k, DARK);
}

static void octopus(float x, float y, float k)
{
    float const f = (float)kode_uptime_ms() * 0.006f;
    for (int i = 0; i < 6; i++) {
        float const ax = x + ((float)i - 2.5f) * 24 * k, w = 14 * sinf(f + (float)i) * k;
        gfx_line(ax, y + 24 * k, ax + ((float)i - 2.5f) * 8 * k + w, y + 74 * k, 19 * k, (i & 1) ? 0xB565D8U : 0xC77BE8U);
        gfx_ellipse(ax + ((float)i - 2.5f) * 8 * k + w, y + 78 * k, 11 * k, 11 * k, GFX_PINK);
    }
    gfx_ellipse(x, y - 18 * k, 70 * k, 66 * k, 0xC77BE8U);
    eye(x - 25 * k, y - 18 * k, 15 * k);
    eye(x + 25 * k, y - 18 * k, 15 * k);
    gfx_ellipse(x - 48 * k, y + 8 * k, 11 * k, 8 * k, GFX_PINK);
    gfx_ellipse(x + 48 * k, y + 8 * k, 11 * k, 8 * k, GFX_PINK);
    gfx_curve(x - 14 * k, y + 10 * k, x + 14 * k, y + 10 * k, 10 * k, 5 * k, DARK);
}

static void starfish(float x, float y, float k)
{
    gfx_star(x, y, 104 * k, 0xFF8FA3U);
    gfx_ellipse(x, y + 6 * k, 46 * k, 44 * k, 0xFF8FA3U);
    for (int i = 0; i < 5; i++) {
        float const a = -1.5708f + (float)i * 1.2566f;
        gfx_ellipse(x + 70 * k * cosf(a), y + 70 * k * sinf(a), 6 * k, 6 * k, 0xFFC5CFU);
    }
    eye(x - 18 * k, y - 4 * k, 11 * k);
    eye(x + 18 * k, y - 4 * k, 11 * k);
    gfx_curve(x - 13 * k, y + 20 * k, x + 13 * k, y + 20 * k, 10 * k, 5 * k, DARK);
}

static void boot(float x, float y, float k)
{
    gfx_rrect(x - 42 * k, y - 74 * k, 60 * k, 118 * k, 14 * k, 0x9A6A44U);
    gfx_rrect(x - 42 * k, y + 2 * k, 116 * k, 54 * k, 25 * k, 0x9A6A44U);
    gfx_rrect(x - 48 * k, y + 46 * k, 126 * k, 18 * k, 9 * k, 0x5E3F28U);
    gfx_rrect(x - 48 * k, y - 80 * k, 72 * k, 20 * k, 9 * k, 0xC08A5AU);
    for (int i = 0; i < 3; i++) {
        gfx_line(x + 2 * k, y + (-42 + (float)i * 18) * k, x + 24 * k, y + (-36 + (float)i * 18) * k, 6 * k, GFX_YELLOW);
    }
    gfx_ellipse(x + 48 * k, y + 14 * k, 9 * k, 9 * k, GFX_SKY); /* it drips */
    gfx_ellipse(x - 10 * k, y + 84 * k, 7 * k, 10 * k, GFX_SKY);
}

static void whale(float x, float y, float k)
{
    float const w     = 10 * sinf((float)kode_uptime_ms() * 0.008f) * k;
    float const tl[]  = { x + 66 * k, y + 4 * k, x + 104 * k, y - 46 * k + w, x + 112 * k, y - 22 * k + w, x + 138 * k, y - 34 * k + w, x + 96 * k, y + 24 * k };
    gfx_poly(tl, 5, 0x4F86D9U);
    gfx_ellipse(x, y + 6 * k, 88 * k, 60 * k, 0x5C97EBU);
    gfx_ellipse(x - 14 * k, y + 32 * k, 66 * k, 30 * k, 0xCFE3FFU);
    eye(x - 46 * k, y - 6 * k, 12 * k);
    gfx_curve(x - 74 * k, y + 16 * k, x - 38 * k, y + 20 * k, 9 * k, 5 * k, DARK);
    gfx_curve(x, y - 60 * k, x - 28 * k, y - 84 * k, -12 * k, 9 * k, 0xBFE6FFU);
    gfx_curve(x, y - 60 * k, x + 28 * k, y - 84 * k, -12 * k, 9 * k, 0xBFE6FFU);
}

static void bobber(float x, float y, float k)
{
    gfx_ellipse(x, y, 17 * k, 17 * k, GFX_WHITE);
    gfx_ellipse(x, y - 5 * k, 16 * k, 12 * k, GFX_CORAL);
    gfx_line(x, y - 17 * k, x, y - 27 * k, 5 * k, GFX_CORAL);
}

static void icon(float cx, float cy)
{
    clown(cx - 6, cy + 4, 0.52f);
    gfx_ellipse(cx - 52, cy - 14, 5, 5, GFX_WHITE);
    gfx_ellipse(cx - 58, cy - 30, 4, 4, GFX_WHITE);
}

static void draw(uint32_t now)
{
    float const    f = (float)now / 1000.0f, t = (float)ms_since(now, s_since) / 1000.0f;
    motion_t const m = motion_read();

    if (s_phase == P_SHOW) {
        float const pop = 1 + 0.35f * expf(-t * 5) * sinf(t * 18);
        for (int i = 0; i < 10; i++) {
            float const a = (float)i * 0.6283f + f * 0.4f;
            gfx_ellipse(205 + 172 * cosf(a), 190 + 146 * sinf(a), (i & 1) ? 9 : 6, (i & 1) ? 9 : 6, (i % 3) ? 0x8FD0FFU : GFX_WHITE);
        }
        s_what[s_at].draw(200, 196 + 6 * sinf(f * 4), 1.15f * pop);
        if (s_voice == VOICE_IDLE) {
            gfx_ellipse(205, 398, 40, 40, 0x2F7BFFU);
            bobber(205, 404, 1);
        }
        return;
    }
    /* sky, moon and water */
    gfx_ellipse(318, 78, 28, 28, 0xFFF1B8U);
    gfx_rrect(20, WATER, 370, 150, 36, 0x14548CU);
    gfx_rrect(20, WATER + 60, 370, 104, 36, 0x0F3F6EU);
    for (int i = 0; i < 6; i++) {
        float const x = 46 + (float)i * 60;
        gfx_curve(x, WATER + 4 + 3 * sinf(f * 2 + (float)i), x + 44, WATER + 4 + 3 * sinf(f * 2 + (float)i), 8, 5, 0x4DA8FFU);
    }
    /* a shadow comes closer while the hands are quiet */
    float const near = (s_phase != P_WAIT) ? 1 : m.ready ? fminf((float)m.still_ms / (float)s_need, 1) : fminf(t * 1000 / (float)s_need, 1);
    float const dip  = (s_phase == P_TUG) ? 20 * fabsf(sinf((float)ms_since(now, s_tug) * 0.012f)) * expf(-(float)ms_since(now, s_tug) / 500.0f) : 0;
    float const bx   = 205 + 5 * sinf(f * 1.3f), by = WATER + 2 + 4 * sinf(f * 2.1f) + dip;
    if (s_phase == P_UP) {
        float const u = fminf(t / 0.9f, 1), y = WATER + 40 - 130 * sinf(1.5708f * u);
        s_what[s_at].draw(205, y, 0.45f + 0.5f * u);
        for (int i = 0; i < 9; i++) {
            float const a = -2.8f + (float)i * 0.31f;
            gfx_ellipse(205 + 150 * u * cosf(a), WATER + 150 * u * sinf(a) + 150 * u * u, 8, 10, 0x8FD0FFU);
        }
        return;
    }
    float const sx = 205 + 105 * (1 - near), sy = WATER + 96 - 34 * near;
    float const tail[] = { sx + 30, sy, sx + 56, sy - 16, sx + 56, sy + 16 };
    gfx_ellipse(sx, sy, 36, 17, 0x0A2C50U);
    gfx_poly(tail, 3, 0x0A2C50U);
    gfx_line(120, 40, bx, by - 24, 2.5f, GFX_WHITE);
    gfx_line(26, 92, 122, 40, 9, 0xB5794AU);
    bobber(bx, by, 1);
    if (s_phase == P_TUG) {
        for (int i = 1; i <= 2; i++) {
            float const r = 26 * (float)i + dip;
            gfx_curve(bx - r, by + 10, bx + r, by + 10, 9, 4, 0x8FD0FFU);
        }
    }
    if (s_voice == VOICE_IDLE) {
        gfx_text(&gfx_font_title, 205, 380, 330, (s_phase == P_TUG) ? "Lift!" : "Shh...", (s_phase == P_TUG) ? GFX_YELLOW : GFX_GREY);
    }
}

const pal_app_t app_fish = {
    .id = "fish", .title = "Fishing", .color = 0x5BB8E8U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_fish, .close = &close_fish, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
