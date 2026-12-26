/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file pal.h
 * @brief What the shell, the voice, the sound and the mini apps share.
 *
 * Three tasks: the UI task (app_main) draws and runs every action; the voice
 * task records, asks the gateway and says the answer; the audio task plays
 * music and stories. A mini app's functions run on the UI task only.
 */
#ifndef PAL_H_
#define PAL_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "gfx.h"
#include "kode.h"

#define PAL_TEXT 200 /**< Bytes of a sentence the UI shows, NUL included. */

/** @brief Milliseconds since a moment; 0 for one that came after the frame's own clock was read. @param now The frame's clock. @param then The moment. */
static inline uint32_t ms_since(uint32_t now, uint32_t then) { return ((int32_t)(now - then) > 0) ? now - then : 0U; }

/* ---- Mini apps ---- */

/** @brief The buttons as a mini app sees them. */
typedef enum { BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_OK } pal_btn_t;

/** @brief Something the agent can do in a mini app. */
typedef struct {
    const char *name;   /**< Letters and '_'.                                  */
    const char *about;  /**< What it does, for the agent.                      */
    const char *schema; /**< JSON Schema of its arguments' properties; "{}".   */
    const char *needs;  /**< JSON array of the required ones; "[]".            */
    bool        shows;  /**< The mini app comes on the glass for it.           */
} pal_action_t;

/** @brief Where the voice is. */
typedef enum { VOICE_IDLE, VOICE_LISTEN, VOICE_THINK, VOICE_SPEAK, VOICE_ERROR } pal_voice_t;

/** @brief A mini app. Any function but icon, draw and act may be NULL. */
typedef struct {
    const char         *id;                                  /**< Short name the agent uses.             */
    const char         *title;                               /**< Name on its tile.                      */
    gfx_color_t         color;                               /**< Colour of its tile.                    */
    const pal_action_t *actions;                             /**< What the agent can do in it.           */
    size_t              n_actions;                           /**< How many.                              */
    void (*init)(void);                                      /**< Once, at start.                        */
    void (*icon)(float cx, float cy);                        /**< Draw its picture on a tile.            */
    void (*open)(void);                                      /**< It comes on the glass.                 */
    void (*close)(void);                                     /**< It leaves the glass.                   */
    bool (*tick)(uint32_t now);                              /**< Every frame; true to draw again.       */
    void (*draw)(uint32_t now);                              /**< Draw the whole frame.                  */
    void (*button)(pal_btn_t b);                             /**< A button was pressed.                  */
    void (*tap)(int x, int y);                               /**< A finger landed.                       */
    void (*lift)(void);                                      /**< The finger left.                       */
    bool (*act)(const char *name, const cJSON *args, char *out, size_t cap); /**< Run an action; say what happened in out. */
    void (*state)(cJSON *o);                                 /**< Add what the agent should know.        */
    void (*voice)(pal_voice_t v, const char *mood);          /**< The voice changed.                     */
    void (*sound_end)(bool ok);                              /**< The program it played ended.           */
    void (*photo)(uint32_t canvas);                          /**< Draw on the canvas, over the frame.    */
    bool quiet;                                              /**< The glass goes dark soon while it plays. */
} pal_app_t;

extern const pal_app_t app_buddy;   /**< The talking face.     */
extern const pal_app_t app_music;   /**< The music player.     */
extern const pal_app_t app_routine; /**< The picture routine.  */
extern const pal_app_t app_story;   /**< The story player.     */
extern const pal_app_t app_pet;     /**< The pocket pet.       */
extern const pal_app_t app_silly;   /**< The silly voices.     */
extern const pal_app_t app_wand;    /**< The magic wand.       */
extern const pal_app_t app_phone;   /**< The toy phone.        */
extern const pal_app_t app_robot;   /**< Bossy robot.          */
extern const pal_app_t app_order;   /**< What comes next?      */
extern const pal_app_t app_egg;     /**< Hatch the egg.        */
extern const pal_app_t app_fish;    /**< Gone fishing.         */
extern const pal_app_t app_cake;    /**< Little baker.         */
extern const pal_app_t app_marble;  /**< Marble roll.          */
extern const pal_app_t app_band;    /**< Pocket band.          */

/* ---- Shell (UI task, but for the posts) ---- */

/** @brief Run the UI; never returns. */
void shell_run(void);

/** @brief Ask for the frame to be drawn again. */
void shell_redraw(void);

/** @brief Keep the glass awake, as a touch does; any task. */
void shell_stay_awake(void);

/** @brief Tell the UI where the voice is; any task. @param v Where. @param text What to show; may be NULL. @param mood The face to make; may be NULL. */
void shell_post_voice(pal_voice_t v, const char *text, const char *mood);


/** @brief Run an agent's action on the UI task and wait for it. @param tool "app_action". @param args Its arguments. @param out What happened. @param cap Room in out. @return true when it worked. */
bool shell_act(const char *tool, const cJSON *args, char *out, size_t cap);

/** @brief The mini apps, their actions and their state, as JSON for the gateway; runs on the UI task and waits. @return Free with cJSON_free(); NULL without memory. */
char *shell_manifest(void);

/** @brief Whether the call comes from the agent, inside shell_act(). @return true when it does. */
bool shell_agent_acting(void);

/* ---- Voice ---- */

/** @brief Start the voice task and listen to the blue button. */
void voice_init(void);

/** @brief Say a sentence once nothing else is being said. @param text Up to PAL_TEXT - 1 bytes. */
void voice_narrate(const char *text);

/** @brief The same, in the voice of somebody on the toy phone. @param who A name the gateway knows. @param text Up to PAL_TEXT - 1 bytes. */
void voice_narrate_as(const char *who, const char *text);

/** @brief Make a silly sound out of what was recorded. @param in 16 kHz mono. @param n Samples. @return As many samples, from malloc(); NULL for nothing. */
typedef int16_t *(*voice_twist_t)(const int16_t *in, uint32_t n);

/** @brief Record while the finger is down, then play it back twisted; nothing leaves the device. @param f The twist. */
void voice_silly_down(voice_twist_t f);

/** @brief The finger is up: stop recording. */
void voice_silly_up(void);

/** @brief Play the last recording again. @param f The twist. */
void voice_silly_again(voice_twist_t f);

/** @brief Whether there is a recording. @return true when there is. */
bool voice_silly_have(void);

/** @brief Wipe the recording. */
void voice_silly_forget(void);

/** @brief Have the gateway write a story and play it as the program. @param topic What it is about. @param save Where to keep it on the card. */
void voice_story(const char *topic, const char *save);

/** @brief Have the voice task play the band's notes until they are over. */
void voice_band(void);

/** @brief Drop a sentence voice_narrate() is saying or has waiting, or a story asked for. */
void voice_hush(void);

/* ---- Sound ---- */

/** @brief What a program is. */
typedef enum {
    SND_MP3,    /**< An MP3 on the card.                  */
    SND_SPEECH, /**< Speech from the gateway.             */
    SND_STORY   /**< A story kept on the card, 24 kHz.    */
} snd_kind_t;

/** @brief Start the audio task. */
void audio_init(void);

/** @brief Play a program in place of the one before; it waits while the sound is held. @param k What it is. @param path "sd/..." or the gateway's path. @param save Where speech is kept on the card once heard whole; NULL for nowhere. */
void audio_play(snd_kind_t k, const char *path, const char *save);

/** @brief Stop the program where it is. @param on true to pause, false to go on. */
void audio_pause(bool on);

/** @brief End the program; no end is posted. */
void audio_stop(void);

/** @brief Whether the program plays, held or not. @return false when paused, ended or none. */
bool audio_playing(void);

/** @brief Whether some of the program has been heard. @return false while a story is still being written. */
bool audio_begun(void);

/** @brief How far the program is. @return 0 to 1000; 0 for speech. */
int audio_progress(void);

/** @brief Loudness of what is heard now. @return 0 to 100. */
int audio_level(void);

/** @brief Take the speaker from the program, or give it back. Blocks until it is silent. @param on true to take. */
void audio_hold(bool on);

/** @brief Say speech from the gateway while the sound is held; blocks. @param path The gateway's path. @param stop Ends it early when true. @return true when it was heard to its end. */
bool audio_say(const char *path, const atomic_bool *stop);

/** @brief Play samples while the sound is held; blocks. @param pcm Mono. @param n Samples. @param rate 16000 or 24000. @param stop Ends it early when true. */
void audio_pcm(const int16_t *pcm, uint32_t n, uint32_t rate, const atomic_bool *stop);

/** @brief Play what a function makes while the sound is held; blocks. @param fill Writes n samples at 24 kHz; false when it is over. @param stop Ends it early when true. */
void audio_mix(bool (*fill)(int16_t *pcm, uint32_t n), const atomic_bool *stop);

/** @brief Set the volume, held under the card's "max_volume". @param v 0 to 100. @return What it is now. */
int audio_set_volume(int v);

/** @brief The volume. @return 0 to 100. */
int audio_volume(void);

/** @brief Tell the UI that a program ended; any task. @param k What it was. @param ok It was heard. */
void shell_post_sound_end(snd_kind_t k, bool ok);

/** @brief Whether the program is one of a kind, playing or paused. @param k The kind. @return true when it is. */
bool audio_has(snd_kind_t k);

/* ---- Gateway ---- */

/** @brief Read sd/pal/config.json and sd/pal/ca.pem and join the Wi-Fi in the background. */
void link_init(void);

/** @brief The largest volume the card allows. @return 0 to 100. */
int link_max_volume(void);

/** @brief The time where the family lives, by the card's "zone". @param now_min Out: minutes since midnight. @return false while the clock is not set. */
bool link_local_time(int *now_min);

/** @brief Whether it is night: from the card's "bedtime" to its "wake". @param soon Out: it is within half an hour before bedtime. @return true at night. */
bool link_night(bool *soon);

/** @brief Whether a request can be made; joins the Wi-Fi when needed. Blocks. @return false with link_error() saying why. */
bool link_ready(void);

/** @brief POST two blocks as one body. Blocks. @param path The gateway's path. @param type The Content-Type. @param a First block. @param an Its bytes. @param b Second block; may be NULL. @param bn Its bytes. @return The JSON answer, to delete; NULL with link_error() saying why. */
cJSON *link_post(const char *path, const char *type, const void *a, size_t an, const void *b, size_t bn);

/** @brief Open a GET whose body is read a piece at a time. @param path The gateway's path. @param from First byte wanted. @return NULL with link_error() saying why. */
void *link_open(const char *path, uint32_t from);

/** @brief Read from link_open()'s body. @param h What link_open() gave. @param buf Where to. @param cap Its room. @return Bytes; 0 at the end; -1 on a failure; -2 when nothing came yet. */
int link_read(void *h, void *buf, int cap);

/** @brief Close what link_open() gave. @param h It; NULL does nothing. */
void link_close(void *h);

/** @brief Why the last call failed, for a person. @return Short text. */
const char *link_error(void);

/* ---- Small sounds ---- */

/** @brief A sound made on the spot. */
typedef enum { FX_WAVE, FX_SHAKE, FX_SPIN, FX_MUNCH, FX_SPLASH, FX_GIGGLE, FX_LULLABY, FX_RING, FX_STEP, FX_BUMP, FX_TADA, FX_HMM, FX_CRACK, FX_PEEP, FX_PLOP, FX_GLUG, FX_WHISK, FX_DING, FX_TOCK, FX_COUNT } fx_t;

#define FX_RATE 24000 /**< Samples a second. */

/** @brief Play a small sound over the program, once nothing else is being said. @param k Which. */
void fx_play(fx_t k);

/** @brief The samples of a small sound, made the first time and kept; voice task only. @param k Which. @param n Out: how many. @return NULL without memory. */
const int16_t *fx_make(fx_t k, uint32_t *n);

/* ---- The band ---- */

/** @brief An instrument. */
typedef enum { BAND_BELL, BAND_DRUM, BAND_SHAKER, BAND_HORN, BAND_COUNT } band_t;

/** @brief Get the band ready. */
void band_init(void);

/** @brief Play a note at once, over the ones that still sound. @param what The instrument. @param midi The note; the bell's and the horn's only. */
void band_note(band_t what, int midi);

/** @brief audio_mix()'s source; the voice task's alone. @param pcm Where to. @param n Samples. @return false when the band has been quiet for a while. */
bool band_fill(int16_t *pcm, uint32_t n);

/** @brief After band_fill(): whether notes wait. @param drop Forget them, and what still sounds. @return true when some wait. */
bool band_rest(bool drop);

/* ---- Motion ---- */

#define MOTION_MS 20 /**< Between samples. */

/** @brief What the hands do, since motion_start(). */
typedef struct {
    float    tilt_x;   /**< Lean to the right, in g, from how it was held at the start; -1 to 1. */
    float    tilt_y;   /**< Lean to the glass's bottom, the same way.                            */
    float    turn;     /**< Rotation, smoothed, degrees a second.                                */
    float    stirred;  /**< How far a stirring hand went round, radians in all.                  */
    uint32_t still_ms; /**< How long the hands have been quiet.                                  */
    uint32_t shakes;   /**< Jerks so far.                                                        */
    uint32_t moves;    /**< Samples in which the hands were not quiet.                           */
    bool     ready;    /**< The rest means something.                                            */
} motion_t;

/** @brief A mini app's own look at every sample; on the motion task. */
typedef void (*motion_feel_t)(const kode_imu_t *m, uint32_t now);

/** @brief Start the motion task and read the card's "motion" limits. */
void motion_init(void);

/** @brief Read the motion sensor from now on. @param feel Called for every sample; may be NULL. */
void motion_start(motion_feel_t feel);

/** @brief Stop reading. */
void motion_stop(void);

/** @brief Take how it is held now as level. */
void motion_level(void);

/** @brief What the hands did so far; any task. @return A copy. */
motion_t motion_read(void);

#endif /* PAL_H_ */
