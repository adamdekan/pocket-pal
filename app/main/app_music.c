/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_music.c
 * @brief The music player: the MP3s of sd/music.
 */
#include "pal.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kode.h"

#define FOLDER     "sd/music"
#define SONGS_MAX  100
#define NAME_MAX_B 72 /* folder, name and ".mp3" fit in a path */
#define TOLD_MAX   40 /* songs the agent is told by name */

static char (*s_names)[NAME_MAX_B];
static int   s_n, s_at;

static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

static void scan(void)
{
    uint32_t skip = 0;
    bool     more = true;
    s_n           = 0;
    while (more && s_n < SONGS_MAX) {
        kode_file_list_t const *const l = kode_file_list_from(FOLDER, skip);
        for (uint32_t i = 0; i < l->count && s_n < SONGS_MAX; i++) {
            kode_file_entry_t const *const f = &l->entries[i];
            size_t const                   n = strlen(f->name);
            /* "._x.mp3" is what a Mac leaves beside x.mp3 */
            if (!f->is_folder && !f->name_cut && n > 4 && n < NAME_MAX_B && f->name[0] != '.'
                && 0 == strcasecmp(&f->name[n - 4], ".mp3")) {
                strcpy(s_names[s_n++], f->name);
            }
        }
        skip += l->count;
        more = l->more && l->count > 0;
    }
    qsort(s_names, (size_t)s_n, sizeof(s_names[0]), &by_name);
    if (s_at >= s_n) {
        s_at = 0;
    }
}

static void title(int i, char *out, size_t cap)
{
    strlcpy(out, s_names[i], cap);
    size_t const n = strlen(out);
    if (n > 4) {
        out[n - 4] = '\0';
    }
    for (char *p = out; *p != '\0'; p++) {
        if (*p == '_') {
            *p = ' ';
        }
    }
}

static void play(int i)
{
    char path[KODE_FILE_PATH_MAX];
    s_at = (i + s_n) % s_n;
    (void)snprintf(path, sizeof(path), FOLDER "/%s", s_names[s_at]);
    kode_print("music: play %s", s_names[s_at]);
    audio_play(SND_MP3, path, NULL);
}

static void toggle(void)
{
    if (s_n > 0) {
        if (audio_has(SND_MP3)) {
            audio_pause(audio_playing());
        } else {
            play(s_at);
        }
    }
}

/* How well a song fits what was asked: the letters of the longest words they share. */
static int score(const char *want, int i)
{
    char name[NAME_MAX_B], w[PAL_TEXT];
    int  sum = 0;
    title(i, name, sizeof(name));
    for (char *p = name; *p != '\0'; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    strlcpy(w, want, sizeof(w));
    for (char *p = w; *p != '\0'; p++) {
        *p = isalnum((unsigned char)*p) ? (char)tolower((unsigned char)*p) : ' ';
    }
    char *save = NULL;
    for (char *t = strtok_r(w, " ", &save); NULL != t; t = strtok_r(NULL, " ", &save)) {
        if (strlen(t) > 2 && NULL != strstr(name, t)) {
            sum += (int)strlen(t);
        }
    }
    return sum;
}

static void init(void)
{
    s_names = calloc(SONGS_MAX, sizeof(*s_names));
    scan();
    kode_print("music: %d songs", s_n);
}

static const pal_action_t s_actions[] = {
    { "play", "Play music. Only when the child asks for music or a song.",
      "{\"song\":{\"type\":\"string\",\"description\":\"The name in state.music.songs that fits best, or any\"}}", "[\"song\"]", true },
    { "pause", "Pause the music.", "{}", "[]", false },
    { "next", "Play the next song.", "{}", "[]", true },
    { "previous", "Play the song before.", "{}", "[]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    char t[NAME_MAX_B];
    if (s_n == 0) {
        scan();
    }
    if (s_n == 0) {
        strlcpy(out, "There are no songs on the card yet.", cap);
        return false;
    }
    if (0 == strcmp(name, "pause")) {
        audio_pause(true);
        strlcpy(out, "The music is paused.", cap);
        return true;
    }
    if (0 == strcmp(name, "next")) {
        play(s_at + 1);
    } else if (0 == strcmp(name, "previous")) {
        play(s_at - 1);
    } else {
        cJSON const *const song = cJSON_GetObjectItem(args, "song");
        if (cJSON_IsString(song) && song->valuestring[0] != '\0' && 0 != strcasecmp(song->valuestring, "any")) {
            int best = 0, at = -1;
            for (int i = 0; i < s_n; i++) {
                int const k = score(song->valuestring, i);
                if (k > best) {
                    best = k;
                    at   = i;
                }
            }
            if (at < 0) {
                strlcpy(out, "No song with that name on the card.", cap);
                return false;
            }
            play(at);
        } else if (audio_has(SND_MP3)) {
            audio_pause(false);
        } else {
            play(s_at);
        }
    }
    title(s_at, t, sizeof(t));
    (void)snprintf(out, cap, "Now playing: %s. It starts when you have finished speaking.", t);
    return true;
}

static void state(cJSON *o)
{
    char         t[NAME_MAX_B];
    cJSON *const l = cJSON_AddArrayToObject(o, "songs");
    for (int i = 0; i < s_n && i < TOLD_MAX; i++) {
        title(i, t, sizeof(t));
        cJSON_AddItemToArray(l, cJSON_CreateString(t));
    }
    if (s_n > 0 && audio_has(SND_MP3)) {
        title(s_at, t, sizeof(t));
        cJSON_AddStringToObject(o, "song_now", t);
        cJSON_AddBoolToObject(o, "playing", audio_playing());
    }
}

static void sound_end(bool ok)
{
    if (s_n > 1 && ok) {
        play(s_at + 1);
    }
    shell_redraw();
}

static void button(pal_btn_t b)
{
    if (b == BTN_OK) {
        toggle();
    } else if (b == BTN_UP || b == BTN_DOWN) {
        (void)audio_set_volume(audio_volume() + ((b == BTN_UP) ? 10 : -10));
    } else if (s_n > 0) {
        play(s_at + ((b == BTN_RIGHT) ? 1 : -1));
    }
    shell_redraw();
}

static void tap(int x, int y)
{
    if (y > 330) {
        button((x < 150) ? BTN_LEFT : (x > 260) ? BTN_RIGHT : BTN_OK);
    }
}

static void note(float x, float y, float k, gfx_color_t c)
{
    gfx_ellipse(x - 20 * k, y + 22 * k, 13 * k, 10 * k, c);
    gfx_ellipse(x + 22 * k, y + 14 * k, 13 * k, 10 * k, c);
    gfx_line(x - 10 * k, y + 20 * k, x - 10 * k, y - 26 * k, 6 * k, c);
    gfx_line(x + 32 * k, y + 12 * k, x + 32 * k, y - 34 * k, 6 * k, c);
    gfx_line(x - 10 * k, y - 26 * k, x + 32 * k, y - 34 * k, 12 * k, c);
}

static void icon(float cx, float cy) { note(cx - 4, cy + 4, 1, GFX_WHITE); }

static bool tick(uint32_t now)
{
    static uint32_t last;
    if (audio_playing() && now - last > 80) {
        last = now;
        return true;
    }
    return false;
}

static void triangle(float x, float y, float r, float dir, gfx_color_t c)
{
    float const p[] = { x - dir * r * 0.6f, y - r, x + dir * r, y, x - dir * r * 0.6f, y + r };
    gfx_poly(p, 3, c);
}

static void draw(uint32_t now)
{
    char       t[NAME_MAX_B], v[24];
    bool const on = audio_playing() && audio_has(SND_MP3);

    if (s_n == 0) {
        note(205, 180, 2, app_music.color);
        gfx_text(&gfx_font_title, 205, 260, 340, "No songs yet", GFX_WHITE);
        (void)gfx_wrap(&gfx_font_body, 205, 316, 330, 3, "Put MP3 files in the music folder of the card", GFX_GREY);
        return;
    }
    /* a record with bars that dance around it */
    int const lv = on ? audio_level() : 0;
    for (int i = 0; i < 24; i++) {
        float const a = (float)i * 6.2832f / 24, w = 4 + (float)lv * 0.3f * (0.6f + 0.4f * sinf((float)i * 2.1f + (float)now * 0.012f));
        gfx_line(205 + 88 * cosf(a), 150 + 88 * sinf(a), 205 + (88 + w) * cosf(a), 150 + (88 + w) * sinf(a), 7,
                 (i % 2) ? GFX_PINK : GFX_YELLOW);
    }
    gfx_ellipse(205, 150, 76, 76, app_music.color);
    note(201, 154, 1.2f, GFX_WHITE);

    title(s_at, t, sizeof(t));
    gfx_text(&gfx_font_title, 205, 262, 350, t, GFX_WHITE);
    gfx_rrect(75, 322, 260, 8, 4, GFX_PANEL);
    gfx_rrect(75, 322, 8 + 252.0f * (float)audio_progress() / 1000.0f, 8, 4, GFX_YELLOW);

    triangle(110, 392, 20, -1, GFX_WHITE);
    triangle(300, 392, 20, 1, GFX_WHITE);
    gfx_ellipse(205, 392, 42, 42, GFX_YELLOW);
    if (on) {
        gfx_rrect(188, 374, 12, 36, 4, GFX_BLACK);
        gfx_rrect(210, 374, 12, 36, 4, GFX_BLACK);
    } else {
        triangle(207, 392, 20, 1, GFX_BLACK);
    }
    (void)snprintf(v, sizeof(v), "Volume %d", audio_volume());
    gfx_text(&gfx_font_small, 205, 442, 200, v, GFX_GREY);
}

const pal_app_t app_music = {
    .id = "music", .title = "Music", .color = GFX_CORAL,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .init = &init, .icon = &icon, .open = &scan, .tick = &tick, .draw = &draw, .button = &button, .tap = &tap,
    .act = &act, .state = &state, .sound_end = &sound_end,
};
