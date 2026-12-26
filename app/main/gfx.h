/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file gfx.h
 * @brief Smooth shapes and text on a frame in memory, sent to the glass in one copy.
 *
 * Only the UI task draws.
 */
#ifndef GFX_H_
#define GFX_H_

#include <stdbool.h>
#include <stdint.h>

#define GFX_W 410 /**< Width of the glass, px.  */
#define GFX_H 502 /**< Height of the glass, px. */

/** @brief A colour: 0xRRGGBB. */
typedef uint32_t gfx_color_t;

#define GFX_BLACK  0x000000U /**< The glass's own black. */
#define GFX_WHITE  0xFFFFFFU /**< White.                 */
#define GFX_YELLOW 0xFFD23FU /**< Warm yellow.           */
#define GFX_CORAL  0xFF6B6BU /**< Coral red.             */
#define GFX_MINT   0x4ECDC4U /**< Mint.                  */
#define GFX_SKY    0x4DA8FFU /**< Sky blue.              */
#define GFX_LILAC  0xB28DFFU /**< Lilac.                 */
#define GFX_PINK   0xFF9EC4U /**< Pink.                  */
#define GFX_GREY   0x9AA3B2U /**< Quiet text.            */
#define GFX_PANEL  0x1C2230U /**< A raised surface.      */

/** @brief One glyph of a font. */
typedef struct {
    uint32_t at;   /**< First byte of its pixels.      */
    uint8_t  w;    /**< Width of its picture, px.      */
    uint8_t  adv;  /**< How far the pen moves, px.     */
} gfx_glyph_t;

/** @brief A font: ASCII 32 to 126, 4 bits a pixel. */
typedef struct {
    const uint8_t     *px;  /**< Pixels of every glyph. */
    const gfx_glyph_t *gl;  /**< The 95 glyphs.         */
    uint8_t            h;   /**< Height of a line, px.  */
} gfx_font_t;

extern const gfx_font_t gfx_font_small; /**< 22 px. */
extern const gfx_font_t gfx_font_body;  /**< 28 px. */
extern const gfx_font_t gfx_font_title; /**< 42 px. */

/** @brief The canvas gfx_show() draws on. @return A kode_canvas_t; 0 before gfx_init(). */
uint32_t gfx_canvas(void);

/** @brief Make the frame and the canvas on the glass. @return false when there is no memory or no screen. */
bool gfx_init(void);

/** @brief Send the frame to the glass. */
void gfx_show(void);

/** @brief Fill the whole frame. @param c The colour. */
void gfx_clear(gfx_color_t c);

/** @brief Fill an ellipse. @param cx Centre x. @param cy Centre y. @param rx Radius across. @param ry Radius down. @param c The colour. */
void gfx_ellipse(float cx, float cy, float rx, float ry, gfx_color_t c);

/** @brief Fill a rounded rectangle. @param x Left. @param y Top. @param w Width. @param h Height. @param r Corner radius. @param c The colour. */
void gfx_rrect(float x, float y, float w, float h, float r, gfx_color_t c);

/** @brief Draw a thick line with round ends. @param x0 First x. @param y0 First y. @param x1 Last x. @param y1 Last y. @param t Thickness. @param c The colour. */
void gfx_line(float x0, float y0, float x1, float y1, float t, gfx_color_t c);

/** @brief Draw a thick curve that sags by @p sag px in its middle. @param x0 First x. @param y0 First y. @param x1 Last x. @param y1 Last y. @param sag Down when positive. @param t Thickness. @param c The colour. */
void gfx_curve(float x0, float y0, float x1, float y1, float sag, float t, gfx_color_t c);

/** @brief Fill a polygon. @param xy Its points, x then y. @param n How many points, at most 24. @param c The colour. */
void gfx_poly(const float *xy, int n, gfx_color_t c);

/** @brief Fill a five-pointed star. @param cx Centre x. @param cy Centre y. @param r Outer radius. @param c The colour. */
void gfx_star(float cx, float cy, float r, gfx_color_t c);

/** @brief Fill a heart. @param cx Centre x. @param cy Centre y. @param r About half its width. @param c The colour. */
void gfx_heart(float cx, float cy, float r, gfx_color_t c);

/** @brief Width of a text. @param f The font. @param s The text. @return px. */
int gfx_text_w(const gfx_font_t *f, const char *s);

/** @brief Draw one line of text centred on @p cx, cut with dots at @p max_w. @param f The font. @param cx Middle x. @param y Top. @param max_w Room, px. @param s The text. @param c The colour. */
void gfx_text(const gfx_font_t *f, int cx, int y, int max_w, const char *s, gfx_color_t c);

/** @brief Draw a text wrapped at words, centred. @param f The font. @param cx Middle x. @param y Top. @param max_w Room, px. @param lines Most lines. @param s The text. @param c The colour. @return Height used, px. */
int gfx_wrap(const gfx_font_t *f, int cx, int y, int max_w, int lines, const char *s, gfx_color_t c);

#endif /* GFX_H_ */
