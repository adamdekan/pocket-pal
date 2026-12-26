/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file band.c
 * @brief The pocket band's instruments, mixed as they are played; no files, no network.
 */
#include "pal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define RATE   FX_RATE
#define PIECE  480  /* 20 ms */
#define VOICES 6
#define REST   60   /* pieces of silence after which the speaker closes */

typedef struct { uint8_t what, midi; } note_t;

typedef struct {
    note_t   n;
    uint32_t at; /* samples played */
    uint32_t noise;
    float    low;
    bool     on;
} play_t;

static QueueHandle_t s_notes;

static uint32_t length(uint8_t what)
{
    static const uint16_t ms[BAND_COUNT] = { 1100, 260, 170, 420 };
    return (uint32_t)ms[what] * RATE / 1000;
}

static float hiss(play_t *p)
{
    p->noise ^= p->noise << 13;
    p->noise ^= p->noise >> 17;
    p->noise ^= p->noise << 5;
    return (float)(int32_t)p->noise / 2147483648.0f;
}

static float sound(play_t *p)
{
    float const t = (float)p->at / RATE, len = (float)length(p->n.what) / RATE;
    float const f = 440.0f * powf(2, ((float)p->n.midi - 69) / 12), out = fminf((len - t) / 0.02f, 1);
    switch (p->n.what) {
    case BAND_BELL:
        return 0.5f * out * expf(-t * 4) * (sinf(6.2832f * f * t) + 0.4f * expf(-t * 6) * sinf(6.2832f * 2.76f * f * t));
    case BAND_DRUM: /* the pitch falls: a boom */
        return 0.95f * out * expf(-t * 13) * sinf(6.2832f * (62 * t + 5.5f * (1 - expf(-t * 28))));
    case BAND_SHAKER: {
        float const x = hiss(p);
        p->low += 0.45f * (x - p->low);
        return 0.55f * out * sinf(3.1416f * t / len) * (x - p->low);
    }
    case BAND_HORN:
    default: {
        float const v = 6.2832f * f * t + 0.12f * sinf(6.2832f * 5.5f * t);
        return 0.3f * out * fminf(t / 0.03f, 1) * (sinf(v) + 0.6f * sinf(2 * v) + 0.45f * sinf(3 * v) + 0.2f * sinf(4 * v));
    }
    }
}

void band_init(void) { s_notes = xQueueCreate(12, sizeof(note_t)); }

void band_note(band_t what, int midi)
{
    note_t const n = { .what = (uint8_t)what, .midi = (uint8_t)midi };
    if (pdTRUE == xQueueSend(s_notes, &n, 0)) {
        voice_band(); /* the voice task mixes, so that the band and a sentence never meet */
    }
}

static play_t s_v[VOICES];

bool band_rest(bool drop)
{
    if (drop) {
        (void)xQueueReset(s_notes);
        memset(s_v, 0, sizeof(s_v));
    }
    return uxQueueMessagesWaiting(s_notes) > 0;
}

/* The next 20 ms; false once it has been quiet for a while. */
bool band_fill(int16_t *pcm, uint32_t n)
{
    play_t *const   v = s_v;
    static uint32_t quiet, seed = 0x2545F491U;
    note_t          got;
    while (pdTRUE == xQueueReceive(s_notes, &got, 0)) {
        int k = 0;
        for (int i = 0; i < VOICES; i++) { /* a free one, or the one that has sounded longest */
            if (!v[i].on) {
                k = i;
                break;
            }
            k = (v[i].at > v[k].at) ? i : k;
        }
        seed += 0x9E3779B9U;
        v[k]  = (play_t){ .n = got, .noise = seed | 1U, .on = true };
        quiet = 0;
    }
    bool any = false;
    memset(pcm, 0, n * sizeof(*pcm));
    for (uint32_t i = 0; i < n; i++) {
        float sum = 0;
        for (int k = 0; k < VOICES; k++) {
            if (v[k].on) {
                sum += sound(&v[k]);
                v[k].on = ++v[k].at < length(v[k].n.what);
                any     = true;
            }
        }
        pcm[i] = (int16_t)(21000 * sum / (1 + 0.35f * fabsf(sum)));
    }
    quiet = any ? 0 : quiet + 1;
    if (quiet > REST) {
        quiet = 0;
        return false;
    }
    return true;
}
