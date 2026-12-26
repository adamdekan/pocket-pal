/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_phone.c
 * @brief The toy phone: a short pretend chat with a firefighter, a farmer or Santa.
 *
 * It says "Pretend" on the glass all the time. The gateway plays the part,
 * under the same rules as Pip, and ends a call that goes on too long.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kode.h"

static const struct {
    const char *id;
    const char *title;
    const char *hello;
} s_who[] = {
    { "firefighter", "Firefighter", "Hello! This is your pretend firefighter. I am washing my big red truck. What are you playing today?" },
    { "farmer", "Farmer", "Hello there! This is your pretend farmer. My cows just had breakfast. Which animal do you like?" },
    { "santa", "Santa", "Ho ho ho! This is your pretend Santa. The reindeer are eating carrots. How are you today?" },
};
#define N_WHO ((int)(sizeof(s_who) / sizeof(s_who[0])))

typedef enum { P_PICK, P_RING, P_CALL } phase_t;

static int         s_at;
static phase_t     s_phase;
static pal_voice_t s_voice;

static void hang_up(void)
{
    if (s_phase != P_PICK) {
        kode_print("phone: hung up");
        s_phase = P_PICK;
        voice_hush();
        shell_redraw();
    }
}

static void call(int i)
{
    s_at    = i;
    s_phase = P_RING;
    kode_print("phone: call %s", s_who[i].id);
    voice_hush();
    fx_play(FX_RING);
    voice_narrate_as(s_who[i].id, s_who[i].hello); /* after the ringing, or after the agent's answer */
    shell_redraw();
}

static const pal_action_t s_actions[] = {
    { "call", "Start a pretend phone call. The person on the toy phone then talks, not you.",
      "{\"who\":{\"type\":\"string\",\"enum\":[\"firefighter\",\"farmer\",\"santa\"]}}", "[\"who\"]", true },
    { "end", "Hang up the toy phone.", "{}", "[]", false },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "end")) {
        hang_up();
        strlcpy(out, "The call has ended. Say a short goodbye.", cap);
        return true;
    }
    cJSON const *const w = cJSON_GetObjectItem(args, "who");
    for (int i = 0; cJSON_IsString(w) && i < N_WHO; i++) {
        if (0 == strcmp(w->valuestring, s_who[i].id)) {
            call(i);
            (void)snprintf(out, cap, "The toy phone is ringing for the %s. Say only: Ring ring!", s_who[i].id);
            return true;
        }
    }
    strlcpy(out, "who is firefighter, farmer or santa", cap);
    return false;
}

static void state(cJSON *o) { cJSON_AddStringToObject(o, "calling", (s_phase == P_PICK) ? "nobody" : s_who[s_at].id); }

static void button(pal_btn_t b)
{
    if (b == BTN_OK) {
        if (s_phase == P_PICK) {
            call(s_at);
        } else {
            hang_up();
        }
    } else if (s_phase == P_PICK) {
        s_at = (s_at + ((b == BTN_RIGHT || b == BTN_DOWN) ? 1 : N_WHO - 1)) % N_WHO;
        shell_redraw();
    }
}

static void tap(int x, int y)
{
    button((s_phase != P_PICK) ? ((y > 340) ? BTN_OK : BTN_UP) : (x < 70) ? BTN_LEFT : (x > 340) ? BTN_RIGHT : BTN_OK);
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
    if (v == VOICE_SPEAK && s_phase == P_RING && !shell_agent_acting()) {
        s_phase = P_CALL;
    }
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    if (s_phase == P_RING && s_voice == VOICE_ERROR) {
        s_phase = P_PICK; /* nobody can answer without the gateway */
    }
    if (now - last > 60) {
        last = now;
        return true;
    }
    return false;
}

#define SKIN 0xFFD7B5U
#define DARK 0x3A2418U

static void person(int who, float x, float y, float k, float open)
{
    if (who == 2) { /* the beard is behind the face, the hat over it */
        gfx_ellipse(x, y + 46 * k, 82 * k, 66 * k, GFX_WHITE);
    }
    gfx_ellipse(x, y, 74 * k, 74 * k, SKIN);
    for (int i = -1; i <= 1; i += 2) {
        gfx_ellipse(x + (float)i * 27 * k, y - 4 * k, 8 * k, 11 * k, DARK);
        gfx_ellipse(x + (float)i * 46 * k, y + 20 * k, 13 * k, 9 * k, 0xFFB0A0U);
    }
    if (who == 0) {
        float const badge[] = { x - 18 * k, y - 84 * k, x + 18 * k, y - 84 * k, x, y - 50 * k };
        gfx_ellipse(x, y - 58 * k, 72 * k, 46 * k, 0xE23B3BU);
        gfx_rrect(x - 96 * k, y - 46 * k, 192 * k, 20 * k, 10 * k, 0xB52A2AU);
        gfx_poly(badge, 3, GFX_YELLOW);
    } else if (who == 1) {
        gfx_ellipse(x, y - 62 * k, 52 * k, 40 * k, 0xE8C35AU);
        gfx_rrect(x - 52 * k, y - 60 * k, 104 * k, 14 * k, 4 * k, 0xB5523AU);
        gfx_ellipse(x, y - 42 * k, 108 * k, 15 * k, 0xE8C35AU);
    } else {
        float const hat[] = { x - 70 * k, y - 46 * k, x + 70 * k, y - 46 * k, x + 34 * k, y - 118 * k };
        gfx_poly(hat, 3, 0xE23B3BU);
        gfx_rrect(x - 82 * k, y - 60 * k, 164 * k, 28 * k, 14 * k, GFX_WHITE);
        gfx_ellipse(x + 40 * k, y - 118 * k, 17 * k, 17 * k, GFX_WHITE);
        gfx_ellipse(x - 20 * k, y + 32 * k, 26 * k, 13 * k, GFX_WHITE);
        gfx_ellipse(x + 20 * k, y + 32 * k, 26 * k, 13 * k, GFX_WHITE);
    }
    gfx_ellipse(x, y + 14 * k, 10 * k, 8 * k, 0xF2B48CU);
    if (open > 0.05f) {
        gfx_ellipse(x, y + 46 * k, 18 * k, (5 + 14 * open) * k, 0x8C2F48U);
    } else {
        gfx_curve(x - 20 * k, y + 40 * k, x + 20 * k, y + 40 * k, 12 * k, 7 * k, 0x8C2F48U);
    }
}

static void handset(float x, float y, float k, gfx_color_t c, float lean)
{
    float const dx = 26 * k * cosf(lean), dy = 26 * k * sinf(lean);
    gfx_line(x - dx, y - dy, x + dx, y + dy, 13 * k, c);
    gfx_line(x - dx, y - dy, x - dx - dy * 0.5f, y - dy + dx * 0.5f, 19 * k, c);
    gfx_line(x + dx, y + dy, x + dx - dy * 0.5f, y + dy + dx * 0.5f, 19 * k, c);
}

static void icon(float cx, float cy)
{
    handset(cx, cy - 8, 1.25f, GFX_WHITE, 0);
    gfx_rrect(cx - 26, cy + 6, 52, 30, 10, GFX_WHITE);
    gfx_ellipse(cx, cy + 21, 9, 9, app_phone.color);
}

static void draw(uint32_t now)
{
    float const shake = (s_phase == P_RING) ? 5 * sinf((float)now * 0.05f) : 0;
    gfx_text(&gfx_font_small, 205, 26, 220, (s_phase == P_PICK) ? "Pretend phone" : "Pretend call", GFX_GREY);
    person(s_at, 205 + shake, (s_at == 2) ? 192 : 186, (s_at == 2) ? 0.95f : 1.05f, (s_phase == P_CALL && s_voice == VOICE_SPEAK) ? (float)audio_level() / 100.0f : 0);
    gfx_text(&gfx_font_title, 205, 304, 330, s_who[s_at].title, GFX_WHITE);
    if (s_voice != VOICE_IDLE) {
        return;
    }
    if (s_phase == P_PICK) {
        float const l[] = { 34, 190, 54, 170, 54, 210 }, r[] = { 376, 190, 356, 170, 356, 210 };
        gfx_poly(l, 3, GFX_WHITE);
        gfx_poly(r, 3, GFX_WHITE);
        gfx_ellipse(205, 402, 42, 42, 0x3DBB6CU);
        handset(205, 396, 0.8f, GFX_WHITE, -0.7f);
    } else {
        gfx_ellipse(205, 392, 38, 38, 0xE23B3BU);
        handset(205, 384, 0.72f, GFX_WHITE, 0);
        gfx_text(&gfx_font_small, 205, 438, 220, (s_phase == P_RING) ? "Ringing" : "Hold blue to talk", GFX_GREY);
    }
}

const pal_app_t app_phone = {
    .id = "phone", .title = "Phone", .color = GFX_PINK,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .close = &hang_up, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
