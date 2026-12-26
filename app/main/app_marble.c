/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_marble.c
 * @brief Marble roll: tilt, and the ball rolls home. There is no way to lose it.
 *
 * When it takes long, the bars sink into the grass and home pulls from further away.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define R        24.0f   /* the ball */
#define PULL_R   95.0f   /* home pulls it in from here */
#define IN_R     30.0f
#define HELP_S   20.0f   /* then the table begins to help */
#define HELP_FOR 12.0f   /* and this long until it does all it can */
#define TILT_ACC 1900.0f /* px/s2 for each g */
#define DRAG     1.3f    /* a second */
#define TOP_V    620.0f
#define NUDGE    330.0f
#define X0       16.0f
#define X1       394.0f
#define Y0       58.0f
#define Y1       424.0f
#define DARK     0x10243AU

typedef struct { float x, y, w, h; } bar_t;
typedef struct {
    float bx, by, hx, hy;
    int   n;
    bar_t bar[2];
} table_t;

static const table_t s_tables[] = {
    { 80, 130, 320, 350, 0, { { 0, 0, 0, 0 } } },
    { 330, 130, 85, 350, 1, { { 130, 222, 150, 30 } } },
    { 80, 360, 325, 125, 1, { { 190, 190, 30, 130 } } },
    { 205, 110, 205, 365, 1, { { 125, 226, 160, 30 } } },
    { 75, 120, 330, 365, 2, { { 16, 200, 150, 28 }, { 254, 268, 140, 28 } } },
};
#define N_TABLES ((int)(sizeof(s_tables) / sizeof(s_tables[0])))

static const gfx_color_t s_ball[] = { GFX_CORAL, GFX_YELLOW, 0x6BCB77U, GFX_LILAC, GFX_SKY };

static int         s_at;
static float       s_x, s_y, s_vx, s_vy, s_spin;
static bool        s_home, s_begun;
static uint32_t    s_since, s_bump;
static pal_voice_t s_voice;

static void table(int k)
{
    s_at = k % N_TABLES;
    s_x  = s_tables[s_at].bx;
    s_y  = s_tables[s_at].by;
    s_vx = s_vy = 0;
    s_home  = false;
    s_begun = true;
    s_since = kode_uptime_ms();
    kode_print("marble: table %d", s_at);
    shell_redraw();
}

/* How much the table helps, 0 to 1. */
static float help(uint32_t now)
{
    return s_home ? 0 : fmaxf(0, fminf(((float)ms_since(now, s_since) / 1000.0f - HELP_S) / HELP_FOR, 1));
}

static void push(float dx, float dy)
{
    if (!s_home) {
        s_vx += dx * NUDGE;
        s_vy += dy * NUDGE;
        shell_redraw();
    }
}

static const pal_action_t s_actions[] = {
    { "new", "Start the marble game, or get a new table and ball.", "{}", "[]", true },
    { "roll", "Roll the ball the way the child says.",
      "{\"way\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"up\",\"down\"]}}", "[\"way\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "new")) {
        table(s_at + 1);
        strlcpy(out, "A new ball. Tell the child: Tip me, and roll the ball home!", cap);
        return true;
    }
    const char *const w = cJSON_GetStringValue(cJSON_GetObjectItem(args, "way"));
    static const struct { const char *way; float x, y; } to[] = { { "left", -1, 0 }, { "right", 1, 0 }, { "up", 0, -1 }, { "down", 0, 1 } };
    for (int i = 0; NULL != w && i < 4; i++) {
        if (0 == strcmp(w, to[i].way)) {
            if (s_home) {
                strlcpy(out, "The ball is home. Tell the child: The ball is home already! Here comes a new one.", cap);
            } else {
                push(1.6f * to[i].x, 1.6f * to[i].y);
                (void)snprintf(out, cap, "It rolls %s. Tell the child: Rolling %s!", w, w);
            }
            return true;
        }
    }
    strlcpy(out, "Say left, right, up or down.", cap);
    return false;
}

static void state(cJSON *o) { cJSON_AddStringToObject(o, "ball", s_home ? "home" : "rolling"); }

static void open_marble(void)
{
    static bool met;
    motion_start(NULL);
    table(s_begun ? s_at + (s_home ? 1 : 0) : 0);
    if (!met && !shell_agent_acting()) {
        met = true;
        voice_narrate("Tip me this way and that way, and roll the ball home!");
    }
}

static void close_marble(void)
{
    motion_stop();
    voice_hush();
}

static void button(pal_btn_t b)
{
    switch (b) {
    case BTN_LEFT:
        push(-1, 0);
        break;
    case BTN_RIGHT:
        push(1, 0);
        break;
    case BTN_UP:
        push(0, -1);
        break;
    case BTN_DOWN:
        push(0, 1);
        break;
    case BTN_OK:
    default:
        motion_level(); /* as it is held now */
        table(s_at + 1);
        break;
    }
}

static void tap(int x, int y)
{
    float const dx = (float)x - s_x, dy = (float)y - s_y, d = sqrtf(dx * dx + dy * dy);
    if (d > 1) {
        push(dx / d, dy / d); /* it comes to the finger */
    }
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
}

static void bump(float speed, uint32_t now)
{
    if (speed > 130 && ms_since(now, s_bump) > 260) {
        s_bump = now;
        (void)kode_haptic_play(KODE_HAPTIC_CLICK);
        if (s_voice == VOICE_IDLE) {
            fx_play(FX_TOCK);
        }
    }
}

static void step(float ax, float ay, float dt, uint32_t now)
{
    const table_t *const b = &s_tables[s_at];
    float const hx = b->hx - s_x, hy = b->hy - s_y, d = sqrtf(hx * hx + hy * hy);
    float const more = help(now);
    float       drag = DRAG;
    if (d < PULL_R + 420 * more && d > 0.1f) { /* home draws it in, and calms it */
        float const near = (d < PULL_R) ? 1 : 0.6f;
        ax += 1300 * near * hx / d;
        ay += 1300 * near * hy / d;
        drag = (d < PULL_R) ? 5 : 3;
    }
    s_vx += ax * dt;
    s_vy += ay * dt;
    float const v = sqrtf(s_vx * s_vx + s_vy * s_vy), k = expf(-drag * dt) * ((v > TOP_V) ? TOP_V / v : 1);
    s_vx *= k;
    s_vy *= k;
    s_x += s_vx * dt;
    s_y += s_vy * dt;
    s_spin += (s_vx + s_vy) * dt / R;

    float const x = fmaxf(X0 + R, fminf(X1 - R, s_x)), y = fmaxf(Y0 + R, fminf(Y1 - R, s_y));
    if (x != s_x) {
        bump(fabsf(s_vx), now);
        s_x  = x;
        s_vx = -0.4f * s_vx;
    }
    if (y != s_y) {
        bump(fabsf(s_vy), now);
        s_y  = y;
        s_vy = -0.4f * s_vy;
    }
    for (int i = 0; i < b->n && more < 0.5f; i++) { /* the nearest point of a bar */
        const bar_t *const q = &b->bar[i];
        float const nx = s_x - fmaxf(q->x, fminf(q->x + q->w, s_x)), ny = s_y - fmaxf(q->y, fminf(q->y + q->h, s_y));
        float const l = sqrtf(nx * nx + ny * ny);
        if (l < R && l > 0.01f) {
            float const in = (s_vx * nx + s_vy * ny) / l;
            s_x += nx / l * (R - l);
            s_y += ny / l * (R - l);
            if (in < 0) {
                bump(-in, now);
                s_vx -= 1.4f * in * nx / l;
                s_vy -= 1.4f * in * ny / l;
            }
        }
    }
    if (d < IN_R) {
        s_home  = true;
        s_since = now;
        kode_print("marble: home");
        (void)kode_haptic_play(KODE_HAPTIC_SUCCESS);
        fx_play(FX_TADA);
        shell_stay_awake();
    }
}

static bool tick(uint32_t now)
{
    static uint32_t last, was;
    motion_t const  m = motion_read();
    float           t = fminf((float)ms_since(now, was) / 1000.0f, 0.1f);
    was = now;
    if (!s_home) {
        /* a slightly crooked hand is level */
        float const l = sqrtf(m.tilt_x * m.tilt_x + m.tilt_y * m.tilt_y), a = (m.ready && l > 0.05f) ? TILT_ACC * (l - 0.05f) / l : 0;
        for (; t > 0.0005f && !s_home; t -= 0.01f) {
            step(a * m.tilt_x, a * m.tilt_y, fminf(t, 0.01f), now);
        }
        if (l > 0.15f) {
            shell_stay_awake();
        }
    } else if (ms_since(now, s_since) > 3000 && s_voice == VOICE_IDLE) {
        table(s_at + 1);
    }
    if (now - last > 30) {
        last = now;
        return true;
    }
    return false;
}

static void ball(float x, float y, float r, gfx_color_t c)
{
    gfx_ellipse(x, y, r, r, c);
    for (int i = 0; i < 3; i++) { /* spots go round as it rolls */
        float const a = s_spin + (float)i * 2.0944f;
        gfx_ellipse(x + 0.5f * r * cosf(a), y + 0.5f * r * sinf(a), 0.2f * r, 0.2f * r, GFX_WHITE);
    }
    gfx_ellipse(x - 0.35f * r, y - 0.45f * r, 0.18f * r, 0.13f * r, GFX_WHITE);
}

static void house(float x, float y, float k, bool happy)
{
    float const roof[] = { x - 62 * k, y - 12 * k, x, y - 62 * k, x + 62 * k, y - 12 * k };
    gfx_rrect(x - 48 * k, y - 22 * k, 96 * k, 72 * k, 12 * k, 0xFFE9BDU);
    gfx_poly(roof, 3, 0xF25C5CU);
    gfx_ellipse(x, y + 20 * k, 29 * k, 29 * k, 0x6B4226U);
    if (happy) {
        gfx_heart(x, y - 86 * k, 17 * k, GFX_PINK);
    }
}

static void icon(float cx, float cy)
{
    house(cx + 20, cy + 6, 0.62f, false);
    ball(cx - 38, cy + 24, 17, GFX_SKY);
}

static void draw(uint32_t now)
{
    const table_t *const b = &s_tables[s_at];
    gfx_color_t const    c = s_ball[s_at % 5];
    float const          f = (float)now / 1000.0f, t = (float)ms_since(now, s_since) / 1000.0f;
    gfx_rrect(X0 - 8, Y0 - 8, X1 - X0 + 16, Y1 - Y0 + 16, 34, 0x2F6B4FU);
    gfx_rrect(X0, Y0, X1 - X0, Y1 - Y0, 28, 0x215240U);
    for (int i = 0; i < 9; i++) { /* grass */
        float const x = 50 + (float)((i * 131) % 310), y = 90 + (float)((i * 89) % 300);
        gfx_line(x, y, x - 4, y - 10, 3, 0x3A7D5DU);
        gfx_line(x + 3, y, x + 8, y - 9, 3, 0x3A7D5DU);
    }
    float const sunk = fminf(2 * help(now), 1);
    for (int i = 0; i < b->n && sunk < 0.9f; i++) {
        float const in = 0.5f * sunk * fminf(b->bar[i].w, b->bar[i].h), w = b->bar[i].w - 2 * in, h = b->bar[i].h - 2 * in;
        gfx_rrect(b->bar[i].x + in, b->bar[i].y + in, w, h, 0.43f * fminf(w, h), 0xC08A4FU);
        gfx_rrect(b->bar[i].x + in + 5, b->bar[i].y + in + 0.2f * fminf(w, h), w - 10, 0.2f * fminf(w, h), 0.1f * fminf(w, h), 0xDDAE73U);
    }
    if (!s_home) {
        gfx_ellipse(b->hx, b->hy, 58 + 4 * sinf(f * 4), 58 + 4 * sinf(f * 4), 0x3F8F6AU);
    }
    house(b->hx, b->hy, 1 + (s_home ? 0.25f * expf(-t * 4) * sinf(t * 18) : 0), s_home);
    if (!s_home) {
        ball(s_x, s_y, R, c);
        return;
    }
    ball(b->hx, b->hy + 20, 21, c);
    for (int i = -1; i <= 1; i += 2) { /* two eyes: it is glad */
        gfx_ellipse(b->hx + (float)i * 8, b->hy + 17, 5, 6, GFX_WHITE);
        gfx_ellipse(b->hx + (float)i * 8, b->hy + 18, 2.5f, 3.5f, DARK);
    }
    for (int i = 0; i < 12 && t < 2; i++) {
        float const a = (float)i * 0.5236f, r = 60 + 130 * (1 - expf(-t * 2));
        gfx_star(fmaxf(24, fminf(386, b->hx + r * cosf(a))), fmaxf(66, fminf(416, b->hy + r * sinf(a))), 13 - 5 * t, s_ball[i % 5]);
    }
}

const pal_app_t app_marble = {
    .id = "marble", .title = "Marble", .color = 0x6BCB77U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_marble, .close = &close_marble, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
