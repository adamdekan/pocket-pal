/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_story.c
 * @brief The story player: new stories from the gateway, heard ones from the card.
 */
#include "pal.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kode.h"

#define FOLDER    "sd/stories"
#define EXT       ".pcm"
#define NAME_CAP  56
#define SAVED_MAX 40
#define PRESETS   4

static const char *const s_presets[PRESETS] = { "The sleepy bear", "A trip to the moon", "The lost teddy", "The kind dragon" };

static char (*s_saved)[NAME_CAP]; /* in PSRAM */
static int  s_n, s_sel;
static char s_title[NAME_CAP]; /* what plays, or played last */
static bool s_making, s_over;

static void scan(void)
{
    kode_file_list_t const *const l = kode_file_list(FOLDER);
    s_n = 0;
    for (uint32_t i = 0; i < l->count && s_n < SAVED_MAX; i++) {
        size_t const n = strlen(l->entries[i].name);
        if (!l->entries[i].is_folder && n > 4 && n < NAME_CAP && l->entries[i].name[0] != '.'
            && 0 == strcasecmp(&l->entries[i].name[n - 4], EXT)) {
            strlcpy(s_saved[s_n++], l->entries[i].name, n - 3);
        }
    }
    if (s_sel >= PRESETS + s_n) {
        s_sel = 0;
    }
}

/* A file name out of a topic: its letters and digits only, so no path can hide in it. */
static void file_name(const char *topic, char *out, size_t cap)
{
    size_t n = 0;
    for (const char *p = topic; *p != '\0' && n + 1 < cap; p++) {
        if (isalnum((unsigned char)*p)) {
            out[n++] = *p;
        } else if (n > 0 && out[n - 1] != ' ') {
            out[n++] = ' ';
        }
    }
    while (n > 0 && out[n - 1] == ' ') {
        n--;
    }
    out[n] = '\0';
    if (n == 0) {
        strlcpy(out, "Story", cap);
    }
    out[0] = (char)toupper((unsigned char)out[0]);
}

static void tell(const char *topic)
{
    char base[NAME_CAP - 8], path[KODE_FILE_PATH_MAX];
    file_name(topic, base, sizeof(base));
    strlcpy(s_title, base, sizeof(s_title));
    (void)snprintf(path, sizeof(path), FOLDER "/%s" EXT, s_title);
    for (int i = 2; i < 100 && kode_file_exists(path); i++) { /* a favourite is never written over */
        (void)snprintf(s_title, sizeof(s_title), "%s %d", base, i);
        (void)snprintf(path, sizeof(path), FOLDER "/%s" EXT, s_title);
    }
    kode_print("story: make %s", s_title);
    audio_stop();
    s_making = true;
    s_over   = false;
    voice_story(topic, path);
}

static void replay(const char *name)
{
    char path[KODE_FILE_PATH_MAX];
    strlcpy(s_title, name, sizeof(s_title));
    (void)snprintf(path, sizeof(path), FOLDER "/%s" EXT, name);
    kode_print("story: replay %s", name);
    s_making = false;
    s_over   = false;
    audio_play(SND_STORY, path, NULL);
}

static bool have(void) { return audio_has(SND_SPEECH) || audio_has(SND_STORY); }

static void stop(void)
{
    if (have()) {
        audio_stop();
    }
    voice_hush();
    s_making = false;
    s_over   = false;
}

static void init(void)
{
    s_saved = calloc(SAVED_MAX, sizeof(*s_saved));
    if (!kode_file_exists(FOLDER)) {
        (void)kode_file_create_folder(FOLDER);
    }
    scan();
    kode_print("story: %d kept", s_n);
}

static const pal_action_t s_actions[] = {
    { "tell", "Have a new bedtime story written and read aloud. It starts by itself a few seconds after your answer.",
      "{\"topic\":{\"type\":\"string\",\"description\":\"What it is about, in at most ten words, with no names of real people\"}}", "[\"topic\"]", true },
    { "replay", "Play a story heard before, from state.story.saved.",
      "{\"title\":{\"type\":\"string\"}}", "[\"title\"]", true },
    { "pause", "Pause the story.", "{}", "[]", false },
    { "resume", "Go on with a paused story.", "{}", "[]", true },
    { "stop", "Stop the story.", "{}", "[]", false },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    if (0 == strcmp(name, "tell")) {
        cJSON const *const t = cJSON_GetObjectItem(args, "topic");
        if (!cJSON_IsString(t) || t->valuestring[0] == '\0' || strlen(t->valuestring) >= PAL_TEXT) {
            strlcpy(out, "topic is missing or too long", cap);
            return false;
        }
        tell(t->valuestring);
        strlcpy(out, "The story is being written and starts after your answer. Do not tell it yourself. Tell the child: Get cosy! Your story starts in a moment.", cap);
        return true;
    }
    if (0 == strcmp(name, "replay")) {
        cJSON const *const t = cJSON_GetObjectItem(args, "title");
        for (int i = 0; cJSON_IsString(t) && i < s_n; i++) {
            if (0 == strcasecmp(s_saved[i], t->valuestring)) {
                replay(s_saved[i]);
                (void)snprintf(out, cap, "%s starts after your answer.", s_saved[i]);
                return true;
            }
        }
        strlcpy(out, "No story with that title is kept.", cap);
        return false;
    }
    if (0 == strcmp(name, "stop")) {
        stop();
        strlcpy(out, "The story has stopped.", cap);
        return true;
    }
    if (!have()) {
        strlcpy(out, "No story is playing.", cap);
        return false;
    }
    bool const pause = 0 == strcmp(name, "pause");
    audio_pause(pause);
    strlcpy(out, pause ? "The story is paused." : "The story goes on after your answer.", cap);
    return true;
}

static void state(cJSON *o)
{
    cJSON *const l = cJSON_AddArrayToObject(o, "saved");
    for (int i = 0; i < s_n; i++) {
        cJSON_AddItemToArray(l, cJSON_CreateString(s_saved[i]));
    }
    cJSON_AddStringToObject(o, "now", s_making ? "being written" : !have() ? "none" : audio_playing() ? "playing" : "paused");
    if (s_making || have()) {
        cJSON_AddStringToObject(o, "title", s_title);
    }
}

static void sound_end(bool ok)
{
    s_making = false;
    s_over   = ok;
    scan();
    shell_redraw();
}

static void button(pal_btn_t b)
{
    int const n = PRESETS + s_n;
    if (b == BTN_UP || b == BTN_DOWN) {
        (void)audio_set_volume(audio_volume() + ((b == BTN_UP) ? 10 : -10));
    } else if (b == BTN_OK) {
        if (s_making) {
            stop();
        } else if (have()) {
            audio_pause(audio_playing());
        } else if (s_over) {
            s_over = false;
        } else if (s_sel < PRESETS) {
            tell(s_presets[s_sel]);
        } else {
            replay(s_saved[s_sel - PRESETS]);
        }
    } else if (!s_making && !have()) {
        s_over = false;
        s_sel  = (s_sel + ((b == BTN_RIGHT) ? 1 : n - 1)) % n;
    } else if (b == BTN_LEFT) {
        stop(); /* back to the shelf */
    }
    shell_redraw();
}

static void tap(int x, int y)
{
    (void)y;
    button((x < 90) ? BTN_LEFT : (x > 320) ? BTN_RIGHT : BTN_OK);
}

static bool tick(uint32_t now)
{
    static uint32_t last;
    if (s_making && have() && audio_begun()) {
        kode_print("story: begins");
        s_making = false;
    }
    if (s_making) {
        shell_stay_awake(); /* it goes dark once the story is heard, not before */
    }
    if (now - last > 80) {
        last = now;
        return true;
    }
    return false;
}

static void book(float x, float y, float k, gfx_color_t cover)
{
    gfx_rrect(x - 52 * k, y - 34 * k, 104 * k, 70 * k, 9 * k, cover);
    gfx_rrect(x - 46 * k, y - 34 * k, 45 * k, 60 * k, 7 * k, GFX_WHITE);
    gfx_rrect(x + 1 * k, y - 34 * k, 45 * k, 60 * k, 7 * k, GFX_WHITE);
    for (int i = 0; i < 3; i++) {
        gfx_line(x - 38 * k, y + (-18 + (float)i * 14) * k, x - 12 * k, y + (-18 + (float)i * 14) * k, 4 * k, GFX_GREY);
    }
    gfx_star(x + 23 * k, y - 4 * k, 14 * k, GFX_YELLOW);
}

static void icon(float cx, float cy) { book(cx, cy, 0.95f, 0x2F7D6BU); }

/* The four covers: a bear, a rocket by the moon, a teddy with a bow, a dragon. */
static void cover(int i, float x, float y, uint32_t now)
{
    float const b = 4 * sinf((float)now * 0.003f);
    y += b;
    if (i == 1) {
        gfx_ellipse(x + 62, y - 46, 40, 40, GFX_YELLOW);
        gfx_ellipse(x + 50, y - 56, 8, 8, 0xE0B040U);
        gfx_ellipse(x + 76, y - 36, 11, 11, 0xE0B040U);
        float const flame[] = { x - 52, y + 62, x - 24, y + 62, x - 38, y + 96 + 2 * b };
        float const fins[]  = { x - 66, y + 64, x - 38, y + 6, x - 10, y + 64 };
        gfx_poly(flame, 3, GFX_CORAL);
        gfx_poly(fins, 3, GFX_CORAL);
        gfx_ellipse(x - 38, y + 6, 26, 62, GFX_WHITE);
        gfx_ellipse(x - 38, y - 10, 13, 13, GFX_SKY);
        return;
    }
    bool const        dragon = i == 3;
    gfx_color_t const fur    = dragon ? 0x4FBF77U : (i == 0) ? 0xA9713FU : 0xD9A066U;
    if (dragon) {
        for (int k = 0; k < 3; k++) {
            float const px = x - 34 + (float)k * 34;
            float const p[] = { px - 15, y - 54, px + 15, y - 54, px, y - 98 + ((k == 1) ? -8 : 4) };
            gfx_poly(p, 3, GFX_YELLOW);
        }
    } else {
        gfx_ellipse(x - 56, y - 54, 26, 26, fur);
        gfx_ellipse(x + 56, y - 54, 26, 26, fur);
        gfx_ellipse(x - 56, y - 54, 14, 14, GFX_PINK);
        gfx_ellipse(x + 56, y - 54, 14, 14, GFX_PINK);
    }
    gfx_ellipse(x, y, 82, 74, fur);
    gfx_ellipse(x, y + 26, 40, 30, dragon ? 0xA6E8B8U : 0xF2D9B8U);
    if (i == 0) { /* asleep */
        gfx_curve(x - 46, y - 10, x - 18, y - 10, 9, 6, 0x1B2A49U);
        gfx_curve(x + 18, y - 10, x + 46, y - 10, 9, 6, 0x1B2A49U);
        gfx_text(&gfx_font_body, (int)x + 98, (int)y - 92, 40, "z", GFX_LILAC);
    } else {
        gfx_ellipse(x - 32, y - 12, 10, 13, 0x1B2A49U);
        gfx_ellipse(x + 32, y - 12, 10, 13, 0x1B2A49U);
        gfx_ellipse(x - 29, y - 17, 4, 4, GFX_WHITE);
        gfx_ellipse(x + 35, y - 17, 4, 4, GFX_WHITE);
    }
    if (dragon) {
        gfx_ellipse(x - 13, y + 18, 5, 6, 0x2A7F49U);
        gfx_ellipse(x + 13, y + 18, 5, 6, 0x2A7F49U);
    } else {
        gfx_ellipse(x, y + 14, 12, 9, 0x4A2C1AU);
    }
    gfx_curve(x - 16, y + 32, x + 16, y + 32, 9, 6, 0x4A2C1AU);
    if (i == 2) {
        float const l[] = { x, y + 82, x - 38, y + 62, x - 38, y + 102 }, r[] = { x, y + 82, x + 38, y + 62, x + 38, y + 102 };
        gfx_poly(l, 3, GFX_CORAL);
        gfx_poly(r, 3, GFX_CORAL);
        gfx_ellipse(x, y + 82, 10, 10, GFX_YELLOW);
    }
}

static void draw(uint32_t now)
{
    if (s_making) {
        float const k = 1.5f + 0.05f * sinf((float)now * 0.005f);
        book(205, 200, k, app_story.color);
        for (int i = 0; i < 6; i++) { /* stars that rise out of the pages */
            float const t = (float)((now / 12 + (uint32_t)i * 40) % 240) / 240.0f;
            gfx_star(205 + 90 * sinf((float)i * 1.9f + t * 2), 150 - 90 * t, 12 * (1 - t) + 2, (i & 1) ? GFX_PINK : GFX_YELLOW);
        }
        gfx_text(&gfx_font_body, 205, 286, 330, "Making your story", GFX_WHITE);
        (void)gfx_wrap(&gfx_font_small, 205, 326, 320, 2, s_title, GFX_GREY);
        return;
    }
    if (have()) {
        bool const on = audio_playing();
        gfx_ellipse(205, 170, 74, 74, GFX_YELLOW);
        gfx_ellipse(240, 154, 64, 64, GFX_BLACK);
        for (int i = 0; i < 7; i++) {
            float const a = (float)i * 0.9f;
            gfx_star(205 + 140 * cosf(a), 170 + 92 * sinf(a), 7 + 3 * sinf((float)now * 0.003f + (float)i * 2), GFX_WHITE);
        }
        (void)gfx_wrap(&gfx_font_title, 205, 278, 330, 2, s_title, GFX_WHITE);
        gfx_text(&gfx_font_small, 205, 392, 260, on ? "Playing" : "Paused", GFX_GREY);
        return;
    }
    if (s_over) {
        book(205, 190, 1.7f, app_story.color);
        gfx_text(&gfx_font_title, 205, 300, 330, "The end", GFX_WHITE);
        return;
    }
    if (s_sel < PRESETS) {
        cover(s_sel, 205, 186, now);
        (void)gfx_wrap(&gfx_font_title, 205, 296, 330, 2, s_presets[s_sel], GFX_WHITE);
        gfx_text(&gfx_font_small, 205, 392, 240, "New story", GFX_GREY);
    } else {
        book(205, 180, 1.8f, app_story.color);
        (void)gfx_wrap(&gfx_font_title, 205, 286, 330, 2, s_saved[s_sel - PRESETS], GFX_WHITE);
        gfx_text(&gfx_font_small, 205, 392, 240, "Heard before", GFX_GREY);
    }
    float const l[] = { 46, 190, 66, 170, 66, 210 }, r[] = { 364, 190, 344, 170, 344, 210 };
    gfx_poly(l, 3, GFX_WHITE);
    gfx_poly(r, 3, GFX_WHITE);
}

const pal_app_t app_story = {
    .id = "story", .title = "Stories", .color = GFX_MINT,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .init = &init, .icon = &icon, .open = &scan, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .sound_end = &sound_end, .quiet = true,
};
