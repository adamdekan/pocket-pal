/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_routine.c
 * @brief The picture routine: teeth, pyjamas, bed, one picture a step.
 *
 * A PNG at sd/pal/routine/1.png, 2.png or 3.png, at most 330 by 280 px, takes
 * the place of a drawing, so a family can use its own photos.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kode.h"

#define DONE N_STEPS /* the step after the last: the stars */

typedef struct {
    const char *title;
    const char *say;
    void (*draw)(uint32_t now);
} step_t;

static void draw_teeth(uint32_t now)
{
    float const s = 16 * sinf((float)now * 0.008f);
    /* a tooth that smiles */
    gfx_rrect(110, 110, 150, 130, 56, GFX_WHITE);
    gfx_rrect(118, 180, 50, 100, 24, GFX_WHITE);
    gfx_rrect(202, 180, 50, 100, 24, GFX_WHITE);
    gfx_ellipse(158, 168, 8, 11, 0x1B2A49U);
    gfx_ellipse(212, 168, 8, 11, 0x1B2A49U);
    gfx_curve(165, 194, 205, 194, 14, 7, GFX_CORAL);
    /* the brush, going up and down */
    gfx_line(292, 150 + s, 292, 316 + s, 20, GFX_MINT);
    gfx_rrect(250, 128 + s, 52, 58, 10, GFX_MINT);
    for (int i = 0; i < 4; i++) {
        gfx_line(254, 137 + s + (float)i * 13, 234, 137 + s + (float)i * 13, 8, GFX_SKY);
    }
    gfx_ellipse(228, 122 + s * 0.4f, 11, 11, 0xBFE6FFU);
    gfx_ellipse(212, 104 + s * 0.6f, 7, 7, 0xBFE6FFU);
    gfx_ellipse(238, 98 - s * 0.3f, 8, 8, 0xBFE6FFU);
}

static void draw_pyjamas(uint32_t now)
{
    (void)now;
    static const float shirt[] = { 160, 88, 250, 88, 322, 132, 298, 178, 262, 160, 262, 222, 148, 222, 148, 160, 112, 178, 88, 132 };
    static const float legs[]  = { 150, 232, 260, 232, 272, 334, 220, 334, 205, 270, 190, 334, 138, 334 };
    gfx_poly(shirt, 10, GFX_LILAC);
    gfx_poly(legs, 7, GFX_LILAC);
    gfx_curve(180, 86, 230, 86, 18, 8, GFX_WHITE);
    for (int i = 0; i < 3; i++) {
        gfx_ellipse(205, 126 + (float)i * 32, 6, 6, GFX_WHITE);
    }
    gfx_star(172, 142, 14, GFX_YELLOW);
    gfx_star(238, 182, 14, GFX_YELLOW);
    gfx_star(120, 140, 11, GFX_YELLOW);
    gfx_star(290, 144, 11, GFX_YELLOW);
    gfx_star(168, 292, 12, GFX_YELLOW);
    gfx_star(242, 296, 12, GFX_YELLOW);
}

static void moon(float x, float y, float r, gfx_color_t bg)
{
    gfx_ellipse(x, y, r, r, GFX_YELLOW);
    gfx_ellipse(x + r * 0.45f, y - r * 0.2f, r * 0.85f, r * 0.85f, bg);
}

static void draw_bed(uint32_t now)
{
    float const tw = 2 * sinf((float)now * 0.004f);
    moon(118, 118, 32, GFX_BLACK);
    gfx_star(210, 104, 12 + tw, GFX_YELLOW);
    gfx_star(286, 134, 9 - tw, GFX_YELLOW);
    gfx_rrect(64, 168, 24, 160, 10, 0xB5794AU);
    gfx_rrect(322, 230, 22, 98, 10, 0xB5794AU);
    gfx_rrect(76, 262, 256, 40, 12, 0xD79A66U);
    gfx_rrect(92, 204, 92, 60, 26, GFX_WHITE);
    gfx_ellipse(152, 214, 30, 28, 0xFFD7B5U); /* somebody sleeps already */
    gfx_curve(136, 214, 148, 214, 5, 4, 0x1B2A49U);
    gfx_curve(158, 214, 170, 214, 5, 4, 0x1B2A49U);
    gfx_curve(146, 225, 160, 225, 4, 4, GFX_CORAL);
    gfx_rrect(134, 232, 196, 54, 22, GFX_SKY);
    for (int i = 0; i < 4; i++) {
        gfx_ellipse(164 + (float)i * 44, 260, 8, 8, GFX_WHITE);
    }
}

static const step_t s_steps[] = {
    { "Brush teeth", "Time to brush your teeth! Up and down, round and round.", &draw_teeth },
    { "Pyjamas on", "Now put on your cosy pyjamas.", &draw_pyjamas },
    { "Into bed", "Hop into bed and snuggle up.", &draw_bed },
};
#define N_STEPS ((int)(sizeof(s_steps) / sizeof(s_steps[0])))

static int  s_step;
static bool s_photo;

static void to(int step)
{
    char p[40];
    s_step = (step < 0) ? 0 : (step > DONE) ? DONE : step;
    (void)snprintf(p, sizeof(p), "sd/pal/routine/%d.png", s_step + 1);
    s_photo = s_step < DONE && kode_file_exists(p);
    kode_print("routine: step %d %s", s_step + 1, (s_step < DONE) ? s_steps[s_step].title : "all done");
    (void)kode_haptic_play((s_step < DONE) ? KODE_HAPTIC_CLICK : KODE_HAPTIC_SUCCESS);
    voice_hush();
    if (!shell_agent_acting()) { /* the agent says it in its own answer */
        voice_narrate((s_step < DONE) ? s_steps[s_step].say : "All done! Well done, you!");
    }
    shell_redraw();
}

static const pal_action_t s_actions[] = {
    { "start", "Open or start the bedtime routine. Use this one when the child asks for the routine or for bedtime.", "{}", "[]", true },
    { "next", "Only while the routine is on screen: the child has finished this step, show the next picture.", "{}", "[]", true },
    { "back", "Go back one step.", "{}", "[]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    (void)args;
    to((0 == strcmp(name, "start")) ? 0 : (0 == strcmp(name, "next")) ? s_step + 1 : s_step - 1);
    if (s_step < DONE) {
        (void)snprintf(out, cap, "Step %d of %d is on the screen: %s. Tell the child: %s", s_step + 1, N_STEPS,
                       s_steps[s_step].title, s_steps[s_step].say);
    } else {
        strlcpy(out, "Every step is done. Praise the child.", cap);
    }
    return true;
}

static void state(cJSON *o)
{
    cJSON_AddStringToObject(o, "step", (s_step < DONE) ? s_steps[s_step].title : "all done");
}

/* Opened by hand, it says its step; opened by the agent, the agent does. */
static void open_routine(void)
{
    if (!shell_agent_acting()) {
        to(s_step);
    }
}

static void close_routine(void)
{
    if (s_step >= DONE) {
        s_step = 0; /* tomorrow it starts anew */
    }
    voice_hush();
}

static void button(pal_btn_t b)
{
    if (b == BTN_LEFT || b == BTN_UP) {
        to(s_step - 1);
    } else {
        to((s_step >= DONE) ? 0 : s_step + 1);
    }
}

static void tap(int x, int y)
{
    (void)y;
    button((x < 100) ? BTN_LEFT : BTN_OK);
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    if (!s_photo && now - last > 70) { /* a photo stands still */
        last = now;
        return true;
    }
    return false;
}

static void draw(uint32_t now)
{
    if (s_step >= DONE) {
        for (int i = 0; i < 12; i++) {
            float const a = (float)i * 0.5236f + (float)now * 0.0006f, r = 118 + 14 * sinf((float)now * 0.003f + (float)i);
            gfx_star(205 + r * cosf(a), 172 + r * 0.92f * sinf(a), (i % 2) ? 18 : 12, (i % 3) ? GFX_YELLOW : GFX_PINK);
        }
        gfx_star(205, 172, 74 + 4 * sinf((float)now * 0.006f), GFX_YELLOW);
        gfx_ellipse(186, 166, 6, 9, 0x1B2A49U);
        gfx_ellipse(224, 166, 6, 9, 0x1B2A49U);
        gfx_curve(186, 186, 224, 186, 14, 6, 0x1B2A49U);
        gfx_text(&gfx_font_title, 205, 318, 340, "All done!", GFX_WHITE);
        return;
    }
    gfx_text(&gfx_font_title, 205, 28, 240, s_steps[s_step].title, GFX_WHITE);
    if (!s_photo) {
        s_steps[s_step].draw(now);
    }
    for (int i = 0; i < N_STEPS; i++) {
        float const x = 205 + ((float)i - (float)(N_STEPS - 1) / 2) * 54;
        if (i < s_step) {
            gfx_star(x, 384, 20, GFX_YELLOW);
        } else {
            gfx_ellipse(x, 384, (i == s_step) ? 13 : 8, (i == s_step) ? 13 : 8, (i == s_step) ? GFX_MINT : GFX_GREY);
        }
    }
}

/* The family's own picture goes on the glass over the frame. */
static void photo(uint32_t c)
{
    char p[40];
    if (s_photo) {
        (void)snprintf(p, sizeof(p), "sd/pal/routine/%d.png", s_step + 1);
        if (!kode_draw_png(c, 40, 84, p)) {
            kode_print("routine: %s", kode_error());
            s_photo = false;
        }
    }
}

static void icon(float cx, float cy)
{
    moon(cx - 14, cy, 34, app_routine.color);
    gfx_star(cx + 36, cy - 20, 13, GFX_WHITE);
    gfx_star(cx + 26, cy + 16, 9, GFX_WHITE);
}

const pal_app_t app_routine = {
    .id = "routine", .title = "Bedtime", .color = GFX_LILAC,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_routine, .close = &close_routine, .tick = &tick, .draw = &draw, .button = &button,
    .tap = &tap, .act = &act, .state = &state, .photo = &photo,
};
