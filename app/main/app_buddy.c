/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_buddy.c
 * @brief The talking face: it listens, thinks, answers a small child and shows how it feels.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kode.h"

#define MOODS "happy, excited, curious, silly, surprised, love, sleepy, sad, thinking"

typedef enum { M_HAPPY, M_EXCITED, M_CURIOUS, M_SILLY, M_SURPRISED, M_LOVE, M_SLEEPY, M_SAD, M_THINKING, M_COUNT } mood_t;

static const char *const s_mood_name[M_COUNT] = { "happy", "excited", "curious", "silly", "surprised",
                                                  "love", "sleepy", "sad", "thinking" };

static mood_t      s_mood;
static pal_voice_t s_voice;
static uint32_t    s_giggle; /* when the tickle ends */
static uint32_t    s_blink;  /* when the next blink starts */
static uint32_t    s_calm;   /* when it goes back to happy */

static bool set_mood(const char *name)
{
    for (int i = 0; i < M_COUNT; i++) {
        if (0 == strcmp(name, s_mood_name[i])) {
            s_mood = (mood_t)i;
            s_calm = kode_uptime_ms() + 12000;
            kode_print("buddy: face %s", name);
            shell_redraw();
            return true;
        }
    }
    return false;
}

static void voice(pal_voice_t v, const char *mood)
{
    s_voice = v;
    if (v == VOICE_LISTEN) {
        (void)set_mood("curious");
    } else if (v == VOICE_THINK) {
        (void)set_mood("thinking");
    } else if (NULL != mood && !set_mood(mood) && v == VOICE_SPEAK) {
        (void)set_mood("happy");
    }
}

static const pal_action_t s_actions[] = {
    { "face", "Show a feeling on Pip's face without speaking.",
      "{\"mood\":{\"type\":\"string\",\"enum\":[\"happy\",\"excited\",\"curious\",\"silly\",\"surprised\",\"love\",\"sleepy\",\"sad\",\"thinking\"]}}",
      "[\"mood\"]", false },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    cJSON const *const m = cJSON_GetObjectItem(args, "mood");
    (void)name;
    if (!cJSON_IsString(m) || !set_mood(m->valuestring)) {
        strlcpy(out, "mood is one of " MOODS, cap);
        return false;
    }
    (void)snprintf(out, cap, "The face is %s.", m->valuestring);
    return true;
}

static void state(cJSON *o) { cJSON_AddStringToObject(o, "face", s_mood_name[s_mood]); }

static void tickle(void)
{
    s_giggle = kode_uptime_ms() + 1500;
    (void)kode_haptic_play(KODE_HAPTIC_DOUBLE);
    shell_redraw();
}

static void tap(int x, int y) { (void)x; (void)y; tickle(); }
static void button(pal_btn_t b)
{
    if (b == BTN_OK) {
        tickle();
    } else {
        (void)set_mood(s_mood_name[(s_mood + ((b == BTN_LEFT || b == BTN_UP) ? M_COUNT - 1 : 1)) % M_COUNT]);
    }
}

static void open_face(void)
{
    s_mood  = M_HAPPY;
    s_blink = kode_uptime_ms() + 2000;
}

static bool tick(uint32_t now)
{
    if (s_voice == VOICE_IDLE && s_mood != M_HAPPY && (int32_t)(now - s_calm) > 0) {
        s_mood = M_HAPPY;
    }
    return true; /* it breathes, so every frame is new */
}

static void eye(float x, float y, mood_t m, float side, float shut, uint32_t now)
{
    float const look = (m == M_THINKING) ? 14 : (m == M_CURIOUS) ? side * 2 + 5 : 0;
    if (m == M_LOVE) {
        gfx_heart(x, y, 40 + 3 * sinf((float)now * 0.008f), GFX_CORAL);
        return;
    }
    if (m == M_SILLY && side > 0) { /* a wink */
        gfx_curve(x - 32, y + 8, x + 32, y + 8, -22, 13, GFX_WHITE);
        return;
    }
    if (m == M_EXCITED) {
        gfx_star(x, y, 48 + 4 * sinf((float)now * 0.012f), GFX_YELLOW);
        return;
    }
    if (m == M_SLEEPY) {
        gfx_curve(x - 32, y + 4, x + 32, y + 4, 18, 12, GFX_WHITE);
        return;
    }
    float const big = (m == M_SURPRISED) ? 1.18f : (m == M_CURIOUS && side > 0) ? 1.12f : 1.0f;
    float const ry  = fmaxf(50 * big * (1 - shut), 5);
    gfx_ellipse(x, y, 38 * big, ry, GFX_WHITE);
    if (shut < 0.6f) {
        float const py = (m == M_THINKING) ? -16 : (m == M_SAD) ? 10 : 2;
        gfx_ellipse(x + look, y + py, 23, 27 * (1 - shut), 0x1B2A49U);
        gfx_ellipse(x + look + 8, y + py - 10, 8, 8 * (1 - shut), GFX_WHITE);
        gfx_ellipse(x + look - 7, y + py + 9, 4, 4 * (1 - shut), GFX_WHITE);
    }
    if (m == M_SAD) {
        gfx_line(x - 30, y - 56 + ((side > 0) ? -14 : 0), x + 30, y - 56 + ((side > 0) ? 0 : -14), 9, GFX_SKY);
    }
}

static void mouth(float x, float y, mood_t m, float open)
{
    if (open > 0.06f) { /* it talks: as wide open as it is loud */
        gfx_ellipse(x, y + 6, 40 - 8 * open, 10 + 34 * open, 0x8C2F48U);
        gfx_ellipse(x, y + 12 + 20 * open, 22, 6 + 10 * open, GFX_PINK);
        return;
    }
    switch (m) {
    case M_SURPRISED:
        gfx_ellipse(x, y + 8, 20, 26, 0x8C2F48U);
        break;
    case M_SAD:
        gfx_curve(x - 36, y + 18, x + 36, y + 18, -20, 11, GFX_WHITE);
        break;
    case M_THINKING:
        gfx_line(x - 8, y + 6, x + 34, y, 11, GFX_WHITE);
        break;
    case M_SLEEPY:
        gfx_ellipse(x, y + 8, 14, 11, 0x8C2F48U);
        break;
    case M_SILLY:
        gfx_curve(x - 44, y - 4, x + 44, y - 4, 26, 12, GFX_WHITE);
        gfx_rrect(x + 2, y + 14, 34, 36, 16, GFX_PINK);
        break;
    case M_EXCITED:
    case M_LOVE: {
        float p[28];
        for (int i = 0; i < 14; i++) {
            float const a = (float)i * 3.1416f / 13;
            p[2 * i]      = x - 50 * cosf(a);
            p[2 * i + 1]  = y - 8 + 46 * sinf(a);
        }
        gfx_poly(p, 14, 0x8C2F48U);
        gfx_ellipse(x, y + 26, 24, 9, GFX_PINK);
        break;
    }
    default:
        gfx_curve(x - 46, y - 4, x + 46, y - 4, 32, 12, GFX_WHITE);
        break;
    }
}

static void draw(uint32_t now)
{
    bool const   tickled = (int32_t)(s_giggle - now) > 0;
    mood_t const m       = tickled ? M_SILLY : s_mood;
    float const  bob     = 5 * sinf((float)now * ((m == M_EXCITED || tickled) ? 0.014f : 0.0025f));
    float const  sway    = tickled ? 6 * sinf((float)now * 0.04f) : 0;
    float const  cx = 205 + sway, cy = 216 + bob;
    float        shut = 0;

    if ((int32_t)(now - s_blink) >= 0) {
        float const t = (float)(now - s_blink) / 90.0f;
        shut          = (t < 1) ? t : (t < 2) ? 2 - t : 0;
        if (t >= 2) {
            s_blink = now + 1800 + (now * 7919U) % 2600U;
        }
    }
    /* the head, two small ears and a light that shows it listens */
    gfx_line(cx, cy - 128, cx, cy - 160, 8, 0x3D74C9U);
    gfx_ellipse(cx, cy - 166, 13, 13, (s_voice == VOICE_LISTEN) ? GFX_CORAL : (s_voice == VOICE_THINK) ? GFX_YELLOW : GFX_MINT);
    gfx_rrect(cx - 178, cy - 36, 30, 76, 15, 0x3D74C9U);
    gfx_rrect(cx + 148, cy - 36, 30, 76, 15, 0x3D74C9U);
    gfx_rrect(cx - 160, cy - 130, 320, 268, 108, GFX_SKY);

    eye(cx - 66, cy - 26, m, -1, shut, now);
    eye(cx + 66, cy - 26, m, 1, shut, now);
    gfx_ellipse(cx - 114, cy + 48, 22, 14, GFX_PINK);
    gfx_ellipse(cx + 114, cy + 48, 22, 14, GFX_PINK);
    mouth(cx, cy + 66, m, (s_voice == VOICE_SPEAK) ? (float)audio_level() / 100.0f : 0);

    if (m == M_SLEEPY) {
        gfx_text(&gfx_font_title, 330, 40 + (int)bob, 60, "Z", GFX_LILAC);
        gfx_text(&gfx_font_body, 300, 74 + (int)bob, 60, "z", GFX_LILAC);
    }
    if (m == M_THINKING) {
        for (int i = 0; i < 3; i++) {
            gfx_ellipse(292 + (float)i * 18, 58 - (float)i * 4, 5, 5, ((now / 300) % 3 == (uint32_t)i) ? GFX_YELLOW : GFX_GREY);
        }
    }
    if (s_voice == VOICE_IDLE) {
        gfx_ellipse(118, 441, 10, 10, GFX_SKY);
        gfx_text(&gfx_font_body, 215, 425, 220, "Hold to talk", GFX_GREY);
    }
}

static void icon(float cx, float cy)
{
    gfx_ellipse(cx - 24, cy - 4, 15, 20, GFX_WHITE);
    gfx_ellipse(cx + 24, cy - 4, 15, 20, GFX_WHITE);
    gfx_ellipse(cx - 21, cy - 2, 8, 11, 0x1B2A49U);
    gfx_ellipse(cx + 27, cy - 2, 8, 11, 0x1B2A49U);
    gfx_curve(cx - 20, cy + 24, cx + 20, cy + 24, 12, 7, GFX_WHITE);
}

const pal_app_t app_buddy = {
    .id = "buddy", .title = "Pip", .color = GFX_SKY,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_face, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .voice = &voice,
};
