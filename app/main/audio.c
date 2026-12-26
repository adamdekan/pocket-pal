/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file audio.c
 * @brief One program (a song or a story) and, over it, what the voice says.
 *
 * The board's speaker takes 48 kHz mono. MP3s are decoded here with minimp3
 * and brought to 48 kHz; the gateway's speech is 24 kHz and is doubled.
 */
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "kode.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "minimp3.h"

#define RATE       48000
#define STACK      49152 /* minimp3 keeps 16 KB on the stack; in PSRAM */
#define IN_BYTES   32768
#define OUT_FRAMES 8192
#define LATE_MAX   600   /* reads of 300 ms without a byte: three minutes, for a slow home model */
#define SAVE_BYTES 65536 /* a story goes to the card in pieces of this */

typedef enum { P_NONE, P_PLAY, P_PAUSE } pstate_t;

static struct {
    snd_kind_t kind;
    char       path[KODE_FILE_PATH_MAX];
    char       save[KODE_FILE_PATH_MAX]; /* where a story is kept on the card; "" for nowhere */
    uint32_t   from;   /* where to go on: a byte of the file or of the speech */
    uint32_t   size;
    pstate_t   state;
    uint32_t   gen;    /* a new one for every program */
} s_prog;

static SemaphoreHandle_t s_lock;
static atomic_bool       s_hold, s_busy;
static atomic_int        s_level;
static atomic_uint       s_at;      /* the program's place while it plays */
static int               s_volume = 60;

/* ---- The speaker ---- */

static bool prog_stop(const void *arg);

typedef struct { bool open; } spk_t;

static bool spk_write(spk_t *s, const int16_t *pcm, uint32_t n)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < n; i += 8) {
        sum += (uint32_t)abs(pcm[i]);
    }
    int const lv = (n == 0) ? 0 : (int)(sum / (n / 8 + 1) / 50);
    atomic_store(&s_level, (lv > 100) ? 100 : lv);

    for (int tries = 0; n > 0 && tries < 20; tries++) {
        uint32_t took = 0;
        if (!s->open) {
            s->open = kode_audio_stream_open(1);
            if (!s->open) {
                kode_print("audio: %s", kode_error());
                kode_delay(100);
                continue;
            }
        }
        if (!kode_audio_stream_write(pcm, n, 1000, &took) && took == 0) {
            (void)kode_audio_stream_close(); /* closed for silence while a story was late: open again */
            s->open = false;
        }
        pcm += took;
        n -= took;
    }
    return n == 0;
}

static void spk_close(spk_t *s)
{
    if (s->open) {
        (void)kode_audio_stream_close();
        s->open = false;
    }
    atomic_store(&s_level, 0);
}

/* ---- Speech ---- */

typedef bool (*stop_fn)(const void *arg);

/* Where speech comes from: the gateway, or a story kept on the card. */
typedef struct {
    void       *net;
    const char *file;
    uint32_t    at;
} src_t;

static int src_read(src_t *s, uint8_t *buf, int cap)
{
    uint32_t got = 0;
    if (NULL != s->net) {
        return link_read(s->net, buf, cap);
    }
    if (!kode_file_read_at(s->file, s->at, buf, (uint32_t)cap, &got)) {
        return -1;
    }
    s->at += got;
    return (int)got;
}

/* What is heard for the first time also goes to "<save>.part", whole or not at all. */
typedef struct {
    char     part[KODE_FILE_PATH_MAX + 8];
    uint8_t *buf;
    uint32_t n;
} tee_t;

static void tee_flush(tee_t *t)
{
    if (NULL != t->buf && t->n > 0 && !kode_file_append_bytes(t->part, t->buf, t->n)) {
        kode_print("audio: not saved: %s", kode_error());
        free(t->buf);
        t->buf = NULL;
    }
    t->n = 0;
}

static void tee_open(tee_t *t, const char *save, uint32_t pos)
{
    memset(t, 0, sizeof(*t));
    if (save[0] == '\0') {
        return;
    }
    (void)snprintf(t->part, sizeof(t->part), "%s.part", save);
    if (pos == 0) {
        (void)kode_file_delete(t->part); /* a story that was cut last time */
    } else if (kode_file_status(t->part).size != pos) {
        return; /* a piece is missing: this one is not kept */
    }
    t->buf = malloc(SAVE_BYTES);
}

static void tee_add(tee_t *t, const uint8_t *p, uint32_t n)
{
    if (NULL != t->buf) {
        if (t->n + n > SAVE_BYTES) {
            tee_flush(t);
        }
        if (NULL != t->buf) {
            memcpy(t->buf + t->n, p, n);
            t->n += n;
        }
    }
}

static void tee_close(tee_t *t, const char *save, bool ended)
{
    tee_flush(t);
    if (NULL != t->buf && ended) {
        (void)kode_file_delete(save);
        kode_print("audio: saved %s: %d", save, (int)kode_file_move(t->part, save));
    }
    free(t->buf);
}

/* Play 24 kHz speech from byte *pos on; *pos follows. True when it ended by itself. */
static bool speech(const char *path, bool file, const char *save, uint32_t *pos, stop_fn stop, const void *arg)
{
    enum { CHUNK = 4800 };
    uint8_t *const in  = malloc(CHUNK + 1);
    int16_t *const out = malloc(CHUNK * sizeof(int16_t));
    src_t          src = { .file = path, .at = *pos };
    bool           ok  = NULL != in && NULL != out;
    spk_t          spk = { 0 };
    tee_t          tee;
    int            have = 0, prev = 0, late = 0;
    bool           ended = false;

    if (ok && !file) {
        src.net = link_open(path, *pos);
        ok      = NULL != src.net;
    }
    tee_open(&tee, ok ? save : "", *pos);
    while (ok && !stop(arg)) {
        int const n = src_read(&src, in + have, CHUNK - have);
        if (n == -2) { /* nothing for 300 ms: a story is still being written, up to a point */
            if (++late > LATE_MAX) {
                break;
            }
            continue;
        }
        late = 0;
        if (n <= 0) {
            ended = (n == 0) && *pos > 0;
            break;
        }
        have += n;
        int const k = have / 2;
        for (int i = 0; i < k; i++) {
            int const v    = (int16_t)(in[2 * i] | (in[2 * i + 1] << 8));
            out[2 * i]     = (int16_t)((prev + v) / 2);
            out[2 * i + 1] = (int16_t)v;
            prev           = v;
        }
        if (!spk_write(&spk, out, (uint32_t)(2 * k))) {
            break;
        }
        tee_add(&tee, in, (uint32_t)(2 * k));
        *pos += (uint32_t)(2 * k);
        if (stop == &prog_stop && !stop(arg)) { /* the program, not an answer */
            atomic_store(&s_at, *pos);
        }
        if (have & 1) {
            in[0] = in[have - 1];
        }
        have &= 1;
    }
    spk_close(&spk);
    link_close(src.net);
    tee_close(&tee, save, ended);
    free(in);
    free(out);
    return ended;
}

/* ---- MP3 ---- */

static bool mp3(const char *path, uint32_t *pos, uint32_t *size, stop_fn stop, const void *arg)
{
    mp3dec_t *const dec = malloc(sizeof(*dec));
    uint8_t *const  in  = malloc(IN_BYTES);
    int16_t *const  pcm = malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
    int16_t *const  out = malloc(OUT_FRAMES * sizeof(int16_t));
    spk_t           spk = { 0 };
    uint32_t        have = 0, at = *pos, phase = 0;
    int             last = 0;
    bool            eof = false, ended = false, heard = false;
    bool const      mem = dec && in && pcm && out;

    *size = kode_file_status(path).size;
    if (mem) {
        mp3dec_init(dec);
        uint32_t got = 0;
        if (at == 0 && kode_file_read_at(path, 0, in, 10, &got) && got == 10 && 0 == memcmp(in, "ID3", 3)) {
            /* skip the tag whole: its cover picture can look like sound */
            at = 10U + (((uint32_t)in[6] & 127U) << 21 | ((uint32_t)in[7] & 127U) << 14
                        | ((uint32_t)in[8] & 127U) << 7 | ((uint32_t)in[9] & 127U));
        }
    }
    while (mem && !stop(arg)) {
        if (!eof && have < IN_BYTES / 2) {
            uint32_t got = 0;
            if (!kode_file_read_at(path, at + have, in + have, IN_BYTES - have, &got)) {
                kode_print("audio: %s", kode_error());
                break;
            }
            eof = got < IN_BYTES - have;
            have += got;
        }
        mp3dec_frame_info_t fi;
        int const           n = mp3dec_decode_frame(dec, in, (int)have, pcm, &fi);
        if (fi.frame_bytes == 0) {
            if (eof) {
                ended = heard;
                break;
            }
            fi.frame_bytes = (int)have; /* nothing in the whole buffer: go past it */
        }
        have -= (uint32_t)fi.frame_bytes;
        at += (uint32_t)fi.frame_bytes;
        (void)memmove(in, in + fi.frame_bytes, have);
        if (n > 0) {
            /* mono, then to 48 kHz between neighbours; phase is the place in 1/48000ths of an input step */
            uint32_t m = 0;
            for (int i = 0; i < n; i++) {
                int const v = (fi.channels == 2) ? (pcm[2 * i] + pcm[2 * i + 1]) / 2 : pcm[i];
                while (phase < RATE) {
                    if (m < OUT_FRAMES) {
                        out[m++] = (int16_t)(last + (int)((int64_t)(v - last) * phase / RATE));
                    }
                    phase += (uint32_t)fi.hz;
                }
                phase -= RATE;
                last = v;
            }
            if (!spk_write(&spk, out, m)) {
                break;
            }
            heard = true;
        }
        *pos = at;
        atomic_store(&s_at, at);
    }
    spk_close(&spk);
    free(dec);
    free(in);
    free(pcm);
    free(out);
    return ended;
}

/* ---- The program ---- */

static bool prog_stop(const void *arg)
{
    return atomic_load(&s_hold) || s_prog.gen != *(const uint32_t *)arg || s_prog.state != P_PLAY;
}

static void audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        atomic_store(&s_busy, true);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool const     go   = s_prog.state == P_PLAY && !atomic_load(&s_hold);
        uint32_t const gen  = s_prog.gen;
        uint32_t       pos  = s_prog.from;
        snd_kind_t const k  = s_prog.kind;
        char           path[KODE_FILE_PATH_MAX], save[KODE_FILE_PATH_MAX];
        strcpy(path, s_prog.path);
        strcpy(save, s_prog.save);
        xSemaphoreGive(s_lock);

        if (go) {
            uint32_t const began = pos;
            kode_print("audio: play %s from %lu", path, (unsigned long)pos);
            bool const ended = (k == SND_MP3) ? mp3(path, &pos, &s_prog.size, &prog_stop, &gen)
                                              : speech(path, k == SND_STORY, save, &pos, &prog_stop, &gen);
            bool const stopped = prog_stop(&gen);
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (s_prog.gen == gen) {
                s_prog.from = pos;
                if (!stopped) {
                    s_prog.state = P_NONE;
                }
            }
            xSemaphoreGive(s_lock);
            kode_print("audio: %s at %lu", ended ? "ended" : stopped ? "stopped" : "failed", (unsigned long)pos);
            if (!stopped) {
                shell_post_sound_end(k, ended || pos != began);
            }
        }
        atomic_store(&s_busy, false);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void audio_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    (void)audio_set_volume(s_volume);
    (void)xTaskCreateWithCaps(&audio_task, "pal_audio", STACK, NULL, 4, NULL, MALLOC_CAP_SPIRAM);
}

void audio_play(snd_kind_t k, const char *path, const char *save)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_prog.kind = k;
    strlcpy(s_prog.path, path, sizeof(s_prog.path));
    strlcpy(s_prog.save, (NULL != save) ? save : "", sizeof(s_prog.save));
    atomic_store(&s_at, 0);
    s_prog.from  = 0;
    s_prog.size  = 0;
    s_prog.state = P_PLAY;
    s_prog.gen++;
    xSemaphoreGive(s_lock);
}

void audio_pause(bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_prog.state != P_NONE) {
        s_prog.state = on ? P_PAUSE : P_PLAY;
    }
    xSemaphoreGive(s_lock);
}

void audio_stop(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_prog.state = P_NONE;
    s_prog.gen++;
    xSemaphoreGive(s_lock);
}

bool audio_playing(void) { return s_prog.state == P_PLAY; }
bool audio_has(snd_kind_t k) { return s_prog.state != P_NONE && s_prog.kind == k; }
bool audio_begun(void) { return s_prog.state != P_NONE && atomic_load(&s_at) > 0; }
int audio_level(void) { return atomic_load(&s_level); }
int audio_volume(void) { return s_volume; }

int audio_progress(void)
{
    uint32_t const size = s_prog.size;
    return (s_prog.kind == SND_MP3 && size > 0) ? (int)((uint64_t)atomic_load(&s_at) * 1000U / size) : 0;
}

void audio_hold(bool on)
{
    atomic_store(&s_hold, on);
    while (on && atomic_load(&s_busy)) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static bool flag_stop(const void *arg) { return atomic_load((const atomic_bool *)arg); }

bool audio_say(const char *path, const atomic_bool *stop)
{
    uint32_t pos = 0;
    return speech(path, false, "", &pos, &flag_stop, stop);
}

void audio_pcm(const int16_t *pcm, uint32_t n, uint32_t rate, const atomic_bool *stop)
{
    enum { PIECE = 480 };
    uint32_t const k   = RATE / rate;
    int16_t *const out = malloc(PIECE * k * sizeof(int16_t));
    spk_t          spk = { 0 };
    int            prev = 0;
    for (uint32_t at = 0; NULL != out && at < n && !atomic_load(stop); at += PIECE) {
        uint32_t const m = (n - at < PIECE) ? n - at : PIECE;
        for (uint32_t i = 0; i < m; i++) {
            int const v = pcm[at + i];
            for (uint32_t j = 0; j < k; j++) {
                out[i * k + j] = (int16_t)(prev + (v - prev) * (int)(j + 1) / (int)k);
            }
            prev = v;
        }
        if (!spk_write(&spk, out, m * k)) {
            break;
        }
    }
    spk_close(&spk);
    free(out);
}

void audio_mix(bool (*fill)(int16_t *pcm, uint32_t n), const atomic_bool *stop)
{
    enum { PIECE = 480 };
    static int16_t in[PIECE], out[2 * PIECE]; /* the voice task's alone */
    spk_t          spk  = { 0 };
    int            prev = 0;
    while (!atomic_load(stop) && fill(in, PIECE)) {
        for (int i = 0; i < PIECE; i++) {
            out[2 * i]     = (int16_t)((prev + in[i]) / 2);
            out[2 * i + 1] = in[i];
            prev           = in[i];
        }
        if (!spk_write(&spk, out, 2 * PIECE)) {
            break;
        }
    }
    spk_close(&spk);
}

int audio_set_volume(int v)
{
    int const max = link_max_volume();
    s_volume      = (v < 0) ? 0 : (v > max) ? max : v;
    (void)kode_audio_set(KODE_AUDIO_VOLUME, (uint32_t)s_volume);
    return s_volume;
}
