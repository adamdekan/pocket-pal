/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file gfx.c
 * @brief Smooth shapes and text on a frame in memory.
 */
#include "gfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "kode.h"

static uint16_t      *s_px;     /* the frame, RGB565, in PSRAM */
static kode_canvas_t  s_canvas; /* the whole glass */

bool gfx_init(void)
{
    s_px = calloc((size_t)GFX_W * GFX_H, sizeof(*s_px));
    if (NULL == s_px || !kode_screen_new(NULL)) {
        return false;
    }
    s_canvas = kode_screen_add_canvas(GFX_W, GFX_H);
    return 0U != s_canvas;
}

uint32_t gfx_canvas(void) { return s_canvas; }

void gfx_show(void)
{
    (void)kode_draw_pixels(s_canvas, 0, 0, GFX_W, GFX_H, s_px, GFX_W);
}

static inline uint16_t to565(gfx_color_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800U) | ((c >> 5) & 0x07E0U) | ((c >> 3) & 0x001FU));
}

/* Mix colour c over pixel p; a is 0 to 32. */
static inline void blend(uint16_t *p, uint32_t c565, uint32_t a)
{
    uint32_t const fg = (c565 | (c565 << 16)) & 0x07E0F81FU;
    uint32_t const bg = (*p | ((uint32_t)*p << 16)) & 0x07E0F81FU;
    uint32_t const m  = ((((fg - bg) * a) >> 5) + bg) & 0x07E0F81FU;
    *p = (uint16_t)(m | (m >> 16));
}

static inline void cover(int x, int y, uint16_t c, float a)
{
    if (a >= 1.0f) {
        s_px[y * GFX_W + x] = c;
    } else if (a > 0.0f) {
        blend(&s_px[y * GFX_W + x], c, (uint32_t)(a * 32.0f));
    }
}

typedef struct { int x0, y0, x1, y1; } box_t;

static box_t clip(float x0, float y0, float x1, float y1)
{
    box_t b = { (int)floorf(x0), (int)floorf(y0), (int)ceilf(x1), (int)ceilf(y1) };
    if (b.x0 < 0) { b.x0 = 0; }
    if (b.y0 < 0) { b.y0 = 0; }
    if (b.x1 > GFX_W - 1) { b.x1 = GFX_W - 1; }
    if (b.y1 > GFX_H - 1) { b.y1 = GFX_H - 1; }
    return b;
}

void gfx_clear(gfx_color_t c)
{
    uint16_t const v = to565(c);
    for (int i = 0; i < GFX_W * GFX_H; i++) {
        s_px[i] = v;
    }
}

void gfx_ellipse(float cx, float cy, float rx, float ry, gfx_color_t c)
{
    if (rx < 0.5f || ry < 0.5f) {
        return;
    }
    uint16_t const v = to565(c);
    box_t const    b = clip(cx - rx - 1, cy - ry - 1, cx + rx + 1, cy + ry + 1);
    for (int y = b.y0; y <= b.y1; y++) {
        float const dy = ((float)y - cy) / ry;
        for (int x = b.x0; x <= b.x1; x++) {
            float const dx = ((float)x - cx) / rx;
            float const q  = dx * dx + dy * dy;
            if (q > 1.6f && rx > 4 && ry > 4) {
                continue;
            }
            /* distance to the edge, first order: f / |grad f| */
            float const g = 2.0f * sqrtf(dx * dx / (rx * rx) + dy * dy / (ry * ry));
            cover(x, y, v, (g < 1e-6f) ? 1.0f : 0.5f - (q - 1.0f) / g);
        }
    }
}

void gfx_rrect(float x, float y, float w, float h, float r, gfx_color_t c)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    r = fminf(r, fminf(w, h) / 2);
    uint16_t const v  = to565(c);
    float const    mx = x + w / 2, my = y + h / 2, hx = w / 2 - r, hy = h / 2 - r;
    box_t const    b  = clip(x - 1, y - 1, x + w + 1, y + h + 1);
    for (int j = b.y0; j <= b.y1; j++) {
        float const qy = fmaxf(fabsf((float)j - my) - hy, 0);
        for (int i = b.x0; i <= b.x1; i++) {
            float const qx = fmaxf(fabsf((float)i - mx) - hx, 0);
            float const d  = (qx == 0) ? qy : (qy == 0) ? qx : sqrtf(qx * qx + qy * qy);
            cover(i, j, v, 0.5f + r - d);
        }
    }
}

void gfx_line(float x0, float y0, float x1, float y1, float t, gfx_color_t c)
{
    uint16_t const v  = to565(c);
    float const    r  = t / 2, dx = x1 - x0, dy = y1 - y0;
    float const    l2 = dx * dx + dy * dy;
    box_t const    b  = clip(fminf(x0, x1) - r - 1, fminf(y0, y1) - r - 1, fmaxf(x0, x1) + r + 1, fmaxf(y0, y1) + r + 1);
    for (int j = b.y0; j <= b.y1; j++) {
        for (int i = b.x0; i <= b.x1; i++) {
            float const px = (float)i - x0, py = (float)j - y0;
            float const u  = (l2 > 0) ? fminf(fmaxf((px * dx + py * dy) / l2, 0), 1) : 0;
            float const ex = px - u * dx, ey = py - u * dy;
            cover(i, j, v, 0.5f + r - sqrtf(ex * ex + ey * ey));
        }
    }
}

void gfx_curve(float x0, float y0, float x1, float y1, float sag, float t, gfx_color_t c)
{
    float px = x0, py = y0;
    for (int i = 1; i <= 14; i++) {
        float const u = (float)i / 14.0f;
        float const x = x0 + (x1 - x0) * u;
        float const y = y0 + (y1 - y0) * u + 4.0f * sag * u * (1.0f - u);
        gfx_line(px, py, x, y, t, c);
        px = x;
        py = y;
    }
}

void gfx_poly(const float *xy, int n, gfx_color_t c)
{
    float top = 1e9f, bot = -1e9f;
    for (int i = 0; i < n; i++) {
        top = fminf(top, xy[2 * i + 1]);
        bot = fmaxf(bot, xy[2 * i + 1]);
    }
    uint16_t const v = to565(c);
    box_t const    b = clip(0, top, GFX_W, bot);
    static float   acc[GFX_W + 2]; /* the UI task's alone */
    for (int y = b.y0; y <= b.y1; y++) {
        memset(acc, 0, sizeof(acc));
        for (int s = 0; s < 4; s++) { /* four sub-rows, each with exact ends */
            float const sy = (float)y - 0.375f + 0.25f * (float)s;
            float       hit[24];
            int         k = 0;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                float const yi = xy[2 * i + 1], yj = xy[2 * j + 1];
                if ((yi > sy) != (yj > sy) && k < 24) {
                    float const x = xy[2 * i] + (sy - yi) / (yj - yi) * (xy[2 * j] - xy[2 * i]);
                    int         m = k++;
                    while (m > 0 && hit[m - 1] > x) {
                        hit[m] = hit[m - 1];
                        m--;
                    }
                    hit[m] = x;
                }
            }
            for (int i = 0; i + 1 < k; i += 2) {
                float const a = fmaxf(hit[i] + 0.5f, 0), e = fminf(hit[i + 1] + 0.5f, GFX_W);
                for (int x = (int)a; x < GFX_W && (float)x < e; x++) {
                    acc[x] += 0.25f * (fminf(e, (float)x + 1) - fmaxf(a, (float)x));
                }
            }
        }
        for (int x = 0; x < GFX_W; x++) {
            cover(x, y, v, (acc[x] > 0.98f) ? 1.0f : acc[x]);
        }
    }
}

void gfx_star(float cx, float cy, float r, gfx_color_t c)
{
    float xy[20];
    for (int i = 0; i < 10; i++) {
        float const a = (float)i * (float)M_PI / 5.0f - (float)M_PI / 2.0f;
        float const q = (i & 1) ? r * 0.5f : r;
        xy[2 * i]     = cx + q * cosf(a);
        xy[2 * i + 1] = cy + q * sinf(a);
    }
    gfx_poly(xy, 10, c);
}

void gfx_heart(float cx, float cy, float r, gfx_color_t c)
{
    float xy[48];
    for (int i = 0; i < 24; i++) {
        float const a = (float)i * (float)M_PI / 12.0f, s = sinf(a);
        xy[2 * i]     = cx + r * s * s * s;
        xy[2 * i + 1] = cy - r / 16.0f * (13 * cosf(a) - 5 * cosf(2 * a) - 2 * cosf(3 * a) - cosf(4 * a));
    }
    gfx_poly(xy, 24, c);
}

static const gfx_glyph_t *glyph(const gfx_font_t *f, char ch)
{
    return &f->gl[(ch >= 32 && ch < 127) ? ch - 32 : '?' - 32];
}

static int width_n(const gfx_font_t *f, const char *s, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++) {
        w += glyph(f, s[i])->adv;
    }
    return w;
}

int gfx_text_w(const gfx_font_t *f, const char *s)
{
    return width_n(f, s, (int)strlen(s));
}

static int put_n(const gfx_font_t *f, int x, int y, const char *s, int n, gfx_color_t c)
{
    uint16_t const v = to565(c);
    for (int i = 0; i < n; i++) {
        gfx_glyph_t const *g  = glyph(f, s[i]);
        uint8_t const     *p  = &f->px[g->at];
        int const          bw = (g->w + 1) / 2;
        for (int j = 0; j < f->h; j++) {
            int const py = y + j;
            for (int k = 0; k < g->w && py >= 0 && py < GFX_H; k++) {
                uint32_t const a  = (p[j * bw + k / 2] >> ((k & 1) ? 0 : 4)) & 15U;
                int const      px = x - 1 + k;
                if (a != 0U && px >= 0 && px < GFX_W) {
                    blend(&s_px[py * GFX_W + px], v, (a * 32U + 7U) / 15U);
                }
            }
        }
        x += g->adv;
    }
    return x;
}

static void line_n(const gfx_font_t *f, int cx, int y, int max_w, const char *s, int n, bool dots, gfx_color_t c)
{
    int w = width_n(f, s, n);
    int const dw = gfx_text_w(f, "...");
    if (w > max_w) {
        dots = true;
    }
    if (dots) {
        while (n > 0 && w + dw > max_w) {
            w -= glyph(f, s[--n])->adv;
        }
        w += dw;
    }
    int const x = put_n(f, cx - w / 2, y, s, n, c);
    if (dots) {
        (void)put_n(f, x, y, "...", 3, c);
    }
}

void gfx_text(const gfx_font_t *f, int cx, int y, int max_w, const char *s, gfx_color_t c)
{
    line_n(f, cx, y, max_w, s, (int)strlen(s), false, c);
}

int gfx_wrap(const gfx_font_t *f, int cx, int y, int max_w, int lines, const char *s, gfx_color_t c)
{
    int used = 0;
    while (*s != '\0' && lines-- > 0) {
        int n = 0, cut = 0;
        while (s[n] != '\0' && width_n(f, s, n + 1) <= max_w) {
            n++;
            if (s[n] == ' ' || s[n] == '\0') {
                cut = n;
            }
        }
        if (cut == 0) {
            cut = (n > 0) ? n : 1;
        }
        bool const more = (lines == 0) && (s[cut] != '\0');
        line_n(f, cx, y + used, max_w, s, cut, more, c);
        used += f->h;
        s += cut;
        while (*s == ' ') {
            s++;
        }
    }
    return used;
}
