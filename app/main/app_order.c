/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_order.c
 * @brief What comes next?: put two pictures, later three, in the order they happen.
 *
 * Nothing is counted and nothing is wrong: a picture that comes later hops
 * back to its place, and the voice asks again.
 */
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_random.h"
#include "kode.h"

#define DARK    0x1B2A49U
#define FLY_MS  450
#define NOPE_MS 900
#define SHOW_MS 1500 /* a picture, when the whole row is played back */

typedef struct {
    const char *name;                         /* for the agent */
    void (*draw)(float x, float y, float k);  /* about 90 px wide at k = 1 */
} pic_t;

typedef struct {
    int         n;
    pic_t       pic[3]; /* in their true order */
    const char *tale;   /* read aloud when they are in order */
} set_t;

static gfx_color_t s_behind = GFX_PANEL; /* the colour that a bite shows */

static void egg(float x, float y, float k) { gfx_ellipse(x, y, 30 * k, 38 * k, 0xFFF1D6U); }

static void chick(float x, float y, float k)
{
    float const beak[] = { x - 7 * k, y - 8 * k, x + 7 * k, y - 8 * k, x, y + 3 * k };
    gfx_line(x - 10 * k, y + 28 * k, x - 10 * k, y + 41 * k, 4 * k, 0xFF9F45U);
    gfx_line(x + 10 * k, y + 28 * k, x + 10 * k, y + 41 * k, 4 * k, 0xFF9F45U);
    gfx_ellipse(x - 33 * k, y + 6 * k, 10 * k, 16 * k, 0xF2C230U);
    gfx_ellipse(x + 33 * k, y + 6 * k, 10 * k, 16 * k, 0xF2C230U);
    gfx_ellipse(x, y, 33 * k, 33 * k, GFX_YELLOW);
    gfx_ellipse(x - 12 * k, y - 13 * k, 4 * k, 5 * k, DARK);
    gfx_ellipse(x + 12 * k, y - 13 * k, 4 * k, 5 * k, DARK);
    gfx_poly(beak, 3, 0xFF9F45U);
}

static void hatching(float x, float y, float k)
{
    gfx_ellipse(x, y - 8 * k, 22 * k, 22 * k, GFX_YELLOW);
    gfx_ellipse(x - 8 * k, y - 13 * k, 3 * k, 4 * k, DARK);
    gfx_ellipse(x + 8 * k, y - 13 * k, 3 * k, 4 * k, DARK);
    float const beak[]  = { x - 5 * k, y - 8 * k, x + 5 * k, y - 8 * k, x, y - 1 * k };
    float const shell[] = { x - 31 * k, y + 2 * k, x - 20 * k, y + 13 * k, x - 10 * k, y + 2 * k, x, y + 13 * k, x + 10 * k, y + 2 * k,
                            x + 20 * k, y + 13 * k, x + 31 * k, y + 2 * k, x + 24 * k, y + 32 * k, x, y + 40 * k, x - 24 * k, y + 32 * k };
    gfx_poly(beak, 3, 0xFF9F45U);
    gfx_poly(shell, 10, 0xFFF1D6U);
}

static void sock(float x, float y, float k)
{
    gfx_line(x - 8 * k, y - 26 * k, x - 8 * k, y + 16 * k, 28 * k, GFX_CORAL);
    gfx_line(x - 8 * k, y + 20 * k, x + 20 * k, y + 24 * k, 26 * k, GFX_CORAL);
    gfx_rrect(x - 24 * k, y - 42 * k, 32 * k, 13 * k, 5 * k, GFX_WHITE);
    gfx_line(x - 20 * k, y - 14 * k, x + 4 * k, y - 14 * k, 6 * k, GFX_WHITE);
    gfx_line(x - 20 * k, y + 1 * k, x + 4 * k, y + 1 * k, 6 * k, GFX_WHITE);
}

static void shoe(float x, float y, float k)
{
    gfx_rrect(x - 36 * k, y - 22 * k, 38 * k, 46 * k, 10 * k, GFX_SKY);
    gfx_rrect(x - 36 * k, y - 2 * k, 74 * k, 28 * k, 13 * k, GFX_SKY);
    gfx_rrect(x - 40 * k, y + 20 * k, 82 * k, 12 * k, 6 * k, GFX_WHITE);
    gfx_line(x - 4 * k, y - 8 * k, x + 8 * k, y - 1 * k, 5 * k, GFX_WHITE);
    gfx_line(x - 10 * k, y, x + 1 * k, y + 7 * k, 5 * k, GFX_WHITE);
}

static void outside(float x, float y, float k)
{
    gfx_ellipse(x + 22 * k, y - 24 * k, 15 * k, 15 * k, GFX_YELLOW);
    for (int i = 0; i < 8; i++) {
        float const a = (float)i * 0.785f;
        gfx_line(x + (22 + 19 * cosf(a)) * k, y + (-24 + 19 * sinf(a)) * k, x + (22 + 24 * cosf(a)) * k, y + (-24 + 24 * sinf(a)) * k, 3 * k, GFX_YELLOW);
    }
    gfx_line(x - 18 * k, y + 8 * k, x - 18 * k, y + 32 * k, 10 * k, 0x9A6A44U);
    gfx_ellipse(x - 18 * k, y - 8 * k, 23 * k, 24 * k, 0x4FA85CU);
    gfx_rrect(x - 44 * k, y + 28 * k, 88 * k, 12 * k, 6 * k, 0x6BCB77U);
}

static void pot(float x, float y, float k)
{
    float const p[] = { x - 26 * k, y + 14 * k, x + 26 * k, y + 14 * k, x + 18 * k, y + 42 * k, x - 18 * k, y + 42 * k };
    gfx_poly(p, 4, 0xD9794AU);
    gfx_rrect(x - 30 * k, y + 8 * k, 60 * k, 11 * k, 4 * k, 0xB85F35U);
}

static void seed(float x, float y, float k)
{
    pot(x, y, k);
    gfx_ellipse(x, y - 14 * k, 8 * k, 11 * k, 0xC08A4AU);
    gfx_line(x - 16 * k, y - 32 * k, x - 16 * k, y - 22 * k, 3 * k, GFX_GREY); /* it falls in */
    gfx_line(x + 16 * k, y - 32 * k, x + 16 * k, y - 22 * k, 3 * k, GFX_GREY);
}

static void sprout(float x, float y, float k)
{
    gfx_line(x, y + 10 * k, x, y - 14 * k, 5 * k, 0x4FA85CU);
    gfx_ellipse(x - 11 * k, y - 16 * k, 12 * k, 7 * k, 0x6BCB77U);
    gfx_ellipse(x + 11 * k, y - 16 * k, 12 * k, 7 * k, 0x6BCB77U);
    pot(x, y, k);
}

static void flower(float x, float y, float k)
{
    gfx_line(x, y + 10 * k, x, y - 20 * k, 5 * k, 0x4FA85CU);
    gfx_ellipse(x + 11 * k, y - 1 * k, 11 * k, 6 * k, 0x6BCB77U);
    for (int i = 0; i < 6; i++) {
        float const a = (float)i * 1.0472f;
        gfx_ellipse(x + 14 * k * cosf(a), y + (-24 + 14 * sinf(a)) * k, 9 * k, 9 * k, GFX_PINK);
    }
    gfx_ellipse(x, y - 24 * k, 9 * k, 9 * k, GFX_YELLOW);
    pot(x, y, k);
}

static void apple(float x, float y, float k)
{
    gfx_ellipse(x - 13 * k, y + 5 * k, 24 * k, 29 * k, 0xE84545U);
    gfx_ellipse(x + 13 * k, y + 5 * k, 24 * k, 29 * k, 0xE84545U);
    gfx_line(x, y - 18 * k, x + 5 * k, y - 36 * k, 5 * k, 0x7A4A2AU);
    gfx_ellipse(x + 17 * k, y - 31 * k, 11 * k, 6 * k, 0x6BCB77U);
}

static void bitten(float x, float y, float k)
{
    apple(x, y, k);
    gfx_ellipse(x + 36 * k, y - 4 * k, 12 * k, 12 * k, s_behind);
    gfx_ellipse(x + 38 * k, y + 13 * k, 12 * k, 12 * k, s_behind);
}

static void core(float x, float y, float k)
{
    gfx_rrect(x - 8 * k, y - 18 * k, 16 * k, 44 * k, 5 * k, 0xFFF1D6U);
    gfx_ellipse(x, y - 18 * k, 20 * k, 9 * k, 0xE84545U);
    gfx_ellipse(x, y + 28 * k, 20 * k, 9 * k, 0xE84545U);
    gfx_line(x, y - 22 * k, x + 5 * k, y - 38 * k, 5 * k, 0x7A4A2AU);
    gfx_ellipse(x, y + 3 * k, 3 * k, 5 * k, 0x7A4A2AU);
}

static void one_ball(float x, float y, float k) { gfx_ellipse(x, y + 18 * k, 25 * k, 24 * k, GFX_WHITE); }

static void two_balls(float x, float y, float k)
{
    one_ball(x, y, k);
    gfx_ellipse(x, y - 17 * k, 17 * k, 17 * k, 0xE3EEF8U);
}

static void snowman(float x, float y, float k)
{
    two_balls(x, y, k);
    float const nose[] = { x, y - 19 * k, x, y - 12 * k, x + 17 * k, y - 14 * k };
    gfx_rrect(x - 19 * k, y - 34 * k, 38 * k, 6 * k, 3 * k, 0x5B6CE0U);
    gfx_rrect(x - 12 * k, y - 50 * k, 24 * k, 19 * k, 4 * k, 0x5B6CE0U);
    gfx_ellipse(x - 6 * k, y - 22 * k, 2.5f * k, 3 * k, DARK);
    gfx_ellipse(x + 6 * k, y - 22 * k, 2.5f * k, 3 * k, DARK);
    gfx_poly(nose, 3, 0xFF9F45U);
    gfx_line(x - 24 * k, y + 8 * k, x - 41 * k, y - 8 * k, 4 * k, 0x9A6A44U);
    gfx_line(x + 24 * k, y + 8 * k, x + 41 * k, y - 8 * k, 4 * k, 0x9A6A44U);
    gfx_ellipse(x, y + 10 * k, 3 * k, 3 * k, DARK);
    gfx_ellipse(x, y + 21 * k, 3 * k, 3 * k, DARK);
}

/* Two pictures first, then three. */
static const set_t s_sets[] = {
    { 2, { { "egg", &egg }, { "chick", &chick } }, "First there is an egg. Then, peep peep, a chick!" },
    { 2, { { "sock", &sock }, { "shoe", &shoe } }, "First the sock. Then the shoe!" },
    { 2, { { "apple", &apple }, { "core", &core } }, "First an apple. Munch, munch, all gone!" },
    { 3, { { "sock", &sock }, { "shoe", &shoe }, { "outside", &outside } }, "Sock on, shoe on, and out we go!" },
    { 3, { { "seed", &seed }, { "sprout", &sprout }, { "flower", &flower } }, "A seed, a little sprout, and a big flower!" },
    { 3, { { "egg", &egg }, { "hatching", &hatching }, { "chick", &chick } }, "An egg. Crack, crack! Hello, chick!" },
    { 3, { { "apple", &apple }, { "bitten apple", &bitten }, { "core", &core } }, "An apple. One big bite. All gone!" },
    { 3, { { "snowball", &one_ball }, { "two snowballs", &two_balls }, { "snowman", &snowman } }, "One ball, two balls, a snowman!" },
};
#define N_SETS ((int)(sizeof(s_sets) / sizeof(s_sets[0])))

typedef enum { M_PICK, M_FLY, M_NOPE, M_SHOW } phase_t;

static int         s_set;
static int         s_card[3];  /* which picture lies at each place below */
static int         s_put;      /* how many are in the row above */
static int         s_at;       /* the place the pad is at */
static phase_t     s_mode;
static uint32_t    s_since;
static pal_voice_t s_voice;

static const char *question(void)
{
    return (s_put == 0) ? "What comes first?" : (s_put == s_sets[s_set].n - 1) ? "What comes last?" : "What comes next?";
}

static void mode(phase_t m)
{
    s_mode  = m;
    s_since = kode_uptime_ms();
    shell_redraw();
}

/* From the place at i, the next one that still has a picture. */
static int still(int i, int by)
{
    int const n = s_sets[s_set].n;
    for (int k = 0; k < n; k++) {
        i = (i + by + n) % n;
        if (s_card[i] >= s_put) {
            break;
        }
    }
    return i;
}

static void deal(int set)
{
    int const n = s_sets[set].n;
    s_set = set;
    s_put = 0;
    s_at  = 0;
    int const by = 1 + (int)(esp_random() % (uint32_t)(n - 1)); /* never in order already */
    for (int i = 0; i < n; i++) {
        s_card[i] = (i + by) % n;
    }
    kode_print("order: set %d: %s %s %s", set + 1, s_sets[set].pic[s_card[0]].name, s_sets[set].pic[s_card[1]].name,
               (n > 2) ? s_sets[set].pic[s_card[2]].name : "");
    voice_hush();
    if (!shell_agent_acting()) {
        voice_narrate(question());
    }
    mode(M_PICK);
}

static bool pick(int at)
{
    const pic_t *const p = &s_sets[s_set].pic[s_card[at]];
    s_at = at;
    voice_hush();
    if (s_card[at] != s_put) {
        kode_print("order: %s hops back", p->name);
        fx_play(FX_HMM);
        if (!shell_agent_acting()) {
            voice_narrate((s_put == 0) ? "Hmm, something comes before that. What comes first?" : "Hmm, something comes before that. What comes next?");
        }
        mode(M_NOPE);
        return false;
    }
    kode_print("order: %s", p->name);
    s_put++;
    fx_play(FX_STEP);
    (void)kode_haptic_play(KODE_HAPTIC_CLICK);
    mode(M_FLY);
    return true;
}

static const pal_action_t s_actions[] = {
    { "start", "Open the picture game What comes next, with new pictures to put in order.", "{}", "[]", true },
    { "pick", "The child named a picture for the row: use the name from the state. Never pick for the child.",
      "{\"picture\":{\"type\":\"string\"}}", "[\"picture\"]", true },
};

static bool act(const char *name, const cJSON *args, char *out, size_t cap)
{
    const set_t *const set = &s_sets[s_set];
    if (0 == strcmp(name, "start")) {
        deal((s_mode == M_SHOW || s_put > 0) ? (s_set + 1) % N_SETS : s_set);
        (void)snprintf(out, cap, "The pictures are on the screen. Ask the child: %s", question());
        return true;
    }
    cJSON const *const p = cJSON_GetObjectItem(args, "picture");
    for (int i = 0; s_mode != M_SHOW && cJSON_IsString(p) && i < set->n; i++) {
        if (s_card[i] >= s_put && 0 == strcasecmp(p->valuestring, set->pic[s_card[i]].name)) {
            if (!pick(i)) {
                (void)snprintf(out, cap, "Something comes before the %s. Say so kindly, do not tell which, and never say wrong. Ask: %s",
                               p->valuestring, question());
            } else if (s_put == set->n) {
                (void)snprintf(out, cap, "The row is done. Say: %s", set->tale);
            } else {
                (void)snprintf(out, cap, "The %s is in the row. Ask the child: %s", p->valuestring, question());
            }
            return true;
        }
    }
    strlcpy(out, "That picture is not on the screen. Ask the child to choose one of the pictures.", cap);
    return false;
}

static void state(cJSON *o)
{
    cJSON *const a = cJSON_AddArrayToObject(o, "pictures");
    for (int i = 0; i < s_sets[s_set].n; i++) {
        if (s_card[i] >= s_put) {
            cJSON_AddItemToArray(a, cJSON_CreateString(s_sets[s_set].pic[s_card[i]].name));
        }
    }
}

static void init(void) { s_card[0] = 1; }

static void open_order(void)
{
    if (!shell_agent_acting()) {
        deal(s_set);
    }
}

static void close_order(void)
{
    if (s_mode == M_SHOW || s_put >= s_sets[s_set].n) {
        s_set = (s_set + 1) % N_SETS;
        s_put = 0;
        s_mode = M_PICK;
    }
    voice_hush();
}

static void button(pal_btn_t b)
{
    if (s_mode == M_SHOW) {
        if (b == BTN_OK || b == BTN_RIGHT) {
            deal((s_set + 1) % N_SETS);
        }
    } else if (s_mode == M_FLY) {
        return;
    } else if (b == BTN_OK || b == BTN_UP) {
        (void)pick(s_at);
    } else if (b != BTN_DOWN) {
        s_at = still(s_at, (b == BTN_LEFT) ? -1 : 1);
        fx_play(FX_STEP);
        shell_redraw();
    }
}

static float place(int i) { return 205 + ((float)i - (float)(s_sets[s_set].n - 1) / 2) * 122; }

static void tap(int x, int y)
{
    if (s_mode == M_SHOW) {
        button(BTN_OK);
        return;
    }
    for (int i = 0; s_mode != M_FLY && y > 220 && i < s_sets[s_set].n; i++) {
        if (fabsf((float)x - place(i)) < 60 && s_card[i] >= s_put) {
            (void)pick(i);
            return;
        }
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
    if (s_mode == M_FLY && t > FLY_MS) {
        if (s_put >= s_sets[s_set].n) {
            kode_print("order: done");
            (void)kode_haptic_play(KODE_HAPTIC_SUCCESS);
            fx_play(FX_TADA);
            if (s_voice != VOICE_THINK) { /* else the agent tells it */
                voice_narrate(s_sets[s_set].tale);
            }
            mode(M_SHOW);
        } else {
            s_at = still(s_at, 1);
            if (s_voice != VOICE_THINK) {
                voice_narrate(question());
            }
            mode(M_PICK);
        }
    } else if (s_mode == M_NOPE && t > NOPE_MS) {
        mode(M_PICK);
    }
    if (now - last > 50) {
        last = now;
        return true;
    }
    return false;
}

static void card(float x, float y, float r, int pic, gfx_color_t edge)
{
    if (edge != 0) {
        gfx_rrect(x - r - 5, y - r - 5, 2 * r + 10, 2 * r + 10, 24, edge);
    }
    gfx_rrect(x - r, y - r, 2 * r, 2 * r, 20, GFX_PANEL);
    s_sets[s_set].pic[pic].draw(x, y, r / 54);
}

static void icon(float cx, float cy)
{
    gfx_rrect(cx - 54, cy - 26, 50, 56, 12, GFX_WHITE);
    gfx_rrect(cx + 6, cy - 26, 50, 56, 12, GFX_WHITE);
    egg(cx - 29, cy + 2, 0.55f);
    gfx_curve(cx - 45, cy + 2, cx - 13, cy + 2, 22, 2, 0xE0C89AU);
    chick(cx + 31, cy + 2, 0.55f);
}

static void draw(uint32_t now)
{
    int const   n = s_sets[s_set].n;
    float const t = (float)ms_since(now, s_since), f = (float)now / 1000.0f;

    s_behind = (s_mode == M_SHOW) ? GFX_BLACK : GFX_PANEL;
    if (s_mode == M_SHOW) { /* the row plays itself, one big picture after another */
        int const   i = (int)(t / SHOW_MS) % (n + 1);
        float const u = fmodf(t, SHOW_MS) / SHOW_MS, pop = 1 + 0.35f * expf(-u * 6) * sinf(u * 22);
        for (int k = 0; k < 10; k++) {
            float const a = (float)k * 0.628f + f * 0.4f;
            gfx_star(205 + 176 * cosf(a), 176 + 146 * sinf(a), (k & 1) ? 12 : 8, (k % 3) ? GFX_YELLOW : GFX_PINK);
        }
        if (i < n) {
            s_sets[s_set].pic[i].draw(205, 176, 2.1f * pop);
        } else {
            for (int k = 0; k < n; k++) {
                s_sets[s_set].pic[k].draw(place(k), 176 - 10 * fabsf(sinf(f * 6 + (float)k)), 1.05f);
            }
        }
        if (s_voice == VOICE_IDLE) {
            float const go[] = { 192, 372, 192, 416, 226, 394 };
            gfx_ellipse(205, 394, 38, 38, 0x2F7BFFU);
            gfx_poly(go, 3, GFX_WHITE);
        }
        return;
    }
    gfx_text(&gfx_font_body, 205, 26, 300, question(), GFX_WHITE);
    for (int i = 0; i < n; i++) {
        bool const here = i == s_put && s_mode == M_PICK;
        if (i < s_put - (s_mode == M_FLY ? 1 : 0)) {
            card(place(i), 134, 52, i, 0);
        } else {
            gfx_rrect(place(i) - 52, 82, 104, 104, 20, here ? GFX_MINT : GFX_GREY);
            gfx_rrect(place(i) - 48, 86, 96, 96, 17, GFX_BLACK);
            gfx_text(&gfx_font_title, (int)place(i), 116, 60, "?", here ? GFX_MINT : GFX_GREY);
        }
        if (i > 0) {
            float const a[] = { place(i) - 65, 126, place(i) - 65, 142, place(i) - 56, 134 };
            gfx_poly(a, 3, GFX_WHITE);
        }
    }
    for (int i = 0; i < n; i++) {
        float x = place(i), y = 290;
        if (s_mode == M_FLY && i == s_at) {
            float const u = fminf(t / FLY_MS, 1), s = u * u * (3 - 2 * u);
            x += (place(s_put - 1) - x) * s;
            y += (134 - y) * s;
            card(x, y, 54 - 2 * s, s_card[i], 0);
        } else if (s_card[i] >= s_put) {
            bool const on = i == s_at;
            if (s_mode == M_NOPE && on) {
                y -= 26 * fabsf(sinf(t * 0.009f)) * expf(-t / 500);
            } else if (on) {
                y -= 4 + 4 * sinf(f * 5);
            }
            card(x, y, 54, s_card[i], on ? GFX_YELLOW : 0);
        }
    }
}

const pal_app_t app_order = {
    .id = "order", .title = "What next", .color = 0x2FB5A0U,
    .actions = s_actions, .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .init = &init, .icon = &icon, .open = &open_order, .close = &close_order, .tick = &tick, .draw = &draw,
    .button = &button, .tap = &tap, .act = &act, .state = &state, .voice = &voice,
};
