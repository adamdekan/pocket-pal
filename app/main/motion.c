/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file motion.c
 * @brief What the hands do with the device: tilt, hold still, lift, shake, stir.
 *
 * One task reads the IMU, and only while a mini app asks for it. The limits
 * are easy on small hands. The card's config.json can move them:
 *   "motion": { "tilt": 1.0, "shake": 1.0, "still": 1.0 }
 * More than 1 means that less movement is enough. "flip": true turns the tilt round.
 */
#include "pal.h"

#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "kode.h"

#define LEVEL_N 12 /* samples that say how it is held at the start */

static portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;
static motion_feel_t s_feel;
static atomic_bool   s_on;
static atomic_uint   s_run;  /* a new one for every start */
static motion_t      s_now;
static atomic_bool   s_level;
static float         s_tilt = 1, s_shake = 1, s_still = 1;

static float knob(const cJSON *o, const char *key)
{
    cJSON const *const v = cJSON_GetObjectItem(o, key);
    return (cJSON_IsNumber(v) && v->valuedouble >= 0.2 && v->valuedouble <= 5) ? (float)v->valuedouble : 1;
}

static float limit(float v, float m) { return fmaxf(-m, fminf(m, v)); }

typedef struct {
    float    ax, ay, az;     /* gravity, slowly */
    float    hx, hy;         /* the level it is held at */
    float    sum_x, sum_y;
    int      n;              /* samples in the level */
    float    turn;           /* rotation, slowly, degrees a second */
    float    away;           /* where a stir was last, radians */
    bool     high, was_away;
    uint32_t still, moved_at;
    float    px, py, pz;     /* gravity at the last quiet moment */
} hand_t;

static void sample(hand_t *h, const kode_imu_t *m, motion_t *o, uint32_t now)
{
    /* the chip's x points to the glass's left and y to its bottom; what it feels at rest points up */
    float const x = m->accel_x, y = -m->accel_y, z = m->accel_z;
    float const g = sqrtf(x * x + y * y + z * z);
    float const w = sqrtf(m->gyro_x * m->gyro_x + m->gyro_y * m->gyro_y + m->gyro_z * m->gyro_z);

    if (atomic_exchange(&s_level, false)) {
        h->n     = 0;
        h->sum_x = h->sum_y = 0;
    }
    if (h->n < LEVEL_N) {
        h->sum_x += x;
        h->sum_y += y;
        h->ax = h->px = x;
        h->ay = h->py = y;
        h->az = h->pz = z;
        if (++h->n == LEVEL_N) {
            h->hx = limit(h->sum_x / LEVEL_N, 0.75f);
            h->hy = limit(h->sum_y / LEVEL_N, 0.75f);
        }
        return;
    }
    float const jx = x - h->ax, jy = y - h->ay; /* quicker than gravity moves: a push, a stir */
    h->ax += 0.14f * jx;
    h->ay += 0.14f * jy;
    h->az += 0.14f * (z - h->az);
    h->turn += 0.2f * (w - h->turn);

    /* a jerk, for a shake */
    float const jerk = 1 + 0.6f / s_shake;
    if (g > jerk && !h->high) {
        o->shakes++;
    }
    h->high = g > jerk || (h->high && g > 1 + 0.3f / s_shake);

    /* quiet hands: a child's are never quite still, and the motor's own buzz must not count */
    float const lean = fabsf(h->ax - h->px) + fabsf(h->ay - h->py) + fabsf(h->az - h->pz);
    if (h->turn > 45 * s_still || lean > 0.22f * s_still || h->high) {
        h->still    = 0;
        h->px       = h->ax;
        h->py       = h->ay;
        h->pz       = h->az;
        h->moved_at = now;
        o->moves++;
    } else {
        h->still += MOTION_MS;
    }

    /* a stir: the push goes round, or to and fro */
    if (jx * jx + jy * jy > 0.0036f) {
        float const a = atan2f(jy, jx);
        float       d = a - h->away;
        d -= 6.2832f * roundf(d / 6.2832f);
        if (h->was_away) {
            o->stirred += fminf(fabsf(d), 0.6f);
        }
        h->away     = a;
        h->was_away = true;
    }
    o->tilt_x   = limit((h->ax - h->hx) * s_tilt, 1);
    o->tilt_y   = limit((h->ay - h->hy) * s_tilt, 1);
    o->turn     = h->turn;
    o->still_ms = h->still;
    o->ready    = true;
    if (h->turn > 60 || h->high) {
        shell_stay_awake();
    }
}

static void motion_task(void *arg)
{
    static hand_t h;
    uint32_t      run = 0;
    (void)arg;
    for (;;) {
        if (!atomic_load(&s_on)) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (run != atomic_load(&s_run)) {
            run = atomic_load(&s_run);
            memset(&h, 0, sizeof(h));
        }
        kode_imu_t const m = kode_imu_read();
        if (!isnan(m.accel_x) && !isnan(m.gyro_z)) {
            uint32_t const      now  = kode_uptime_ms();
            motion_feel_t const feel = s_feel;
            motion_t            o    = motion_read();
            sample(&h, &m, &o, now);
            taskENTER_CRITICAL(&s_mux);
            if (run == atomic_load(&s_run)) {
                s_now = o;
            }
            taskEXIT_CRITICAL(&s_mux);
            if (NULL != feel) {
                feel(&m, now);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MOTION_MS));
    }
}

motion_t motion_read(void)
{
    taskENTER_CRITICAL(&s_mux);
    motion_t const m = s_now;
    taskEXIT_CRITICAL(&s_mux);
    return m;
}

void motion_start(motion_feel_t feel)
{
    taskENTER_CRITICAL(&s_mux);
    memset(&s_now, 0, sizeof(s_now));
    atomic_fetch_add(&s_run, 1);
    taskEXIT_CRITICAL(&s_mux);
    s_feel = feel;
    atomic_store(&s_on, true);
}

void motion_stop(void)
{
    atomic_store(&s_on, false);
    s_feel = NULL;
}

void motion_level(void) { atomic_store(&s_level, true); }

void motion_init(void)
{
    cJSON *const       j = cJSON_Parse(kode_file_read("sd/pal/config.json"));
    cJSON const *const o = cJSON_GetObjectItem(j, "motion");
    s_tilt  = knob(o, "tilt");
    s_shake = knob(o, "shake");
    s_still = knob(o, "still");
    if (cJSON_IsTrue(cJSON_GetObjectItem(o, "flip"))) {
        s_tilt = -s_tilt;
    }
    cJSON_Delete(j);
    (void)xTaskCreate(&motion_task, "pal_motion", 5120, NULL, 2, NULL);
}
