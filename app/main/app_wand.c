/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_wand.c
 * @brief The magic wand: wave, shake or spin the device for a sound and a burst of colour.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kode.h"

#define REST_MS   900 /* after a spell, before the next */

typedef enum { SP_NONE, SP_WAVE, SP_SHAKE, SP_SPIN } spell_t;

static const char *const s_name[] = { "", "wave", "shake", "spin" };
static atomic_int        s_felt;  /* a spell the motion task saw */
static spell_t           s_spell;
static uint32_t          s_cast_at;
static pal_voice_t       s_voice;

/* What a hand did, from the accelerometer (g) and the gyroscope (degrees a second). */
static spell_t feel(const kode_imu_t *m, uint32_t now)
{
    static uint32_t peak[3], moved, still, rest;
    static float    turned;
    static bool     high;

    if (isnan(m->accel_x) || isnan(m->gyro_z)) {
        return SP_NONE;
    }
    float const g = sqrtf(m->accel_x * m->accel_x + m->accel_y * m->accel_y + m->accel_z * m->accel_z);
    float const w = sqrtf(m->gyro_x * m->gyro_x + m->gyro_y * m->gyro_y + m->gyro_z * m->gyro_z);
    spell_t     s = SP_NONE;

    if (g > 1.8f && !high) { /* a jerk; three in 0.8 s are a shake */
        peak[0] = peak[1];
        peak[1] = peak[2];
        peak[2] = now;
        if (peak[0] != 0U && now - peak[0] < 800U) {
            s = SP_SHAKE;
        }
    }
    high   = g > 1.8f || (high && g > 1.4f);
    turned = (fabsf(m->gyro_z) > 150) ? turned + m->gyro_z * MOTION_MS / 1000.0f : 0;
    if (s == SP_NONE && fabsf(turned) > 270) { /* most of a turn, flat like a plate */
        s = SP_SPIN;
    }
    if (w > 100 && fabsf(m->gyro_z) < 150 && g < 1.8f) {
        moved += MOTION_MS;
        still = 0;
    } else if (w < 50) {
        still += MOTION_MS;
        if (s == SP_NONE && moved >= 100U && still >= 100U && now - peak[2] > 500U) { /* a swish that has ended */
            s = SP_WAVE;
        }
        moved = (still >= 100U) ? 0 : moved;
    }
    if (s != SP_NONE) {
        moved  = 0;
        turned = 0;
        memset(peak, 0, sizeof(peak));
        if (rest != 0U && now - rest < REST_MS) {
            return SP_NONE;
        }
        rest = now;
    }
    return s;
}

static void on_motion(const kode_imu_t *m, uint32_t now)
{
    spell_t const s = feel(m, now);
    if (s != SP_NONE) {
        atomic_store(&s_felt, (int)s);
        shell_stay_awake();
    }
}

static void cast(spell_t s)
{
    static const fx_t         fx[]    = { FX_WAVE, FX_WAVE, FX_SHAKE, FX_SPIN };
    static const kode_color_t light[] = { 0, 0xFFC800, 0x20A0FF, 0xFF20C0 };
    s_spell   = s;
    s_cast_at = kode_uptime_ms();
    kode_print("wand: %s", s_name[s]);
    if (s_voice == VOICE_IDLE || shell_agent_acting()) {
        fx_play(fx[s]);
        (void)kode_led_set_color(light[s]);
    }
    (void)kode_haptic_play(KODE_HAPTIC_DOUBLE);
    shell_redraw();
}

static const pal_action_t s_actions[] = {
    { "cast", "Cast a spell on the magic wand: wave is golden stars, shake is snow and bells, spin is a rainbow.",
      "{\"spell\":{\"type\":\"string\",\"enum\":[\"wave\",\"shake\",\"spin\"]}}", "[\"spell\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    cJSON const *const v = cJSON_GetObjectItem(args, "spell");
    (void)name;
    for (int i = 1; cJSON_IsString(v) && i <= 3; i++) {
        if (0 == strcmp(v->valuestring, s_name[i])) {
            cast((spell_t)i);
            (void)snprintf(out, cap, "The spell is on the screen. Tell the child: Abracadabra! Now you %s the wand!", s_name[i]);
            return true;
        }
    }
    strlcpy(out, "spell is wave, shake or spin", cap);
    return false;
}

static void open_wand(void)
{
    s_spell = SP_NONE;
    atomic_store(&s_felt, 0);
    motion_start(&on_motion);
}

static void close_wand(void)
{
    motion_stop();
    (void)kode_led_set_color(0);
    voice_hush();
}

static void voice(pal_voice_t v, const char *mood)
{
    (void)mood;
    s_voice = v;
}

static void button(pal_btn_t b) { cast((b == BTN_LEFT) ? SP_SHAKE : (b == BTN_RIGHT) ? SP_SPIN : SP_WAVE); }
static void tap(int x, int y) { (void)y; cast((x < 137) ? SP_SHAKE : (x > 273) ? SP_SPIN : SP_WAVE); }

static bool tick(uint32_t now)
{
    static uint32_t last;
    int const       f = atomic_exchange(&s_felt, 0);
    if (f != 0) {
        cast((spell_t)f);
    }
    if (s_spell != SP_NONE && ms_since(now, s_cast_at) > 2600) {
        s_spell = SP_NONE;
        (void)kode_led_set_color(0);
    }
    if (now - last > 50) {
        last = now;
        return true;
    }
    return false;
}

static void wand(float x, float y, float k, float lean, gfx_color_t star)
{
    float const c = cosf(lean), s = sinf(lean);
    gfx_line(x, y, x - 130 * k * s, y + 130 * k * c, 15 * k, GFX_WHITE);
    gfx_line(x - 40 * k * s, y + 40 * k * c, x - 130 * k * s, y + 130 * k * c, 15 * k, 0x7A56D6U);
    gfx_star(x, y, 44 * k, star);
}

static void icon(float cx, float cy)
{
    wand(cx + 12, cy - 14, 0.52f, 0.7f, GFX_YELLOW);
    gfx_star(cx - 32, cy - 24, 9, GFX_WHITE);
    gfx_star(cx + 36, cy + 24, 9, GFX_WHITE);
}

static void draw(uint32_t now)
{
    static const gfx_color_t bow[] = { GFX_CORAL, 0xFF9F45U, GFX_YELLOW, 0x6BCB77U, GFX_SKY, GFX_LILAC };
    float const              t     = (float)ms_since(now, s_cast_at) / 1000.0f;

    if (s_spell == SP_SPIN) {
        for (int i = 0; i < 6; i++) {
            float const r = fminf(t * 420, 250) - (float)i * 26;
            if (r > 0) {
                gfx_ellipse(205, 250, r, r, bow[i]);
            }
        }
        float const r = fminf(t * 420, 250) - 156;
        if (r > 0) {
            gfx_ellipse(205, 250, r, r, GFX_BLACK);
        }
    }
    for (int i = 0; s_spell == SP_WAVE && i < 18; i++) { /* golden stars fly out */
        float const a = (float)i * 0.349f + 0.2f * (float)(i % 3), r = t * (110 + 40 * (float)(i % 4));
        gfx_star(205 + r * cosf(a), 200 + r * sinf(a) + 30 * t * t, fmaxf(20 - 6 * t, 4), (i & 1) ? GFX_YELLOW : 0xFFE9A8U);
    }
    for (int i = 0; s_spell == SP_SHAKE && i < 28; i++) { /* snow comes down */
        float const x = (float)((i * 137) % 390) + 10 + 12 * sinf(t * 3 + (float)i);
        float const y = fmodf((float)((i * 71) % 500) + t * (90 + 20 * (float)(i % 4)), 500);
        gfx_ellipse(x, y, 5 + (float)(i % 3) * 2, 5 + (float)(i % 3) * 2, (i % 4) ? GFX_WHITE : GFX_SKY);
    }
    float const sway = (s_spell == SP_NONE) ? 0.12f * sinf((float)now * 0.003f) : 0.5f * sinf(t * 14) * expf(-t);
    wand(215, 190, 1.25f, 0.45f + sway, (s_spell == SP_SHAKE) ? GFX_SKY : (s_spell == SP_SPIN) ? GFX_PINK : GFX_YELLOW);
    if (s_spell == SP_NONE && s_voice == VOICE_IDLE) {
        (void)gfx_wrap(&gfx_font_body, 205, 384, 300, 2, "Wave me, shake me or spin me!", GFX_WHITE);
    }
}

const pal_app_t app_wand = {
    .id = "wand", .title = "Wand", .color = 0xFF9F45U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .icon = &icon, .open = &open_wand, .close = &close_wand, .tick = &tick, .draw = &draw,
    .button = &button, .tap = &tap, .act = &act, .voice = &voice,
};
