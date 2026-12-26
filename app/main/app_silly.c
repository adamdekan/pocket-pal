/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_silly.c
 * @brief Silly voices: hold the glass and talk, let go and a mouse, a robot or a giant says it.
 *
 * It needs no network. The recording is in PSRAM only and is wiped when the
 * app leaves the glass.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kode.h"

#define RATE  16000.0f
#define GRAIN 640.0f /* 40 ms */

/* Pitch times r, at the same length: two readers that slide through a short delay and fade into each other. */
static int16_t *pitch(const int16_t *in, uint32_t n, float r)
{
    int16_t *const out = malloc(n * sizeof(int16_t));
    float          p   = 0;
    for (uint32_t i = 0; NULL != out && i < n; i++) {
        float sum = 0;
        for (int k = 0; k < 2; k++) {
            float const q  = p + 0.5f * (float)k;
            float const u  = q - floorf(q);
            float const at = (float)i - u * GRAIN;
            if (at >= 1) {
                uint32_t const j = (uint32_t)at;
                float const    f = at - (float)j;
                uint32_t const m = (j + 1 < n) ? j + 1 : j;
                sum += (1 - fabsf(2 * u - 1)) * ((float)in[j] * (1 - f) + (float)in[m] * f);
            }
        }
        out[i] = (int16_t)fmaxf(-32767, fminf(32767, sum * 1.3f));
        p += (1 - r) / GRAIN;
        p -= floorf(p);
    }
    return out;
}

static int16_t *mouse(const int16_t *in, uint32_t n) { return pitch(in, n, 1.75f); }
static int16_t *giant(const int16_t *in, uint32_t n) { return pitch(in, n, 0.62f); }

static int16_t *robot(const int16_t *in, uint32_t n)
{
    int16_t *const out = malloc(n * sizeof(int16_t));
    for (uint32_t i = 0; NULL != out && i < n; i++) {
        float const ring = sinf(6.2832f * 90 * (float)i / RATE);
        float const echo = (i >= 128) ? (float)in[i - 128] : 0; /* 8 ms: a tin can */
        out[i]           = (int16_t)fmaxf(-32767, fminf(32767, ((float)in[i] + 0.7f * echo) * ring * 1.4f));
    }
    return out;
}

static const struct {
    const char   *id;
    const char   *title;
    voice_twist_t twist;
    gfx_color_t   color;
} s_who[] = { { "mouse", "Mouse", &mouse, 0xB9BCC8U }, { "robot", "Robot", &robot, GFX_SKY }, { "giant", "Giant", &giant, 0x7CC36AU } };
#define N_WHO ((int)(sizeof(s_who) / sizeof(s_who[0])))

static int         s_at;
static pal_voice_t s_voice;
static bool        s_down;

static void pick(int i)
{
    s_at = (i + N_WHO) % N_WHO;
    kode_print("silly: %s", s_who[s_at].id);
    if (voice_silly_have() && !shell_agent_acting()) {
        voice_silly_again(s_who[s_at].twist); /* the same words, in the new voice */
    }
    shell_redraw();
}

static const pal_action_t s_actions[] = {
    { "pick", "Turn the child's own voice into a mouse, a robot or a giant. Use it when the child wants to talk or sound like one, or wants a silly voice.",
      "{\"who\":{\"type\":\"string\",\"enum\":[\"mouse\",\"robot\",\"giant\"]}}", "[\"who\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    cJSON const *const w = cJSON_GetObjectItem(args, "who");
    (void)name;
    for (int i = 0; cJSON_IsString(w) && i < N_WHO; i++) {
        if (0 == strcmp(w->valuestring, s_who[i].id)) {
            pick(i);
            (void)snprintf(out, cap, "The %s is ready. Tell the child: hold the screen, talk, then let go.", s_who[i].id);
            return true;
        }
    }
    strlcpy(out, "who is mouse, robot or giant", cap);
    return false;
}

static void state(cJSON *o) { cJSON_AddStringToObject(o, "voice", s_who[s_at].id); }

static void tap(int x, int y)
{
    if (y < 90 || x < 60 || x > 350) {
        pick(s_at + ((x < 205) ? -1 : 1));
    } else if (s_voice == VOICE_IDLE || s_voice == VOICE_SPEAK) {
        s_down = true;
        voice_silly_down(s_who[s_at].twist);
    }
}

static void lift(void)
{
    s_down = false;
    voice_silly_up();
}

static void button(pal_btn_t b)
{
    if (b == BTN_OK) {
        if (voice_silly_have()) {
            voice_silly_again(s_who[s_at].twist);
        }
    } else {
        pick(s_at + ((b == BTN_LEFT || b == BTN_UP) ? -1 : 1));
    }
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
}

static void close_silly(void)
{
    s_down = false;
    voice_hush();
    voice_silly_forget();
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    if (now - last > 60) {
        last = now;
        return true;
    }
    return false;
}

static void head(int who, float x, float y, float k, float open)
{
    gfx_color_t const c = s_who[who].color;
    if (who == 0) {
        gfx_ellipse(x - 78 * k, y - 78 * k, 52 * k, 52 * k, c);
        gfx_ellipse(x + 78 * k, y - 78 * k, 52 * k, 52 * k, c);
        gfx_ellipse(x - 78 * k, y - 78 * k, 32 * k, 32 * k, GFX_PINK);
        gfx_ellipse(x + 78 * k, y - 78 * k, 32 * k, 32 * k, GFX_PINK);
        gfx_ellipse(x, y, 96 * k, 90 * k, c);
        for (int i = -1; i <= 1; i += 2) {
            gfx_line(x + (float)i * 40 * k, y + 22 * k, x + (float)i * 112 * k, y + 10 * k, 4 * k, GFX_WHITE);
            gfx_line(x + (float)i * 40 * k, y + 30 * k, x + (float)i * 112 * k, y + 36 * k, 4 * k, GFX_WHITE);
        }
        gfx_ellipse(x, y + 16 * k, 14 * k, 11 * k, GFX_CORAL);
    } else if (who == 1) {
        gfx_line(x, y - 90 * k, x, y - 122 * k, 7 * k, GFX_GREY);
        gfx_ellipse(x, y - 126 * k, 13 * k, 13 * k, GFX_CORAL);
        gfx_rrect(x - 116 * k, y - 22 * k, 24 * k, 52 * k, 8 * k, GFX_GREY);
        gfx_rrect(x + 92 * k, y - 22 * k, 24 * k, 52 * k, 8 * k, GFX_GREY);
        gfx_rrect(x - 98 * k, y - 92 * k, 196 * k, 184 * k, 26 * k, c);
    } else {
        gfx_ellipse(x, y - 68 * k, 98 * k, 56 * k, 0x8A5A3CU); /* a mop of hair */
        gfx_rrect(x - 104 * k, y - 92 * k, 208 * k, 200 * k, 74 * k, c);
        gfx_line(x - 66 * k, y - 46 * k, x - 24 * k, y - 54 * k, 13 * k, 0x8A5A3CU);
        gfx_line(x + 66 * k, y - 46 * k, x + 24 * k, y - 54 * k, 13 * k, 0x8A5A3CU);
        gfx_ellipse(x, y + 10 * k, 24 * k, 18 * k, 0x5FA44EU);
    }
    float const ey = y - 20 * k;
    for (int i = -1; i <= 1; i += 2) {
        if (who == 1) {
            gfx_rrect(x + (float)i * 44 * k - 24 * k, ey - 22 * k, 48 * k, 40 * k, 8 * k, GFX_BLACK);
            gfx_ellipse(x + (float)i * 44 * k, ey - 2 * k, 11 * k, 11 * k, GFX_YELLOW);
        } else {
            gfx_ellipse(x + (float)i * 38 * k, ey, 17 * k, 21 * k, GFX_WHITE);
            gfx_ellipse(x + (float)i * 38 * k + 3 * k, ey + 2 * k, 9 * k, 12 * k, 0x1B2A49U);
        }
    }
    float const my = y + 56 * k;
    if (who == 1) {
        gfx_rrect(x - 50 * k, my - (7 + 16 * open) * k, 100 * k, (14 + 32 * open) * k, 6 * k, GFX_BLACK);
        for (int i = -2; i <= 2; i++) {
            gfx_line(x + (float)i * 18 * k, my - (6 + 14 * open) * k, x + (float)i * 18 * k, my + (6 + 14 * open) * k, 4 * k, GFX_YELLOW);
        }
    } else if (open > 0.05f) {
        gfx_ellipse(x, my, 30 * k, (8 + 24 * open) * k, 0x8C2F48U);
    } else {
        gfx_curve(x - 32 * k, my - 6 * k, x + 32 * k, my - 6 * k, 18 * k, 9 * k, 0x1B2A49U);
    }
}

static void icon(float cx, float cy) { head(0, cx, cy + 6, 0.36f, 0.5f); }

static void draw(uint32_t now)
{
    bool const  talk = s_voice == VOICE_SPEAK;
    float const open = talk ? (float)audio_level() / 100.0f : 0;
    gfx_text(&gfx_font_title, 205, 26, 230, s_who[s_at].title, GFX_WHITE);
    head(s_at, 205, 224 + 4 * sinf((float)now * 0.003f), (s_at == 2) ? 1.12f : 1.0f, open);
    float const l[] = { 26, 224, 46, 204, 46, 244 }, r[] = { 384, 224, 364, 204, 364, 244 };
    gfx_poly(l, 3, GFX_WHITE);
    gfx_poly(r, 3, GFX_WHITE);
    if (s_voice == VOICE_IDLE) {
        gfx_text(&gfx_font_body, 205, 366, 330, s_down ? "Talk!" : "Hold me and talk", GFX_WHITE);
        gfx_text(&gfx_font_small, 205, 408, 260, voice_silly_have() ? "Let go to hear it" : "Then let go", GFX_GREY);
    }
}

const pal_app_t app_silly = {
    .id = "silly", .title = "Voices", .color = GFX_YELLOW,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .close = &close_silly, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap, .lift = &lift,
    .act = &act, .state = &state, .voice = &voice,
};
