# Pocket Pal

One Kode Dot app with fifteen mini apps, all worked by one voice agent. Hold **blue** to talk, release to send. **Red** goes back.

| Mini app | By voice | By hand |
|---|---|---|
| Pip | "Why do cats purr?" | tap: giggle, pad: other faces |
| Music | "Play the frog song", "Stop the music" | blue: play or pause, left and right: songs, up and down: volume |
| Bedtime | "Start my bedtime routine", "I am finished" | right: next picture, left: back |
| Stories | "Tell me a story about a fox" | left and right: choose, blue: play or pause |
| Momo, a pocket pet | "Give Momo an apple", "Put Momo to bed" | left: feed, down: wash, blue: cuddle, right: bed |
| Voices | "I want to talk like a robot" | hold the glass and talk, let go to hear it; left and right: mouse, robot, giant |
| Wand | "Make it snow" | wave, shake or spin the device |
| Phone | "Call the farmer" | left and right: who, blue: call or hang up |
| Robot | "Robot, go left and then up" | pad: one step a press; blue: line up two or three steps, then blue to go |
| What next | "The sock goes first" | left and right: choose a picture, blue or a tap: put it in the row |
| Egg | "Give me a new egg" | carry it gently until it hatches; a pat or a press warms it too |
| Fishing | "Let's go fishing", "Pull it up" | hold still, feel the tug, lift; or press the pad |
| Baker | "Let's bake a cake", "Stir the bowl" | tip to pour, stir round, shake the sprinkles; or press the pad |
| Marble | "Roll the ball to the left" | tip it; or the pad, or tap where it should go. The middle takes how it is held now as level. After 20 seconds the table helps |
| Band | "Play my tune back", "Play the drum" | up: bell, down: drum, left: shaker, right: trumpet; blue: the band plays the tune back |

Swipe, or go on with the pad, for the next page of tiles. Holding blue always talks, in every app.

```
Kode Dot (C, kode-sdk 0.1.6)  -- HTTPS, own CA, device token -->  gateway (Python, your home machine)
 screen, buttons, mic, card                                        Whisper: speech to text, here
 runs the actions, plays sound                                     agent: Claude, or a local model
                                                                   voice: Kokoro here, or ElevenLabs
```

`app/` is the firmware, `gateway/` the home server, `e2e/` the end-to-end proof.

## 1. Gateway

Needs Python 3.11 or later on a machine that stays on, with a fixed address on your Wi-Fi.

```sh
cd gateway
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements.txt
python -m pal_gateway models                 # about 550 MB, checksums pinned
python -m pal_gateway setup 192.168.1.20     # this machine's address
ant auth login   # or set ANTHROPIC_API_KEY, ant CLI: https://platform.claude.com/docs/en/cli-sdks-libraries/cli/quickstart
python -m pal_gateway serve
```

Without Claude: run any OpenAI-compatible server with tool calling, such as `llama-server --jinja -m model.gguf --port 8090`, then `python -m pal_gateway agent local`. The proof uses Qwen 2.5 3B, which is small: it picks the right action, but its answers are plain and it handles one action a sentence. With fifteen apps it now and then opens a game when asked about its subject: "How do you bake a cake?" starts Baker. Claude or a larger model talks better.

### Switch the voice

```sh
python -m pal_gateway voice elevenlabs            # stories
python -m pal_gateway voice kokoro                # and back
python -m pal_gateway voice elevenlabs --replies  # Pip's answers too
```

A running gateway follows at once. Nothing is flashed. If ElevenLabs fails or has no key, Kokoro speaks instead.

The ElevenLabs key goes in `ELEVENLABS_API_KEY`, or in `~/.pocket-pal/secrets/elevenlabs` with `chmod 600`. The voice, the model and the address are in `~/.pocket-pal/settings.json`:

```json
{"elevenlabs": {"voice_id": "...", "model": "eleven_v4", "url": "https://api.eu.residency.elevenlabs.io"}}
```

## 2. Card

Copy what is in `~/.pocket-pal/sdcard/` to the root of the microSD card.

| On the card | What |
|---|---|
| `music/*.mp3` | your songs; the file name is the title, and the name to ask for |
| `pal/routine/1.png`, `2.png`, `3.png` | optional: your own pictures, at most 330 x 280 |
| `pal/config.json` | gateway address, device token, `max_volume`, Momo's night: `bedtime` "20:00", `wake` "06:30", `zone`, and `motion` |
| `pal/pet.json` | filled by itself: when Momo last ate, washed and was cuddled |
| `stories/` | filled by itself: every story heard to its end |

`zone` is a POSIX time zone; `setup` writes the one of Bratislava. To change bedtime, edit `bedtime` on the card and start the app again.

If Egg, Fishing, Baker or Marble is too hard or too lively in a real hand, add this to `pal/config.json` and start the app again. Nothing is flashed. More than 1 means that less movement is enough, or, for `still`, that more trembling still counts as still; from 0.2 to 5. If the marble rolls uphill, add `"flip": true`.

```json
"motion": { "tilt": 1.0, "shake": 1.0, "still": 1.0 }
```

The voices of the toy phone are under `cast` in `~/.pocket-pal/settings.json`: a Kokoro `speaker` number and an ElevenLabs `voice_id` for each person.

## 3. Firmware

Needs ESP-IDF v6.1. Join your Wi-Fi in kodeOS first; the app uses that network.

```sh
cd app
idf.py build
idf.py flash
```

## Security

| Risk | Control |
|---|---|
| Stolen provider key | Keys stay on the gateway. The device holds one revocable token (`setup ... --new-token`). |
| Someone on the Wi-Fi | TLS 1.2 or later, only the gateway's own CA is trusted, `http://` is refused, token checked in constant time, 40 requests a minute. |
| Recording a child | The microphone is open only while blue is held, and the LED is red. Sound stays in memory and is dropped after the turn. The log holds event names and times, not words. |
| Unfit answer or story | Every text is checked before it is spoken: length, word list, no personal questions, no secrets. A story also gets a second look by the model. After two refusals a built-in story plays. |
| Silly voices | Need no network. The recording is in memory only, at most 8 s, and is wiped when the app closes. |
| Toy phone | Another agent plays the part, with no actions at all. "Pretend" is on the glass all the time. Promises of presents or visits, "naughty or nice" and personal questions are replaced. A call ends after 8 turns. A real emergency gets "this is only a toy phone, tell a grown-up". |
| Pet that nags | It never calls for the child, never gets ill, and sleeps from bedtime on. |
| Hurt or frightened child | A fixed "tell a grown-up" answer, which never goes through the model. |
| Agent does something else | Only actions in the firmware's table run. None can delete, buy, message or browse. |
| Lost card | The token on it is readable. Run `setup` with `--new-token`. |

The word list is a net with holes. Keep a parent nearby.

### What leaves the house

| Setting | Goes out |
|---|---|
| agent `claude` | the words of the question, the names of the songs and stories on the card. Claude Opus 5.6 keeps requests for 30 days. |
| agent `local` | nothing |
| voice `elevenlabs` | the text of the story or the answer |
| voice `kokoro` | nothing |

The child's voice itself never leaves the house. Before real use with ElevenLabs, read its terms: users must be adults, zero retention is for enterprise plans only, and its rules on products for children were not verified here.

## Proof

```sh
python e2e/run.py --build app/build --emulator <kode-emu> --out proof
```

Runs the real firmware image in kode-emu 0.5.0, Kode's emulator, one scenario for each mini app, and one for bedtime. It needs root (ports 53 and 123), `mtools`, `dosfstools`, `ffmpeg`, a gateway set up for `192.168.4.1`, and:

```sh
export KODE_EMU_ESP_EMU=$PWD/e2e/esp-emu-clock.sh PAL_ESP_EMU=<the real esp-emu>
```

| Real in the proof | Stand-in |
|---|---|
| firmware image and its drivers, screen, buttons, codec, card, Wi-Fi stack, TLS | the board: Espressif's emulator |
| gateway, Whisper, Kokoro | the child: a synthetic adult voice |
| agent decisions, by Qwen 2.5 3B on this machine | Claude: only against a fake server, in the unit tests |
| | ElevenLabs: only against a fake server, in the unit tests |
| | songs: generated tunes; network clock: a local server, set to 14:00 or 19:58:30 for Momo |
| | the sensor's axes: as `kode.h` and KodeOS describe them. The emulator does not check which way they point |
| motion sensor and touch, with their drivers | the hand: made-up touches and motion samples, with a child's sway and tremble guessed, so the limits of the wand and of the four motion games need a try on the device |

All seventeen runs in `proof/` are from the same final build.

Gateway unit tests: `cd gateway && PYTHONPATH=. pytest tests`.

## Licence

GPL-3.0-or-later, as the Kode SDK it links. See `app/NOTICE.md`.
