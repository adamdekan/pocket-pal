/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_cake.c
 * @brief Little baker: pour by tilting, stir round, shake the sprinkles, "ding", a cake.
 *
 * Nothing spills and nothing burns. Each step only ever moves on, and a press
 * of the pad does a quarter of it.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_random.h"

#define POUR_TILT 0.28f  /* g; about 16 degrees */
#define POUR_S    1.8f   /* tilted this long in all */
#define STIR_RAD  24.0f  /* about four rounds */
#define SHAKES    5.0f
#define BAKE_MS   3200U
#define DARK      0x4A2C1AU
#define BATTER    0xF6D58AU
#define N_CRUMB   26

typedef enum { P_POUR, P_STIR, P_SHAKE, P_BAKE, P_CAKE } step_t;

static const char *const s_names[] = { "pour", "stir", "shake", "bake", "cake" };
static const char *const s_says[]  = {
    "Tip me to pour the milk!",
    "Now stir, round and round!",
    "Now shake, shake, shake the sprinkles!",
    "Into the oven it goes!",
    "Ding! It is a cake! Yum yum!",
};
static const char *const s_hints[] = { "Tip to pour", "Stir round and round", "Shake, shake!", "It is baking...", "Yum!" };
static const gfx_color_t s_icing[] = { GFX_PINK, 0x9ADCF5U, 0xC9B2FFU, 0xFFF3DCU, 0xA6E3B8U };
static const gfx_color_t s_crumb[] = { GFX_CORAL, GFX_YELLOW, GFX_SKY, 0x6BCB77U, GFX_WHITE };

static step_t      s_step;
static float       s_part;           /* of this step, 0 to 1 */
static uint32_t    s_since, s_busy;  /* s_busy: when the hands last did it */
static float       s_stirred, s_spoon;
static uint32_t    s_shakes;
static int         s_ice;
static pal_voice_t s_voice;

static void base(void)
{
    motion_t const m = motion_read();
    s_stirred = m.stirred;
    s_shakes  = m.shakes;
}

static void go(step_t p, bool say)
{
    s_step  = p;
    s_part  = 0;
    s_since = kode_uptime_ms();
    base();
    kode_print("cake: %s", s_names[p]);
    if (p == P_CAKE) {
        fx_play(FX_DING);
        fx_play(FX_TADA);
        (void)kode_haptic_play(KODE_HAPTIC_SUCCESS);
    }
    if (say && s_voice != VOICE_THINK) { /* else the agent says it */
        voice_narrate(s_says[p]);
    }
    shell_redraw();
}

static void more(float by, bool say)
{
    if (s_step > P_SHAKE) {
        return;
    }
    s_part = fminf(s_part + by, 1);
    s_busy = kode_uptime_ms();
    if (s_part >= 1) {
        go((step_t)(s_step + 1), say);
    }
}

static void start(bool say)
{
    s_ice = (s_ice + 1) % (int)(sizeof(s_icing) / sizeof(s_icing[0]));
    motion_level();
    go(P_POUR, say);
}

static void sound(uint32_t now)
{
    static uint32_t last;
    static const fx_t k[] = { FX_GLUG, FX_WHISK, FX_STEP };
    if (s_step <= P_SHAKE && s_voice == VOICE_IDLE && ms_since(now, last) > 700) {
        last = now;
        fx_play(k[s_step]);
    }
}

static const pal_action_t s_actions[] = {
    { "bake", "Bake a new cake, from the start.", "{}", "[]", true },
    { "do", "Do the step the child names: pour the milk, stir the bowl, or shake the sprinkles.",
      "{\"step\":{\"type\":\"string\",\"enum\":[\"pour\",\"stir\",\"shake\"]}}", "[\"step\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "bake")) {
        start(false);
        (void)snprintf(out, cap, "A new cake. Tell the child: Let us bake a cake! %s", s_says[P_POUR]);
        return true;
    }
    const char *const w = cJSON_GetStringValue(cJSON_GetObjectItem(args, "step"));
    for (int i = P_POUR; NULL != w && i <= P_SHAKE; i++) {
        if (0 == strcmp(w, s_names[i])) {
            if (s_step == P_CAKE) {
                (void)snprintf(out, cap, "The cake is ready. Tell the child: The cake is ready! Yum yum!");
            } else if ((int)s_step == i) {
                more(1, false);
                (void)snprintf(out, cap, "Done. Tell the child: %s", s_says[s_step]);
            } else {
                (void)snprintf(out, cap, "The next step is: %s. Tell the child: %s", s_names[s_step], s_says[s_step]);
            }
            return true;
        }
    }
    strlcpy(out, "Say pour, stir or shake.", cap);
    return false;
}

static void state(cJSON *o) { cJSON_AddStringToObject(o, "step", s_names[s_step]); }

static void init(void) { s_ice = (int)(esp_random() % 5U); }

static void open_cake(void)
{
    motion_start(NULL);
    if (s_step == P_CAKE) {
        s_step = P_POUR;
        s_part = 0;
    }
    go(s_step, !shell_agent_acting());
}

static void close_cake(void)
{
    motion_stop();
    voice_hush();
}

static void button(pal_btn_t b)
{
    (void)b;
    if (s_step == P_CAKE) {
        if (ms_since(kode_uptime_ms(), s_since) > 1500) { /* not by one press too many */
            start(true);
        }
    } else {
        sound(kode_uptime_ms());
        more(0.25f, true);
        shell_redraw();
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
    static uint32_t last, was;
    motion_t const  m    = motion_read();
    float const     dt   = fminf((float)ms_since(now, was) / 1000.0f, 0.2f);
    float           part = 0;
    was = now;
    if (m.ready) {
        if (m.stirred < s_stirred || m.shakes < s_shakes) {
            base(); /* the sensor was started anew */
        }
        if (s_step == P_POUR && sqrtf(m.tilt_x * m.tilt_x + m.tilt_y * m.tilt_y) > POUR_TILT) {
            part = dt / POUR_S;
        } else if (s_step == P_STIR) {
            part    = (m.stirred - s_stirred) / STIR_RAD;
            s_spoon += m.stirred - s_stirred;
        } else if (s_step == P_SHAKE) {
            part = (float)(m.shakes - s_shakes) / SHAKES;
        }
        s_stirred = m.stirred;
        s_shakes  = m.shakes;
    }
    if (part > 0) {
        shell_stay_awake();
        sound(now);
        more(part, true);
    }
    if (s_step == P_BAKE) {
        shell_stay_awake();
        if (ms_since(now, s_since) > BAKE_MS && s_voice == VOICE_IDLE) {
            go(P_CAKE, true);
        }
    }
    if (now - last > 45) {
        last = now;
        return true;
    }
    return false;
}

/* ---- The kitchen ---- */

static void crumbs(float x, float y, float w, float h, int n)
{
    for (int i = 0; i < n; i++) {
        float const u = fmodf(0.7549f * (float)i, 1) - 0.5f, v = fmodf(0.5698f * (float)i, 1) - 0.5f, a = (float)i * 1.3f;
        float const cx = x + u * w * sqrtf(1 - 3.2f * v * v), cy = y + v * h;
        gfx_line(cx - 5 * cosf(a), cy - 5 * sinf(a), cx + 5 * cosf(a), cy + 5 * sinf(a), 5, s_crumb[i % 5]);
    }
}

static void cake(float x, float y, float k, int n)
{
    gfx_color_t const ice = s_icing[s_ice];
    gfx_ellipse(x, y + 92 * k, 150 * k, 26 * k, 0xDCE4F0U);
    gfx_rrect(x - 116 * k, y - 10 * k, 232 * k, 106 * k, 26 * k, 0xD99A55U);
    gfx_rrect(x - 116 * k, y + 38 * k, 232 * k, 14 * k, 4 * k, 0xFFF3DCU);
    gfx_rrect(x - 118 * k, y - 30 * k, 236 * k, 46 * k, 23 * k, ice);
    for (int i = 0; i < 6; i++) {
        gfx_ellipse(x + (-98 + (float)i * 39) * k, y + (14 + (float)((i * 5) % 3) * 6) * k, 20 * k, 20 * k, ice);
    }
    gfx_ellipse(x, y - 26 * k, 112 * k, 24 * k, ice);
    if (n > 0) {
        crumbs(x, y - 18 * k, 200 * k, 34 * k, n);
    }
}

static void face(float x, float y, float k)
{
    for (int i = -1; i <= 1; i += 2) {
        gfx_ellipse(x + (float)i * 34 * k, y, 9 * k, 11 * k, DARK);
        gfx_ellipse(x + (float)i * 34 * k + 3 * k, y - 4 * k, 3.5f * k, 3.5f * k, GFX_WHITE);
        gfx_ellipse(x + (float)i * 58 * k, y + 14 * k, 11 * k, 7 * k, GFX_PINK);
    }
    gfx_curve(x - 15 * k, y + 12 * k, x + 15 * k, y + 12 * k, 12 * k, 6 * k, DARK);
}

static void cherry(float x, float y, float k)
{
    gfx_curve(x, y - 14 * k, x + 18 * k, y - 44 * k, 8 * k, 5 * k, 0x5DB06AU);
    gfx_ellipse(x, y, 19 * k, 18 * k, 0xE63950U);
    gfx_ellipse(x - 6 * k, y - 6 * k, 5 * k, 5 * k, 0xFFB3BFU);
}

static void icon(float cx, float cy)
{
    cake(cx, cy + 8, 0.42f, 0);
    cherry(cx, cy - 18, 0.55f);
}

static void bowl(float x, float y, float fill)
{
    gfx_ellipse(x, y, 132, 40, 0x3E7FC2U);
    gfx_ellipse(x, y + 4, 120, 32, 0x2A5C92U);
    gfx_ellipse(x, y + 14 - 8 * fill, 88 + 28 * fill, 18 + 10 * fill, BATTER);
}

static void bowl_front(float x, float y)
{
    float xy[2 * 14];
    for (int i = 0; i < 14; i++) { /* the lower half of a round bowl */
        float const a = 3.1416f * (float)i / 13;
        xy[2 * i]     = x + 132 * cosf(a);
        xy[2 * i + 1] = y + 6 + 112 * sinf(a) * (0.72f + 0.28f * sinf(a)) + 26 * sinf(a);
    }
    gfx_poly(xy, 14, 0x4DA0EEU);
    gfx_curve(x - 126, y + 8, x + 126, y + 8, 34, 9, 0x8CC8FFU);
    for (int i = -1; i <= 1; i++) {
        gfx_ellipse(x + (float)i * 58, y + 82 - 12 * (float)(i * i), 12, 12, GFX_WHITE);
    }
}

static void jug(float x, float y, float a)
{
    float const c = cosf(a), s = sinf(a);
    static const float at[] = { -34, -52, 34, -52, 42, 46, -42, 46 };
    float       xy[8];
    for (int i = 0; i < 4; i++) {
        xy[2 * i]     = x + at[2 * i] * c - at[2 * i + 1] * s;
        xy[2 * i + 1] = y + at[2 * i] * s + at[2 * i + 1] * c;
    }
    gfx_curve(x + 38 * c + 24 * s, y + 38 * s - 24 * c, x + 40 * c - 28 * s, y + 40 * s + 28 * c, -30, 11, 0xC9D6E8U);
    gfx_poly(xy, 4, 0xEAF1FBU);
    gfx_line(x - 24 * c + 2 * s, y - 24 * s - 2 * c, x + 24 * c + 2 * s, y + 24 * s - 2 * c, 9, GFX_SKY);
}

static void draw(uint32_t now)
{
    float const    f = (float)now / 1000.0f, t = (float)ms_since(now, s_since) / 1000.0f;
    motion_t const m    = motion_read();
    bool const     busy = ms_since(now, s_busy) < 350 && s_busy != 0;

    if (s_step == P_CAKE) {
        float const hop = 12 * fabsf(sinf(f * 4)) * expf(-fmodf(t, 5) * 0.6f), pop = 1 + 0.3f * expf(-t * 5) * sinf(t * 18);
        for (int i = 0; i < 10; i++) {
            float const a = (float)i * 0.6283f + f * 0.3f;
            gfx_star(205 + 176 * cosf(a), 200 + 158 * sinf(a), (i & 1) ? 12 : 8, s_crumb[i % 5]);
        }
        cake(205, 206 - hop, pop, N_CRUMB);
        face(205, 262 - hop, pop);
        cherry(205, 152 - hop, pop);
        return;
    }
    if (s_step == P_BAKE) {
        float const glow = 0.5f + 0.5f * sinf(f * 5), up = fminf(t / 3, 1);
        gfx_rrect(45, 70, 320, 290, 34, 0x59657CU);
        for (int i = 0; i < 4; i++) {
            gfx_ellipse(100 + (float)i * 70, 104, 13, 13, (i == 0) ? GFX_CORAL : 0xC9D6E8U);
        }
        gfx_rrect(75, 134, 260, 200, 22, 0x2B1710U);
        gfx_rrect(85, 144, 240, 180, 16, (glow > 0.5f) ? 0x7A3412U : 0x6B2D10U);
        gfx_line(100, 314, 310, 314, 7, (glow > 0.5f) ? 0xFF8A3DU : 0xE86A2AU);
        gfx_ellipse(205, 262 - 26 * up, 78, 20 + 26 * up, 0xE0A55EU);
        gfx_rrect(125, 254, 160, 48, 12, 0xC9D6E8U);
        for (int i = 0; i < 3; i++) {
            gfx_curve(150 + (float)i * 55, 172, 150 + (float)i * 55 + 8 * sinf(f * 3 + (float)i), 200, 6, 4, 0xB0683CU);
        }
    } else {
        float const fill = (s_step == P_POUR) ? s_part : 1;
        if (s_step == P_SHAKE) { /* the sprinkles land on the icing */
            float const j = busy ? 9 * sinf(f * 40) : 0;
            cake(205, 232, 1, 3 + (int)((float)(N_CRUMB - 3) * s_part));
            for (int i = 0; busy && i < 12; i++) {
                float const x = 135 + 140 * fmodf(0.7549f * (float)i, 1), y = 118 + 90 * fmodf(0.5698f * (float)i + f * 3, 1);
                gfx_line(x, y, x + 5, y + 6, 5, s_crumb[i % 5]);
            }
            gfx_rrect(172, 34 + j, 66, 62, 14, 0xEAF1FBU);
            gfx_rrect(166, 86 + j, 78, 18, 9, GFX_CORAL);
            for (int i = 0; i < 4; i++) {
                gfx_ellipse(188 + (float)((i * 23) % 40), 48 + (float)i * 10 + j, 4, 4, s_crumb[i]);
            }
        } else {
            bowl(205, 232, fill);
            if (s_step == P_STIR) {
                float const a = busy ? s_spoon + f * 5 : f * 0.8f, x = 205 + 66 * cosf(a), y = 230 + 14 * sinf(a);
                for (int i = 0; i < 2; i++) {
                    gfx_curve(205 - 70 + (float)i * 34, 230, 205 + 70 - (float)i * 34, 230, 14 - (float)i * 5, 4, 0xE3B865U);
                }
                gfx_ellipse(x, y + 2, 21, 13, 0xA9743FU);
                gfx_line(x, y, x + 44, y - 142, 15, 0xC08A4FU);
            } else {
                bool const  on = busy;
                float const a  = on ? -1.25f : -0.35f + 0.9f * fminf(-fabsf(m.tilt_x) - fabsf(m.tilt_y), 0) + 0.05f * sinf(f * 2);
                if (on) {
                    gfx_line(205, 118, 205, 226, 17, GFX_WHITE);
                    gfx_ellipse(205, 230, 28 + 4 * sinf(f * 20), 9, GFX_WHITE);
                }
                jug(258, 96, a);
            }
            bowl_front(205, 232);
        }
    }
    if (s_voice == VOICE_IDLE) {
        gfx_text(&gfx_font_body, 205, 392, 340, s_hints[s_step], GFX_WHITE);
    }
}

const pal_app_t app_cake = {
    .id = "cake", .title = "Baker", .color = 0xF7C873U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .init = &init, .icon = &icon, .open = &open_cake, .close = &close_cake, .tick = &tick, .draw = &draw, .button = &button,
    .tap = &tap, .act = &act, .state = &state, .voice = &voice,
};
