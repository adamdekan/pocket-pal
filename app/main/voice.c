/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file voice.c
 * @brief The walkie-talkie: hold blue, speak, release; then the agent acts and answers.
 *
 * The microphone is open only while blue is held. What it hears stays in
 * PSRAM until it is sent, is wiped after, and is never written to a file.
 */
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "kode.h"

#define MIC_RATE   48000
#define OUT_RATE   16000
#define TALK_MS    15000                      /* longest question */
#define TAP_MS     250                        /* a shorter press is a tap */
#define POP_MS     60                         /* the codec's pop at the start of a recording */
#define BLOCK      960                        /* 20 ms at 48 kHz */
#define TAPS       24                         /* of the filter before 3:1 */
#define PCM_MAX    (OUT_RATE / 1000 * TALK_MS)
#define ROUNDS_MAX 6                          /* times the agent may act before it must answer */

typedef enum { JOB_TALK, JOB_SAY, JOB_STORY, JOB_FX, JOB_BAND, JOB_SILLY, JOB_AGAIN } job_kind_t;

#define SILLY_MAX (OUT_RATE * 8) /* the longest silly recording: 8 s */

typedef struct {
    job_kind_t kind;
    uint32_t   gen;                /* of the hush it was asked under */
    char       text[PAL_TEXT];
    char       save[KODE_FILE_PATH_MAX];
    char       who[16];            /* the voice; "" for Pip's */
    fx_t       fx;
    voice_twist_t twist;
} job_t;

static QueueHandle_t s_jobs;
static atomic_bool   s_down;       /* blue is held */
static atomic_bool   s_cut;        /* end what is being said */
static atomic_uint   s_hush;       /* a new one for every hush */
static int16_t      *s_pcm;
static atomic_bool   s_finger;     /* the finger that records a silly voice */
static int16_t      *s_silly;      /* what it recorded: never sent, never on the card */
static atomic_uint   s_silly_n;
static atomic_bool   s_band;       /* the band plays, or is about to */

extern void shell_post_ok(void);   /* shell.c: a tap on blue */

static void on_blue_down(const kode_event_t *e)
{
    (void)e;
    static const job_t talk = { .kind = JOB_TALK };
    atomic_store(&s_down, true);
    atomic_store(&s_cut, true);
    (void)xQueueSendToFront(s_jobs, &talk, 0);
}

static void on_blue_up(const kode_event_t *e)
{
    (void)e;
    atomic_store(&s_down, false);
}

static void job_post(job_kind_t k, const char *text, const char *save, const char *who)
{
    job_t j = { .kind = k, .gen = atomic_load(&s_hush) };
    strlcpy(j.who, who, sizeof(j.who));
    strlcpy(j.text, text, sizeof(j.text));
    strlcpy(j.save, save, sizeof(j.save));
    (void)xQueueSend(s_jobs, &j, 0);
}

void voice_narrate(const char *text) { job_post(JOB_SAY, text, "", ""); }
void voice_narrate_as(const char *who, const char *text) { job_post(JOB_SAY, text, "", who); }
void voice_story(const char *topic, const char *save) { job_post(JOB_STORY, topic, save, ""); }

void fx_play(fx_t k)
{
    job_t const j = { .kind = JOB_FX, .gen = atomic_load(&s_hush), .fx = k };
    (void)xQueueSend(s_jobs, &j, 0);
}

void voice_band(void)
{
    if (!atomic_exchange(&s_band, true)) {
        job_t const j = { .kind = JOB_BAND };
        if (pdTRUE != xQueueSend(s_jobs, &j, 0)) {
            atomic_store(&s_band, false);
        }
    }
}

void voice_silly_down(voice_twist_t f)
{
    job_t const j = { .kind = JOB_SILLY, .gen = atomic_load(&s_hush), .twist = f };
    atomic_store(&s_finger, true);
    atomic_store(&s_cut, true); /* the last one stops playing */
    (void)xQueueSend(s_jobs, &j, 0);
}

void voice_silly_up(void) { atomic_store(&s_finger, false); }

void voice_silly_again(voice_twist_t f)
{
    job_t const j = { .kind = JOB_AGAIN, .gen = atomic_load(&s_hush), .twist = f };
    atomic_store(&s_cut, true);
    (void)xQueueSend(s_jobs, &j, 0);
}

bool voice_silly_have(void) { return atomic_load(&s_silly_n) > 0; }

void voice_silly_forget(void)
{
    atomic_store(&s_finger, false);
    atomic_store(&s_silly_n, 0);
    memset(s_silly, 0, SILLY_MAX * sizeof(int16_t));
}

void voice_hush(void)
{
    atomic_fetch_add(&s_hush, 1);
    if (!shell_agent_acting()) { /* the agent's own answer is still to come */
        atomic_store(&s_cut, true);
    }
}

/* A Hamming-windowed low-pass at 7 kHz for 48 kHz: the first half, the second mirrors it; 32768 in all. */
static const int16_t s_fir[TAPS / 2] = { -65, -19, 107, 277, 254, -231, -1027, -1339, -157, 2817, 6569, 9199 };

static uint32_t record(int16_t *to, uint32_t max, const atomic_bool *down)
{
    static int16_t in[BLOCK + TAPS];
    uint32_t       n = 0, skip = POP_MS / 20;

    memset(in, 0, sizeof(in));
    if (!kode_audio_mic_open()) {
        kode_print("voice: mic: %s", kode_error());
        return 0;
    }
    (void)kode_haptic_play(KODE_HAPTIC_CLICK); /* speak now */
    shell_post_voice(VOICE_LISTEN, NULL, NULL);
    while (atomic_load(down) && n + BLOCK / 3 <= max) {
        uint32_t got = 0;
        if (!kode_audio_mic_read(in + TAPS, BLOCK, 500, &got) && got < BLOCK) {
            kode_print("voice: mic: %s", kode_error());
            break;
        }
        if (skip > 0) {
            skip--;
            memset(in + TAPS, 0, BLOCK * sizeof(in[0]));
        }
        for (int i = 0; i < BLOCK; i += 3) {
            int16_t const *x = &in[i + 1];
            int64_t        a = 0;
            for (int k = 0; k < TAPS / 2; k++) {
                a += (int64_t)s_fir[k] * (x[k] + x[TAPS - 1 - k]);
            }
            a >>= 15;
            to[n++] = (int16_t)((a > 32767) ? 32767 : (a < -32768) ? -32768 : a);
        }
        memmove(in, in + BLOCK, TAPS * sizeof(in[0]));
    }
    (void)kode_audio_mic_close();
    memset(in, 0, sizeof(in));
    return n;
}

static const char *str(const cJSON *j, const char *key)
{
    cJSON const *const v = cJSON_GetObjectItem(j, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static void say(const cJSON *j)
{
    const char *const path = str(j, "audio");
    shell_post_voice(VOICE_SPEAK, str(j, "say"), str(j, "mood"));
    if (path[0] != '\0' && !audio_say(path, &s_cut) && !atomic_load(&s_cut)) {
        kode_print("voice: the answer was not heard whole: %s", link_error());
    }
}

/* The agent's actions, run one by one; their results as the next request. */
static char *run_calls(const cJSON *calls)
{
    enum { WHAT = 2048 };
    char *const  what = malloc(WHAT); /* in PSRAM */
    cJSON *const res = cJSON_CreateArray();
    cJSON const *c;

    cJSON_ArrayForEach(c, calls)
    {
        if (NULL == what) {
            break;
        }
        cJSON *const o = cJSON_CreateObject();
        what[0] = '\0';
        bool const ok = shell_act(str(c, "name"), cJSON_GetObjectItem(c, "args"), what, WHAT);
        kode_print("voice: %s %s: %.120s", str(c, "name"), ok ? "ok" : "refused", what);
        cJSON_AddStringToObject(o, "id", str(c, "id"));
        cJSON_AddBoolToObject(o, "ok", ok);
        cJSON_AddStringToObject(o, "result", what);
        cJSON_AddItemToArray(res, o);
    }
    free(what);
    char *const text = cJSON_PrintUnformatted(res);
    cJSON_Delete(res);
    return text;
}

static void talk(void)
{
    for (int t = 0; atomic_load(&s_down) && t < TAP_MS; t += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!atomic_load(&s_down)) {
        shell_post_ok();
        return;
    }
    audio_hold(true);
    uint32_t const n = record(s_pcm, PCM_MAX, &s_down);
    kode_print("voice: heard %lu ms", (unsigned long)(n / (OUT_RATE / 1000)));
    if (n < OUT_RATE / 4) {
        shell_post_voice(VOICE_IDLE, NULL, NULL);
        audio_hold(false);
        return;
    }
    shell_post_voice(VOICE_THINK, NULL, NULL);
    atomic_store(&s_cut, false);

    /* the length of the JSON, the JSON, then the sound: 16 kHz, 16-bit, mono */
    char *const    man  = shell_manifest();
    uint32_t const ml   = (NULL != man) ? (uint32_t)strlen(man) : 0U;
    uint8_t *const head = malloc(4U + ml);
    cJSON         *j    = NULL;
    if (NULL != man && NULL != head) {
        memcpy(head, &ml, 4); /* the chip and the protocol are little-endian */
        memcpy(head + 4, man, ml);
        j = link_post("/v1/turn", "application/x-pal-turn", head, 4U + ml, s_pcm, n * sizeof(int16_t));
    }
    cJSON_free(man);
    free(head);
    memset(s_pcm, 0, n * sizeof(int16_t));

    for (int r = 0; NULL != j && r < ROUNDS_MAX; r++) {
        cJSON const *const calls = cJSON_GetObjectItem(j, "calls");
        if (0 == cJSON_GetArraySize(calls)) {
            break;
        }
        char  path[64];
        char *res = run_calls(calls);
        (void)snprintf(path, sizeof(path), "/v1/turn/%.32s", str(j, "turn"));
        cJSON_Delete(j);
        j = (NULL != res) ? link_post(path, "application/json", res, strlen(res), NULL, 0) : NULL;
        cJSON_free(res);
    }
    if (NULL == j) {
        shell_post_voice(VOICE_ERROR, link_error(), "sad");
    } else {
        if (!atomic_load(&s_cut)) {
            say(j);
        }
        shell_post_voice(VOICE_IDLE, NULL, NULL);
    }
    cJSON_Delete(j);
    audio_hold(false); /* what the agent started, or what played before, goes on now */
}

/* A sentence or a story: ask for it by its text. */
static void ask(const job_t *job)
{
    bool const   story = job->kind == JOB_STORY;
    cJSON *const o     = cJSON_CreateObject();
    cJSON_AddStringToObject(o, story ? "topic" : "text", job->text);
    if (job->who[0] != '\0') {
        cJSON_AddStringToObject(o, "who", job->who);
    }
    char *const body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    atomic_store(&s_cut, false);
    cJSON *const j = link_post(story ? "/v1/story" : "/v1/say", "application/json", body, strlen(body), NULL, 0);
    cJSON_free(body);

    bool const wanted = job->gen == atomic_load(&s_hush);
    if (NULL == j) {
        if (wanted) {
            shell_post_voice(VOICE_ERROR, link_error(), "sad");
            if (story) {
                shell_post_sound_end(SND_SPEECH, false);
            }
        }
    } else if (story) {
        if (wanted) {
            audio_play(SND_SPEECH, str(j, "audio"), job->save);
        }
    } else if (wanted && !atomic_load(&s_cut)) {
        audio_hold(true);
        say(j);
        audio_hold(false);
        shell_post_voice(VOICE_IDLE, NULL, NULL);
    }
    cJSON_Delete(j);
}

/* The twisted voice, once or again. Nothing of this goes near the network. */
static void silly(const job_t *job)
{
    audio_hold(true);
    if (job->kind == JOB_SILLY) {
        atomic_store(&s_silly_n, 0);
        uint32_t const n = record(s_silly, SILLY_MAX, &s_finger);
        kode_print("voice: silly %lu ms", (unsigned long)(n / (OUT_RATE / 1000)));
        if (job->gen == atomic_load(&s_hush) && n > OUT_RATE / 4) {
            atomic_store(&s_silly_n, n);
        }
    }
    uint32_t const n   = atomic_load(&s_silly_n);
    int16_t *const out = (n > 0) ? job->twist(s_silly, n) : NULL;
    if (NULL != out) {
        atomic_store(&s_cut, false);
        shell_post_voice(VOICE_SPEAK, "", "silly");
        audio_pcm(out, n, OUT_RATE, &s_cut);
        memset(out, 0, n * sizeof(int16_t));
        free(out);
    }
    shell_post_voice(VOICE_IDLE, NULL, NULL);
    audio_hold(false);
}

static void voice_task(void *arg)
{
    static job_t job;
    (void)arg;
    for (;;) {
        if (pdTRUE != xQueueReceive(s_jobs, &job, portMAX_DELAY)) {
            continue;
        }
        if (job.kind == JOB_TALK) {
            talk();
        } else if (job.kind == JOB_FX) {
            if (job.gen == atomic_load(&s_hush)) {
                atomic_store(&s_cut, false);
                audio_hold(true);
                uint32_t             n   = 0;
                const int16_t *const pcm = fx_make(job.fx, &n);
                if (NULL != pcm) {
                    audio_pcm(pcm, n, FX_RATE, &s_cut);
                }
                audio_hold(false);
            }
        } else if (job.kind == JOB_BAND) {
            atomic_store(&s_cut, false);
            audio_hold(true);
            audio_mix(&band_fill, &s_cut);
            bool const more = band_rest(atomic_load(&s_cut));
            atomic_store(&s_band, false);
            audio_hold(false);
            if (more || band_rest(false)) {
                voice_band(); /* a note came as the speaker closed */
            }
        } else if (job.gen == atomic_load(&s_hush)) {
            if (job.kind == JOB_SILLY || job.kind == JOB_AGAIN) {
                silly(&job);
            } else {
                ask(&job);
            }
        }
    }
}

void voice_init(void)
{
    s_jobs = xQueueCreate(6, sizeof(job_t));
    s_pcm  = malloc(PCM_MAX * sizeof(int16_t));
    s_silly = calloc(SILLY_MAX, sizeof(int16_t));
    (void)kode_event_add_listener(KODE_EVENT_BUTTON_TOP_PRESSED, &on_blue_down);
    (void)kode_event_add_listener(KODE_EVENT_BUTTON_TOP_RELEASED, &on_blue_up);
    (void)xTaskCreate(&voice_task, "pal_voice", 10240, NULL, 3, NULL);
}
