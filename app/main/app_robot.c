/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_robot.c
 * @brief Bossy robot: send Beep to the star, one press a step, or two or three steps lined up and then go.
 *
 * Nothing is counted and nothing is wrong: at an edge Beep bounces, and a plan
 * that ends beside the star leaves Beep there, ready for the next one.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_random.h"
#include "kode.h"

#define SIDE     3   /* cells a side */
#define CELL     104.0f
#define LEFT_X   101.0f /* the middle of the first cell */
#define TOP_Y    92.0f
#define PLAN     3   /* steps in a plan: more is hard at three */
#define MOVE_MS  520
#define BUMP_MS  800
#define PARTY_MS 2800
#define HMM_MS   1500

typedef enum { A_IDLE, A_MOVE, A_BUMP, A_PARTY, A_HMM } anim_t;
typedef enum { GO_UP, GO_DOWN, GO_LEFT, GO_RIGHT } dir_t; /* as the first four pal_btn_t */

static const char *const s_dir[] = { "up", "down", "left", "right" };
static const int8_t      s_dx[]  = { 0, 0, -1, 1 }, s_dy[] = { -1, 1, 0, 0 };

static int         s_x, s_y = SIDE - 1, s_star_x = 1, s_star_y = SIDE - 1;
static dir_t       s_steps[PLAN];
static int         s_n, s_done;   /* steps lined up; how many are done */
static bool        s_plan, s_go;  /* line steps up first; they run now */
static anim_t      s_anim;
static dir_t       s_way;
static uint32_t    s_since, s_touched, s_full;
static pal_voice_t s_voice;

static void where(void) { kode_print("robot: at %d,%d star %d,%d", s_x, s_y, s_star_x, s_star_y); }

static void anim(anim_t a)
{
    s_anim  = a;
    s_since = kode_uptime_ms();
    shell_redraw();
}

/* A star one or two steps away, or two or three when steps are lined up. */
static void new_star(void)
{
    int const near = s_plan ? 2 : 1;
    int       d;
    do {
        s_star_x = (int)(esp_random() % SIDE);
        s_star_y = (int)(esp_random() % SIDE);
        d        = abs(s_star_x - s_x) + abs(s_star_y - s_y);
    } while (d < near || d > near + 1);
    where();
}

static void run_next(void)
{
    if (s_done >= s_n) {
        bool const plan = s_plan && s_go;
        s_n = s_done = 0;
        s_go         = false;
        if (plan) {
            kode_print("robot: hmm");
            fx_play(FX_HMM);
        }
        anim(plan ? A_HMM : A_IDLE);
        return;
    }
    s_way       = s_steps[s_done];
    int const x = s_x + s_dx[s_way], y = s_y + s_dy[s_way];
    if (x < 0 || y < 0 || x >= SIDE || y >= SIDE) {
        kode_print("robot: bump %s", s_dir[s_way]);
        fx_play(FX_BUMP);
        (void)kode_haptic_play(KODE_HAPTIC_DOUBLE);
        anim(A_BUMP);
    } else {
        s_x = x;
        s_y = y;
        kode_print("robot: move %s", s_dir[s_way]);
        where();
        fx_play(FX_STEP);
        anim(A_MOVE);
    }
}

static void go(void)
{
    s_go   = true;
    s_done = 0;
    if (s_plan) {
        kode_print("robot: go, %d steps", s_n);
    }
    run_next();
}

static void add(dir_t d)
{
    s_touched = kode_uptime_ms();
    if (s_anim == A_PARTY || (s_go && s_plan)) {
        return; /* let it finish: watching is half the fun */
    }
    if (s_n < (s_plan ? PLAN : 2)) { /* by single presses, one may wait for the one that runs */
        s_steps[s_n++] = d;
        (void)kode_haptic_play(KODE_HAPTIC_CLICK);
        if (s_plan) {
            kode_print("robot: plan %d %s", s_n, s_dir[d]);
            if (s_anim == A_HMM) {
                anim(A_IDLE);
            }
        }
    } else if (s_plan) {
        s_full = s_touched; /* the row wiggles: it is full, press go */
    }
    if (!s_plan && !s_go) {
        go();
    }
    shell_redraw();
}

static void set_plan(bool plan)
{
    s_plan = plan;
    s_n = s_done = 0;
    s_go         = false;
    kode_print("robot: %s", plan ? "plans" : "single steps");
    new_star();
    anim(A_IDLE);
}

static const pal_action_t s_actions[] = {
    { "steps", "Move the robot Beep on its board, only with the steps the child said, in that order. Do not work out the way for the child.",
      "{\"steps\":{\"type\":\"array\",\"maxItems\":3,\"items\":{\"type\":\"string\",\"enum\":[\"up\",\"down\",\"left\",\"right\"]}}}", "[\"steps\"]", true },
    { "play", "Open the robot game. one: each press moves the robot. plan: the child lines up two or three steps and presses go.",
      "{\"how\":{\"type\":\"string\",\"enum\":[\"one\",\"plan\"]}}", "[\"how\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "play")) {
        cJSON const *const h = cJSON_GetObjectItem(args, "how");
        set_plan(cJSON_IsString(h) && 0 == strcmp(h->valuestring, "plan"));
        strlcpy(out, s_plan ? "The robot is ready. Tell the child: press two or three arrows, then the blue button."
                            : "The robot is ready. Tell the child: press an arrow to move the robot to the star.", cap);
        return true;
    }
    cJSON const *const list = cJSON_GetObjectItem(args, "steps");
    int const          n    = cJSON_GetArraySize(list);
    dir_t              want[PLAN];
    if (n < 1 || n > PLAN) {
        strlcpy(out, "steps has one to three of up, down, left, right", cap);
        return false;
    }
    if (s_go || s_anim == A_PARTY) {
        strlcpy(out, "The robot is still moving. Ask the child to wait a moment.", cap);
        return false;
    }
    int const size = (int)(sizeof(s_dir) / sizeof(s_dir[0]));
    for (int i = 0; i < n; i++) {
        cJSON const *const v = cJSON_GetArrayItem(list, i);
        int                k = 0;
        while (k < size && !(cJSON_IsString(v) && 0 == strcmp(v->valuestring, s_dir[k]))) {
            k++;
        }
        if (k == size) {
            strlcpy(out, "steps has only up, down, left, right", cap);
            return false;
        }
        want[i] = (dir_t)k;
    }
    memcpy(s_steps, want, sizeof(want));
    s_n = n;
    go();
    strlcpy(out, "The robot is moving on the screen. Tell the child: Beep beep! Here we go!", cap);
    return true;
}

static void state(cJSON *o)
{
    cJSON_AddStringToObject(o, "robot", "Beep");
    cJSON_AddStringToObject(o, "how", s_plan ? "plan" : "one");
}

static void open_robot(void)
{
    static bool met;
    s_touched = kode_uptime_ms();
    s_anim    = A_IDLE;
    s_n = s_done = 0;
    s_go         = false;
    where();
    if (!met && !shell_agent_acting()) {
        met = true;
        voice_narrate("This is Beep, the robot. Press an arrow, and Beep goes to the star!");
    }
}

static void close_robot(void) { voice_hush(); }

static void button(pal_btn_t b)
{
    if (b != BTN_OK) {
        add((dir_t)b);
    } else if (s_go || s_anim == A_PARTY) {
        return;
    } else if (s_plan && s_n > 0) {
        s_touched = kode_uptime_ms();
        go();
    } else {
        set_plan(!s_plan);
    }
}

/* A finger beside the robot sends it that way; below the board is go. */
static void tap(int x, int y)
{
    float const dx = (float)x - (LEFT_X + CELL * (float)s_x), dy = (float)y - (TOP_Y + CELL * (float)s_y);
    if (y > 356) {
        button(BTN_OK);
    } else if (fabsf(dx) > 36 || fabsf(dy) > 36) {
        button((fabsf(dx) > fabsf(dy)) ? ((dx < 0) ? BTN_LEFT : BTN_RIGHT) : ((dy < 0) ? BTN_UP : BTN_DOWN));
    } else {
        fx_play(FX_GIGGLE);
        s_touched = kode_uptime_ms();
    }
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    uint32_t const  t = ms_since(now, s_since);
    if (s_anim == A_MOVE && t > MOVE_MS) {
        if (s_x == s_star_x && s_y == s_star_y) {
            kode_print("robot: star");
            s_n = s_done = 0;
            s_go         = false;
            fx_play(FX_TADA);
            (void)kode_haptic_play(KODE_HAPTIC_SUCCESS);
            anim(A_PARTY);
        } else {
            s_done++;
            run_next();
        }
    } else if (s_anim == A_BUMP && t > BUMP_MS) {
        s_done++;
        run_next();
    } else if (s_anim == A_PARTY && t > PARTY_MS) {
        s_touched = now;
        new_star();
        anim(A_IDLE);
    } else if (s_anim == A_HMM && t > HMM_MS) {
        anim(A_IDLE);
    }
    if (now - last > 45) {
        last = now;
        return true;
    }
    return false;
}

/* How Beep looks this moment. */
typedef struct {
    float squash; /* 1: as built; less is flat and wide                    */
    float lean;   /* sideways, px at the head                              */
    float lx, ly; /* where the eyes look, -1 to 1                          */
    float arm;    /* 0 down, 1 up; the right one                           */
    float arm2;   /* the left one                                          */
    int   eyes;   /* 0 open, 1 shut, 2 happy arcs, 3 dizzy                 */
    int   mouth;  /* 0 smile, 1 open, 2 small o                            */
    float roll;   /* the wheels                                            */
    gfx_color_t lamp;
} look_t;

static void beep(float x, float y, float k, const look_t *l)
{
    float const h = l->squash, w = 2 - l->squash;
    float const by = y + 22 * k, hy = by - 44 * k * h, hx = x + l->lean * k;

    for (int i = -1; i <= 1; i += 2) { /* wheels */
        float const wx = x + (float)i * 17 * k, a = l->roll;
        gfx_ellipse(wx, y + 38 * k, 10 * k, 10 * k, GFX_GREY);
        gfx_line(wx - 6 * k * cosf(a), y + 38 * k - 6 * k * sinf(a), wx + 6 * k * cosf(a), y + 38 * k + 6 * k * sinf(a), 3 * k, GFX_BLACK);
    }
    for (int i = -1; i <= 1; i += 2) { /* arms */
        float const up = (i < 0) ? l->arm2 : l->arm;
        float const sx = x + (float)i * 24 * k * w, sy = by + 2 * k;
        float const ex = sx + (float)i * 14 * k, ey = sy + (12 - 34 * up) * k;
        gfx_line(sx, sy, ex, ey, 7 * k, GFX_GREY);
        gfx_ellipse(ex, ey, 6 * k, 6 * k, GFX_YELLOW);
    }
    gfx_rrect(x - 25 * k * w, by - 15 * k * h, 50 * k * w, 34 * k, 11 * k, 0x2F9FD0U); /* body */
    gfx_heart(x, by + 3 * k, 7 * k, GFX_CORAL);
    gfx_line(hx, hy - 20 * k * h, hx + l->lean * k * 0.5f, hy - 33 * k * h, 4 * k, GFX_GREY); /* antenna */
    gfx_ellipse(hx + l->lean * k * 0.5f, hy - 36 * k * h, 6 * k, 6 * k, l->lamp);
    gfx_rrect(hx - 32 * k * w, hy - 22 * k * h, 64 * k * w, 46 * k * h, 15 * k, GFX_SKY); /* head */
    gfx_rrect(hx - 26 * k * w, hy - 16 * k * h, 52 * k * w, 34 * k * h, 11 * k, 0x16324AU);
    for (int i = -1; i <= 1; i += 2) {
        float const ex = hx + (float)i * 12 * k + 3 * k * l->lx, ey = hy - 3 * k + 3 * k * l->ly;
        if (l->eyes == 1) {
            gfx_line(ex - 5 * k, ey, ex + 5 * k, ey, 3 * k, GFX_YELLOW);
        } else if (l->eyes == 2) {
            gfx_curve(ex - 6 * k, ey + 3 * k, ex + 6 * k, ey + 3 * k, -8 * k, 3.5f * k, GFX_YELLOW);
        } else if (l->eyes == 3) {
            gfx_line(ex - 4 * k, ey - 4 * k, ex + 4 * k, ey + 4 * k, 3 * k, GFX_YELLOW);
            gfx_line(ex - 4 * k, ey + 4 * k, ex + 4 * k, ey - 4 * k, 3 * k, GFX_YELLOW);
        } else {
            gfx_ellipse(ex, ey, 5.5f * k, 7 * k, GFX_YELLOW);
        }
    }
    if (l->mouth == 0) {
        gfx_curve(hx - 7 * k, hy + 8 * k, hx + 7 * k, hy + 8 * k, 5 * k, 3 * k, GFX_YELLOW);
    } else {
        gfx_ellipse(hx, hy + 10 * k, ((l->mouth == 1) ? 7 : 4) * k, ((l->mouth == 1) ? 5 : 4) * k, GFX_YELLOW);
    }
}

static void arrow(float x, float y, float r, dir_t d, gfx_color_t c)
{
    float const dx = s_dx[d], dy = s_dy[d];
    float const tip[] = { x + r * dx, y + r * dy, x - r * 0.05f * dx + r * 0.75f * dy, y - r * 0.05f * dy + r * 0.75f * dx,
                          x - r * 0.05f * dx - r * 0.75f * dy, y - r * 0.05f * dy - r * 0.75f * dx };
    gfx_line(x - r * 0.8f * dx, y - r * 0.8f * dy, x + r * 0.1f * dx, y + r * 0.1f * dy, r * 0.5f, c);
    gfx_poly(tip, 3, c);
}

static void icon(float cx, float cy)
{
    look_t const l = { .squash = 1, .arm = 1, .lamp = GFX_CORAL };
    beep(cx, cy + 4, 0.95f, &l);
}

/* Waiting: it breathes and blinks, looks at the star, then waves, and after a while it nods off. */
static void waiting(look_t *l, uint32_t now, float *y)
{
    uint32_t const alone = ms_since(now, s_touched);
    float const    f     = (float)now / 1000.0f;
    l->squash = 1 + 0.03f * sinf(f * 3);
    l->lx     = (float)((s_star_x > s_x) - (s_star_x < s_x));
    l->ly     = (float)((s_star_y > s_y) - (s_star_y < s_y));
    l->eyes   = ((now / 150) % 22 == 0) ? 1 : 0;
    if (s_voice == VOICE_LISTEN) {
        l->lean = 5; /* all ears */
        l->lx = l->ly = 0;
    } else if (alone > 25000) {
        l->eyes   = 1;
        l->mouth  = 2;
        l->squash = 0.95f + 0.05f * sinf(f * 1.5f);
        l->lean   = 4;
        l->lamp   = GFX_GREY;
    } else if (alone > 6000 && alone % 6000 < 1500) {
        l->arm   = 0.85f + 0.3f * sinf(f * 14);
        l->mouth = 1;
        l->lx = l->ly = 0;
        *y -= 5 * fabsf(sinf(f * 7));
    }
}

static void draw(uint32_t now)
{
    float const t = (float)ms_since(now, s_since), f = (float)now / 1000.0f;
    float       x = LEFT_X + CELL * (float)s_x, y = TOP_Y + CELL * (float)s_y;
    look_t      l = { .squash = 1, .lamp = ((now / 500) & 1U) ? GFX_CORAL : 0xFFB3A8U };

    for (int j = 0; j < SIDE; j++) {
        for (int i = 0; i < SIDE; i++) {
            gfx_rrect(LEFT_X + CELL * (float)i - 48, TOP_Y + CELL * (float)j - 48, 96, 96, 20, ((i + j) & 1) ? 0x1D2740U : 0x26324FU);
        }
    }
    if (s_anim != A_PARTY) {
        gfx_star(LEFT_X + CELL * (float)s_star_x, TOP_Y + CELL * (float)s_star_y, 30 + 3 * sinf(f * 4), GFX_YELLOW);
    }

    switch (s_anim) {
    case A_MOVE: { /* a hop: crouch, fly, land */
        float const u = fminf(t / MOVE_MS, 1), s = u * u * (3 - 2 * u);
        x -= CELL * (float)s_dx[s_way] * (1 - s);
        y -= CELL * (float)s_dy[s_way] * (1 - s) + 16 * sinf(3.1416f * u);
        l.squash = 1 + 0.16f * sinf(3.1416f * u) - 0.22f * expf(-u * 14) - 0.22f * expf(-(1 - u) * 14);
        l.lean   = 9 * (float)s_dx[s_way] * sinf(3.1416f * u);
        l.lx     = s_dx[s_way];
        l.ly     = s_dy[s_way];
        l.roll   = 9 * u;
        l.arm = l.arm2 = 0.7f * sinf(3.1416f * u);
        l.mouth        = 1;
        break;
    }
    case A_BUMP: { /* into the edge, squashed, back, dizzy */
        float const u = t / BUMP_MS, out = 13 * sinf(3.1416f * fminf(u * 2.5f, 1));
        x += out * (float)s_dx[s_way];
        y += out * (float)s_dy[s_way];
        l.squash = 1 - 0.25f * sinf(3.1416f * fminf(u * 2.5f, 1)) + 0.08f * sinf(u * 30) * expf(-u * 3);
        l.lean   = 8 * sinf(u * 25) * expf(-u * 3);
        l.eyes   = 3;
        l.mouth  = 2;
        break;
    }
    case A_PARTY: { /* a dance under the star */
        float const u = t / PARTY_MS;
        y -= 14 * fabsf(sinf(f * 9));
        l.squash = 1 + 0.12f * sinf(f * 18);
        l.lean   = 9 * sinf(f * 9);
        l.arm    = 1 + 0.2f * sinf(f * 18);
        l.arm2   = 1 - 0.2f * sinf(f * 18);
        l.eyes   = 2;
        l.mouth  = 1;
        l.roll   = f * 12;
        l.lamp   = ((now / 120) & 1U) ? GFX_YELLOW : GFX_PINK;
        for (int i = 0; i < 9; i++) {
            float const a = (float)i * 0.698f + f, r = 34 + 62 * fminf(u * 2.5f, 1);
            gfx_star(x + r * cosf(a), y + r * sinf(a), 11 - 5 * u, (i % 3) ? GFX_YELLOW : GFX_PINK);
        }
        break;
    }
    case A_HMM: /* a shrug, a look around */
        l.lx     = sinf(t * 0.006f);
        l.lean   = 5 * sinf(t * 0.006f);
        l.arm = l.arm2 = 0.45f;
        l.mouth        = 2;
        break;
    case A_IDLE:
    default:
        waiting(&l, now, &y);
        break;
    }
    beep(x, y, 0.92f, &l);
    if (s_anim == A_BUMP) {
        for (int i = 0; i < 3; i++) {
            float const a = f * 6 + (float)i * 2.094f;
            gfx_star(x + 34 * cosf(a), y - 48 + 8 * sinf(a), 7, GFX_YELLOW);
        }
    } else if (s_anim == A_IDLE && ms_since(now, s_touched) > 25000 && s_voice != VOICE_LISTEN) {
        gfx_text(&gfx_font_body, (int)x + 40, (int)y - 62 - (int)(4 * sinf(f * 2)), 40, "z", GFX_LILAC);
    }

    if (s_voice != VOICE_IDLE && s_voice != VOICE_ERROR) {
        return;
    }
    if (!s_plan) {
        for (int d = 0; d < 4; d++) {
            arrow(205 + 34 * (float)s_dx[d], 412 + 30 * (float)s_dy[d], 14, (dir_t)d, GFX_MINT);
        }
        return;
    }
    float const wiggle = (ms_since(now, s_full) < 500) ? 6 * sinf((float)now * 0.05f) : 0;
    for (int i = 0; i < PLAN; i++) {
        float const px = 106 + 66 * (float)i + wiggle;
        bool const  on = s_go && i == s_done;
        gfx_rrect(px - 29, 383, 58, 58, 15, on ? GFX_YELLOW : GFX_PANEL);
        if (i < s_n) {
            arrow(px, 412, 18, s_steps[i], on ? GFX_BLACK : GFX_MINT);
        }
    }
    float const pulse = (s_n > 0 && !s_go) ? 3 * sinf(f * 6) : 0;
    float const play[] = { 298, 394, 298, 430, 326, 412 };
    gfx_ellipse(308, 412, 32 + pulse, 32 + pulse, (s_n > 0) ? 0x2F7BFFU : GFX_PANEL); /* blue, as the button that does it */
    gfx_poly(play, 3, GFX_WHITE);
}

const pal_app_t app_robot = {
    .id = "robot", .title = "Robot", .color = 0x5B6CE0U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_robot, .close = &close_robot, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
