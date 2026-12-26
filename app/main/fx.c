/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file fx.c
 * @brief Small sounds, made on the spot: no files, no network.
 */
#include "pal.h"

#include <math.h>
#include <stdlib.h>

#define RATE FX_RATE

/* Add a bell-like note: MIDI number, start and length in ms. */
static void note(float *out, uint32_t n, float midi, uint32_t at_ms, uint32_t ms, float loud)
{
    float const    f  = 440.0f * powf(2, (midi - 69) / 12);
    uint32_t const at = at_ms * RATE / 1000, len = ms * RATE / 1000;
    for (uint32_t i = 0; i < len && at + i < n; i++) {
        float const t   = (float)i / RATE;
        float const env = fminf(t / 0.006f, 1) * expf(-t * 4000.0f / (float)ms);
        out[at + i] += loud * env * (sinf(6.2832f * f * t) + 0.35f * sinf(12.5664f * f * t));
    }
}

/* Add noise through a band around hz. */
static void hiss(float *out, uint32_t n, float hz, uint32_t at_ms, uint32_t ms, float loud)
{
    uint32_t const at = at_ms * RATE / 1000, len = ms * RATE / 1000;
    uint32_t       r  = 0x1234567U;
    float          a = 0, b = 0;
    float const    k = 2 * sinf(3.1416f * hz / RATE);
    for (uint32_t i = 0; i < len && at + i < n; i++) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        float const x = (float)(int32_t)r / 2147483648.0f - 0.3f * b;
        a += k * (x - a - b);
        b += k * a;
        out[at + i] += loud * a * sinf(3.1416f * (float)i / (float)len);
    }
}

const int16_t *fx_make(fx_t k, uint32_t *count)
{
    static int16_t       *kept[FX_COUNT];
    static const uint16_t len_ms[] = { 700, 700, 900, 700, 800, 500, 2600, 1900, 260, 520, 1300, 520, 420, 420, 500, 900, 420, 1200, 110 };
    uint32_t const        n        = (uint32_t)len_ms[k] * RATE / 1000;

    *count = n;
    if (NULL != kept[k]) {
        return kept[k];
    }
    float *const          mix = calloc(n, sizeof(float));
    int16_t *const        pcm = malloc(n * sizeof(int16_t));

    if (NULL == mix || NULL == pcm) {
        free(mix);
        free(pcm);
        return NULL;
    }
    switch (k) {
    case FX_WAVE: { /* a sparkle that climbs */
        static const uint8_t up[] = { 84, 88, 91, 96, 100 };
        for (uint32_t i = 0; i < sizeof(up); i++) {
            note(mix, n, up[i], i * 70, 380, 0.5f);
        }
        break;
    }
    case FX_SHAKE: /* sleigh bells */
        for (uint32_t i = 0; i < 6; i++) {
            note(mix, n, (i & 1U) ? 103 : 98, i * 100, 120, 0.4f);
            hiss(mix, n, 6000, i * 100, 70, 0.8f);
        }
        break;
    case FX_SPIN: /* a glide up and down */
        for (uint32_t i = 0; i < n; i++) {
            float const u = (float)i / (float)n;
            mix[i]        = 0.9f * sinf(6.2832f * (500 * u * 0.9f + 700 * (1 - cosf(6.2832f * u)) / 6.2832f)) * sinf(3.1416f * u);
        }
        break;
    case FX_MUNCH:
        for (uint32_t i = 0; i < 4; i++) {
            hiss(mix, n, 1800, i * 165, 100, 2.2f);
        }
        break;
    case FX_SPLASH:
        hiss(mix, n, 2500, 0, 500, 1.6f);
        for (uint32_t i = 0; i < 6; i++) {
            note(mix, n, 80 + (float)((i * 5) % 12), 150 + i * 100, 90, 0.35f);
        }
        break;
    case FX_GIGGLE:
        for (uint32_t i = 0; i < 5; i++) {
            note(mix, n, 88 - (float)(i & 1U) * 4, i * 85, 90, 0.6f);
        }
        break;
    case FX_LULLABY: {
        static const uint8_t tune[] = { 76, 76, 79, 76, 76, 79 };
        static const uint16_t at[]  = { 0, 300, 600, 1200, 1500, 1800 };
        for (uint32_t i = 0; i < sizeof(tune); i++) {
            note(mix, n, tune[i], at[i], 700, 0.35f);
        }
        break;
    }
    case FX_STEP: /* beep, up */
        note(mix, n, 79, 0, 110, 0.5f);
        note(mix, n, 84, 90, 150, 0.5f);
        break;
    case FX_BUMP: /* boing: a spring that settles */
        for (uint32_t i = 0; i < n; i++) {
            float const t = (float)i / RATE;
            mix[i]        = 0.7f * expf(-t * 7) * sinf(6.2832f * 170 * t + 9 * sinf(6.2832f * 11 * t));
        }
        break;
    case FX_TADA: {
        static const uint8_t up[] = { 72, 76, 79, 84, 84, 88 };
        static const uint16_t at[] = { 0, 110, 220, 330, 560, 560 };
        for (uint32_t i = 0; i < sizeof(up); i++) {
            note(mix, n, up[i], at[i], (i < 4) ? 260 : 700, 0.45f);
        }
        break;
    }
    case FX_HMM: /* a soft question */
        note(mix, n, 67, 0, 220, 0.45f);
        note(mix, n, 71, 200, 300, 0.45f);
        break;
    case FX_CRACK:
        hiss(mix, n, 5200, 0, 40, 5);
        hiss(mix, n, 3000, 90, 60, 5);
        hiss(mix, n, 6000, 230, 40, 4);
        break;
    case FX_PEEP: /* peep, peep: up and down fast */
        for (uint32_t i = 0; i < n; i++) {
            float const t = (float)i / RATE, u = fmodf(t, 0.21f) / 0.14f;
            mix[i]        = (u < 1) ? 0.55f * sinf(3.1416f * u) * sinf(6.2832f * (2100 * t + 9 * sinf(3.1416f * u))) : 0;
        }
        break;
    case FX_PLOP: /* a drop: the pitch jumps up */
        for (uint32_t i = 0; i < n; i++) {
            float const t = (float)i / RATE;
            mix[i]        = 0.8f * expf(-t * 11) * sinf(6.2832f * (260 * t + 900 * t * t));
        }
        break;
    case FX_GLUG:
        for (uint32_t i = 0; i < n; i++) {
            float const t = (float)i / RATE, u = fmodf(t, 0.18f);
            mix[i]        = 0.7f * expf(-u * 16) * sinf(6.2832f * (190 * u + 700 * u * u));
        }
        break;
    case FX_WHISK:
        hiss(mix, n, 2600, 0, 200, 1.3f);
        hiss(mix, n, 3400, 200, 200, 1.3f);
        break;
    case FX_DING:
        note(mix, n, 96, 0, 1200, 0.7f);
        note(mix, n, 91, 10, 900, 0.25f);
        break;
    case FX_TOCK:
        note(mix, n, 74, 0, 90, 0.6f);
        break;
    case FX_RING: /* ring ring, twice */
    default:
        for (uint32_t i = 0; i < 4; i++) {
            uint32_t const at = (i & 1U) * 260 + (i / 2) * 950;
            for (uint32_t j = 0; j < 6; j++) {
                note(mix, n, (j & 1U) ? 88 : 84, at + j * 35, 60, 0.6f);
            }
        }
        break;
    }
    for (uint32_t i = 0; i < n; i++) {
        pcm[i] = (int16_t)(20000 * fmaxf(-1, fminf(1, mix[i])));
    }
    free(mix);
    kept[k] = pcm;
    return pcm;
}
