/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_egg.c
 * @brief Hatch the egg: carry it gently, keep it warm, and see who comes out.
 *
 * It gets warm in quiet hands, warmer when it is carried or held, and it never
 * gets cold. A wild shake only makes it giggle.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_random.h"

#define WARM_HAND  (1.0f / 45) /* a second: carried gently */
#define WARM_REST  (1.0f / 120) /* lying still */
#define WARM_TOUCH (1.0f / 14) /* more, while a hand is on the glass */
#define PAT        0.05f
#define WOBBLE     0.33f
#define CRACK      0.66f
#define DARK       0x2A2140U

typedef enum { P_WARM, P_BREAK, P_OUT } phase_t;

static void chick(float x, float y, float k);
static void turtle(float x, float y, float k);
static void dragon(float x, float y, float k);
static void penguin(float x, float y, float k);
static void duckling(float x, float y, float k);

static const struct {
    const char *name;
    const char *hello;
    void (*draw)(float x, float y, float k);
    gfx_color_t shell, spot;
} s_who[] = {
    { "chick", "Peep peep! It is a baby chick!", &chick, 0xFFF1D6U, 0xFFD23FU },
    { "dragon", "Hello! It is a tiny baby dragon!", &dragon, 0xD7C4FFU, 0x8A63E8U },
    { "turtle", "Look! It is a little turtle!", &turtle, 0xD5F2D0U, 0x5DB06AU },
    { "penguin", "Oh! It is a fluffy penguin!", &penguin, 0xDDEBFAU, 0x6FA8E0U },
    { "duckling", "Quack! It is a small duckling!", &duckling, 0xFFE3C2U, 0xFF9F45U },
};
#define N_WHO ((int)(sizeof(s_who) / sizeof(s_who[0])))

static int         s_at;
static phase_t     s_phase;
static float       s_warm;
static int         s_stage;      /* 0 quiet, 1 wobbles, 2 cracks */
static uint32_t    s_since, s_shook, s_wobble, s_shakes;
static bool        s_hand;       /* on the glass */
static pal_voice_t s_voice;

static void warmer(float by)
{
    if (s_phase != P_WARM) {
        return;
    }
    s_warm          = fminf(s_warm + by, 1);
    int const stage = (s_warm >= CRACK) ? 2 : (s_warm >= WOBBLE) ? 1 : 0;
    if (stage > s_stage) {
        s_stage  = stage;
        s_wobble = kode_uptime_ms();
        kode_print("egg: %s", (stage == 1) ? "wobbles" : "cracks");
        fx_play((stage == 1) ? FX_PEEP : FX_CRACK);
        (void)kode_haptic_play(KODE_HAPTIC_DOUBLE);
    }
    if (s_warm >= 1) {
        s_phase = P_BREAK;
        s_since = kode_uptime_ms();
        kode_print("egg: opens");
        fx_play(FX_CRACK);
    }
}

static void lay(void)
{
    s_at    = (s_at + 1 + (int)(esp_random() % (uint32_t)(N_WHO - 1))) % N_WHO; /* never the same one again */
    s_phase = P_WARM;
    s_warm  = 0;
    s_stage = 0;
    kode_print("egg: new");
    shell_redraw();
}

static const pal_action_t s_actions[] = {
    { "warm", "Play the egg game: hatch the egg, keep it warm, cuddle it, hug it or sing to it.", "{}", "[]", true },
    { "new", "Get another, new egg after this one.", "{}", "[]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    (void)args;
    if (0 == strcmp(name, "new")) {
        lay();
        strlcpy(out, "A new egg. Tell the child: Here is a new egg! Carry it gently.", cap);
    } else if (s_phase != P_WARM) {
        (void)snprintf(out, cap, "It has hatched: a %s. Tell the child: It is out already! Say hello to the %s.", s_who[s_at].name, s_who[s_at].name);
    } else {
        warmer(2 * PAT);
        strlcpy(out, (s_stage == 0) ? "The egg is warmer. Tell the child: Mmm, nice and warm. Carry the egg gently."
                                    : "The egg moves. Tell the child: Somebody is in there! Keep it warm.", cap);
    }
    return true;
}

static void state(cJSON *o)
{
    cJSON_AddStringToObject(o, "egg", (s_phase != P_WARM) ? "hatched" : (s_stage == 0) ? "quiet" : (s_stage == 1) ? "wobbles" : "cracks");
    if (s_phase == P_OUT) {
        cJSON_AddStringToObject(o, "animal", s_who[s_at].name);
    }
}

static void init(void) { s_at = (int)(esp_random() % (uint32_t)N_WHO); }

static void open_egg(void)
{
    static bool met;
    motion_start(NULL);
    s_shakes = 0;
    s_hand   = false;
    kode_print("egg: at %d", (int)(s_warm * 100));
    if (!met && !shell_agent_acting()) {
        met = true;
        voice_narrate("Shh, there is somebody in this egg. Carry it gently and keep it warm!");
    }
}

static void close_egg(void)
{
    motion_stop();
    voice_hush();
}

static void button(pal_btn_t b)
{
    (void)b;
    if (s_phase == P_OUT) {
        lay();
    } else {
        warmer(PAT);
        s_wobble = kode_uptime_ms();
        shell_redraw();
    }
}

static void tap(int x, int y)
{
    (void)x;
    (void)y;
    s_hand = s_phase == P_WARM;
    button(BTN_OK);
}

static void lift(void) { s_hand = false; }

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
}

static bool tick(uint32_t now)
{
    static uint32_t last, warmed;
    motion_t const  m  = motion_read();
    float const     dt = fminf((float)ms_since(now, warmed) / 1000.0f, 0.2f);
    warmed = now;
    if (s_phase == P_WARM) {
        if (m.shakes < s_shakes) {
            s_shakes = m.shakes; /* it was started anew */
        }
        if (m.shakes >= s_shakes + 3U) {
            s_shakes = m.shakes;
            if (ms_since(now, s_shook) > 2500) {
                s_shook = now;
                kode_print("egg: giggles");
                fx_play(FX_GIGGLE);
            }
        }
        bool const carried = m.ready && m.turn > 6;
        warmer(dt * ((carried ? WARM_HAND : WARM_REST) + (s_hand ? WARM_TOUCH : 0)));
        if (carried || s_hand) {
            shell_stay_awake();
        }
        if (s_stage > 0 && ms_since(now, s_wobble) > ((s_stage == 1) ? 3500U : 1800U)) {
            s_wobble = now;
        }
    } else if (s_phase == P_BREAK && ms_since(now, s_since) > 1300) {
        s_phase = P_OUT;
        s_since = now;
        kode_print("egg: a %s", s_who[s_at].name);
        fx_play(FX_TADA);
        (void)kode_haptic_play(KODE_HAPTIC_SUCCESS);
        if (s_voice != VOICE_THINK) {
            voice_narrate(s_who[s_at].hello);
        }
    }
    if (now - last > 45) {
        last = now;
        return true;
    }
    return false;
}

/* ---- Who is in the egg ---- */

static void eyes(float x, float y, float gap, float r)
{
    for (int i = -1; i <= 1; i += 2) {
        gfx_ellipse(x + (float)i * gap, y, r, r * 1.2f, DARK);
        gfx_ellipse(x + (float)i * gap + r * 0.3f, y - r * 0.45f, r * 0.38f, r * 0.38f, GFX_WHITE);
        gfx_ellipse(x + (float)i * gap * 1.7f, y + r * 2, r * 1.1f, r * 0.75f, GFX_PINK);
    }
}

static void feet(float x, float y, float k, gfx_color_t c)
{
    gfx_ellipse(x - 26 * k, y, 20 * k, 9 * k, c);
    gfx_ellipse(x + 26 * k, y, 20 * k, 9 * k, c);
}

static void bird(float x, float y, float k, gfx_color_t body, gfx_color_t wing)
{
    float const f = 0.3f * sinf((float)kode_uptime_ms() * 0.012f);
    feet(x, y + 88 * k, k, 0xFF9F45U);
    for (int i = -1; i <= 1; i += 2) {
        gfx_line(x + (float)i * 62 * k, y + 20 * k, x + (float)i * 92 * k, y + (4 - 60 * f) * k, 30 * k, wing);
    }
    gfx_ellipse(x, y + 24 * k, 78 * k, 66 * k, body);
    gfx_ellipse(x, y - 38 * k, 60 * k, 54 * k, body);
}

static void chick(float x, float y, float k)
{
    float const beak[] = { x - 13 * k, y - 32 * k, x + 13 * k, y - 32 * k, x, y - 14 * k };
    bird(x, y, k, GFX_YELLOW, 0xF2B82EU);
    for (int i = -1; i <= 1; i++) {
        gfx_line(x, y - 90 * k, x + (float)i * 12 * k, y - 106 * k, 7 * k, GFX_YELLOW);
    }
    eyes(x, y - 46 * k, 26 * k, 8 * k);
    gfx_poly(beak, 3, 0xFF8A3DU);
}

static void duckling(float x, float y, float k)
{
    bird(x, y, k, 0xFFE27AU, 0xE9B94AU);
    gfx_ellipse(x, y - 74 * k, 32 * k, 18 * k, 0xC98F3AU);
    eyes(x, y - 46 * k, 27 * k, 8 * k);
    gfx_ellipse(x, y - 20 * k, 26 * k, 9 * k, 0xFF8A3DU);
    gfx_line(x - 16 * k, y - 20 * k, x + 16 * k, y - 20 * k, 3 * k, 0xC9601EU);
}

static void penguin(float x, float y, float k)
{
    float const beak[] = { x - 11 * k, y - 32 * k, x + 11 * k, y - 32 * k, x, y - 16 * k };
    bird(x, y, k, 0x44546EU, 0x33415AU);
    gfx_ellipse(x, y + 32 * k, 52 * k, 52 * k, GFX_WHITE);
    gfx_ellipse(x - 21 * k, y - 38 * k, 28 * k, 32 * k, GFX_WHITE);
    gfx_ellipse(x + 21 * k, y - 38 * k, 28 * k, 32 * k, GFX_WHITE);
    eyes(x, y - 44 * k, 22 * k, 8 * k);
    gfx_poly(beak, 3, 0xFF9F45U);
}

static void turtle(float x, float y, float k)
{
    float const s = 5 * sinf((float)kode_uptime_ms() * 0.006f) * k;
    feet(x, y + 86 * k, 1.3f * k, 0x7CC36AU);
    gfx_line(x - 70 * k, y + 40 * k, x - 100 * k, y + 28 * k + s, 26 * k, 0x7CC36AU);
    gfx_line(x + 70 * k, y + 40 * k, x + 100 * k, y + 28 * k - s, 26 * k, 0x7CC36AU);
    gfx_ellipse(x, y + 34 * k, 88 * k, 60 * k, 0x3F8F5AU);
    for (int i = -1; i <= 1; i++) {
        gfx_ellipse(x + (float)i * 46 * k, y + (42 - 4 * (float)(1 - i * i) * 4) * k, 18 * k, 17 * k, 0x66B877U);
    }
    gfx_ellipse(x, y - 42 * k, 56 * k, 50 * k, 0x8FD67CU);
    eyes(x, y - 50 * k, 25 * k, 9 * k);
    gfx_curve(x - 16 * k, y - 26 * k, x + 16 * k, y - 26 * k, 10 * k, 5 * k, DARK);
}

static void dragon(float x, float y, float k)
{
    float const f = 16 * sinf((float)kode_uptime_ms() * 0.01f) * k;
    for (int i = -1; i <= 1; i += 2) {
        float const s      = (float)i;
        float const wing[] = { x + s * 40 * k, y + 20 * k, x + s * 118 * k, y - 34 * k - f, x + s * 104 * k, y + 14 * k, x + s * 84 * k, y + 20 * k,
                               x + s * 70 * k, y + 44 * k };
        float const horn[] = { x + s * 44 * k, y - 72 * k, x + s * 22 * k, y - 84 * k, x + s * 44 * k, y - 112 * k };
        gfx_poly(wing, 5, 0xFF9EC4U);
        gfx_poly(horn, 3, 0xFFE3A0U);
    }
    feet(x, y + 88 * k, 1.1f * k, 0x7A56D6U);
    gfx_ellipse(x, y + 30 * k, 64 * k, 60 * k, 0x9B78F0U);
    gfx_ellipse(x, y + 38 * k, 42 * k, 46 * k, 0xE5D8FFU);
    gfx_ellipse(x, y - 40 * k, 62 * k, 52 * k, 0x9B78F0U);
    gfx_ellipse(x, y - 20 * k, 40 * k, 24 * k, 0xB79BFFU);
    gfx_ellipse(x - 13 * k, y - 24 * k, 4 * k, 4 * k, DARK);
    gfx_ellipse(x + 13 * k, y - 24 * k, 4 * k, 4 * k, DARK);
    eyes(x, y - 56 * k, 27 * k, 9 * k);
    gfx_curve(x - 14 * k, y - 11 * k, x + 14 * k, y - 11 * k, 8 * k, 4 * k, DARK);
}

static void shell(float x, float y, float k, float lean, gfx_color_t c, gfx_color_t spot)
{
    float const s = lean * k;
    float       xy[2 * 36];
    for (int i = 0; i < 36; i++) { /* a circle, narrower towards the top */
        float const a = (float)i * 0.17453f, sn = sinf(a);
        xy[2 * i]     = x + 92 * k * cosf(a) * (1 + 0.16f * sn) - s * 0.35f * (sn - 1);
        xy[2 * i + 1] = y - 8 * k + 118 * k * sn;
    }
    gfx_poly(xy, 36, c);
    gfx_ellipse(x - 40 * k + s * 0.4f, y - 34 * k, 16 * k, 20 * k, spot);
    gfx_ellipse(x + 34 * k + s * 0.5f, y - 66 * k, 12 * k, 15 * k, spot);
    gfx_ellipse(x + 48 * k, y + 16 * k, 19 * k, 22 * k, spot);
    gfx_ellipse(x - 26 * k, y + 56 * k, 18 * k, 18 * k, spot);
}

static void crack(float x, float y, float k, int n)
{
    static const int8_t at[] = { 52, -2, 32, 16, 14, -4, -8, 16, -28, -4, -50, 14 };
    for (int i = 0; i + 1 < 6 && i < n; i++) {
        gfx_line(x + at[2 * i] * k, y + at[2 * i + 1] * k, x + at[2 * i + 2] * k, y + at[2 * i + 3] * k, 5 * k, DARK);
    }
}

static void icon(float cx, float cy)
{
    shell(cx, cy + 2, 0.42f, 0, 0xFFF1D6U, GFX_CORAL);
    crack(cx, cy + 2, 0.42f, 5);
}

static void nest(float y)
{
    for (int i = 0; i < 9; i++) {
        float const x = 85 + (float)i * 30;
        gfx_line(x - 26, y + (float)((i * 7) % 11), x + 26, y + 22 - (float)((i * 5) % 13), 13, (i & 1) ? 0xB98A4EU : 0x9A6E3AU);
        gfx_line(x - 22, y + 26 - (float)((i * 3) % 9), x + 24, y + 10 + (float)((i * 4) % 9), 11, (i & 1) ? 0x8A6032U : 0xC79A5CU);
    }
}

static void draw(uint32_t now)
{
    float const       f = (float)now / 1000.0f, t = (float)ms_since(now, s_since) / 1000.0f;
    motion_t const    m = motion_read();
    gfx_color_t const c = s_who[s_at].shell, spot = s_who[s_at].spot;

    if (s_phase == P_OUT) {
        float const hop = 16 * fabsf(sinf(f * 5)) * expf(-fmodf(t, 5) * 0.5f);
        float const pop = 1 + 0.4f * expf(-t * 5) * sinf(t * 18);
        for (int i = 0; i < 12; i++) {
            float const a = (float)i * 0.5236f + f * 0.3f;
            gfx_star(205 + 176 * cosf(a), 196 + 158 * sinf(a), (i & 1) ? 12 : 8, (i % 3) ? GFX_YELLOW : GFX_PINK);
        }
        s_who[s_at].draw(205, 206 - hop, 1.15f * pop);
        nest(306);
        if (s_voice == VOICE_IDLE) {
            shell(205, 410, 0.36f, 0, GFX_WHITE, GFX_SKY); /* another egg */
        }
        return;
    }
    if (s_phase == P_BREAK) { /* the two halves part */
        float const u = fminf(t / 1.2f, 1);
        s_who[s_at].draw(205, 236 - 26 * u, 0.62f + 0.4f * u);
        float const top[] = { 125, 190 - 150 * u, 150, 214 - 150 * u, 178, 188 - 150 * u, 205, 214 - 150 * u, 232, 188 - 150 * u, 260, 214 - 150 * u,
                              285, 190 - 150 * u, 262, 120 - 150 * u, 205, 92 - 150 * u, 148, 120 - 150 * u };
        float const low[] = { 112, 226 + 40 * u, 140, 250 + 40 * u, 172, 224 + 40 * u, 205, 250 + 40 * u, 238, 224 + 40 * u, 270, 250 + 40 * u,
                              298, 226 + 40 * u, 276, 306 + 20 * u, 205, 322 + 20 * u, 134, 306 + 20 * u };
        gfx_poly(top, 10, c);
        gfx_poly(low, 10, c);
        nest(306);
        return;
    }
    /* the glow: the warmer, the wider */
    gfx_ellipse(205, 206, 120 + 34 * s_warm + 3 * sinf(f * 2), 128 + 34 * s_warm + 3 * sinf(f * 2), 0x2A1B10U);
    gfx_ellipse(205, 206, 108 + 20 * s_warm, 118 + 20 * s_warm, (s_warm > 0.5f) ? 0x5A3412U : 0x3F2712U);
    float const w     = (float)ms_since(now, s_wobble) / 1000.0f;
    float const shiver = ((s_stage > 0 || w < 0.8f) ? 15 * sinf(w * 22) * expf(-w * 3.5f) : 0);
    float const roll  = 26 * m.tilt_x + shiver;
    shell(205 + roll, 212, 1, roll, c, spot);
    if (s_stage == 2) {
        crack(205 + roll * 1.2f, 196, 1, 2 + (int)(3 * (s_warm - CRACK) / (1 - CRACK) + 0.5f));
    }
    if (ms_since(now, s_shook) < 1200 && s_shook != 0) { /* it giggles */
        gfx_curve(205 + roll - 30, 214, 205 + roll - 12, 214, -9, 5, DARK);
        gfx_curve(205 + roll + 12, 214, 205 + roll + 30, 214, -9, 5, DARK);
        gfx_curve(205 + roll - 14, 232, 205 + roll + 14, 232, 14, 5, DARK);
    }
    nest(296);
    if (s_hand) {
        for (int i = 0; i < 5; i++) {
            float const u = fmodf(f * 0.6f + (float)i * 0.2f, 1);
            gfx_heart(75 + (float)i * 65, 280 - 210 * u, 15 * (1 - u) + 4, GFX_CORAL);
        }
    }
    if (s_voice == VOICE_IDLE) {
        gfx_text(&gfx_font_body, 205, 384, 330, (s_stage == 0) ? "Carry me gently" : (s_stage == 1) ? "Somebody is in there!" : "Nearly there!", GFX_WHITE);
    }
}

const pal_app_t app_egg = {
    .id = "egg", .title = "Egg", .color = 0xFFB26BU,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .init = &init, .icon = &icon, .open = &open_egg, .close = &close_egg, .tick = &tick, .draw = &draw, .button = &button,
    .tap = &tap, .lift = &lift, .act = &act, .state = &state, .voice = &voice,
};
