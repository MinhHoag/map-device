# MAP (Muse AI Pal)

Pocket e-paper voice companion for the **Seeed XIAO ESP32-S3 Sense** and **Waveshare 1.54-inch V2 e-paper display** (`200x200`). MAP runs **4-bit quantized Citrinet-256 speech-to-text** (`5.99 MB`, `9.65M` parameters) directly on the ESP32-S3 with no PC bridge or cloud ASR, persists offline task edits in NVS with Wi-Fi HTTPS sync, and optionally relays `"ask muse ..."` voice queries over BLE.

![MAP Hardware Showcase](assets/map-showcase.gif)

**Full engineering rationale, dataset methodology, and experiment logs -> [Engineering Report (`docs/ENGINEERING_REPORT.md`)](docs/ENGINEERING_REPORT.md)**

---

## Hardware Proof & Visuals

<!-- Real-life hardware demo video slot -->

| Studio Enclosure Render | Exploded Mechanical Assembly |
| :---: | :---: |
| ![MAP Studio Render](assets/hero-render.png) | ![Exploded Hardware Assembly](assets/exploded-hardware.png) |

| Bench Breadboard Bring-Up | Waveshare 1.54" V2 Rev 2.1 Panel |
| :---: | :---: |
| ![Breadboard Prototype](assets/prototype-breadboard.jpg) | ![Waveshare 1.54-inch E-Paper Module](assets/prototype-epaper-module.jpg) |

| 200x200 1-Bit E-Paper UI Screens | Hardware & Enclosure Design Sheet |
| :---: | :---: |
| ![200x200 E-Paper UI Screens](assets/epaper-ui-screens.png) | ![SmartNote Hardware Design Sheet](assets/hardware-design-sheet.png) |

---

## Measured Results & Key Engineering Choices

| Metric | Baseline (Stock 4-bit) | MAP Fine-Tuned (`model-v1` / Stage 2) | Notes |
|---|---:|---:|---|
| **Model footprint** | 39 MB (FP32) / 9.78 MB (8-bit) | **5,991,488 B (5.99 MB, 6.5x smaller)** | 4-bit BabyTalk GPTQ fits 6 MiB internal flash; 8-bit does not fit flash or PSRAM |
| **Held-out real voice (XIAO mic, N=12)** | 3/12 commands (65.3% WER) | **9/12 commands (75.0%, 9.3% WER)** | `model-v1` (`board_eval_heldout_round.json`) |
| **Held-out messy / distraction speech (N=58)** | 14/58 commands (59.4% WER) | **42/58 commands (72.4%, 8.2% WER)** | `model-v1` vs `44/58` FP32 PC reference |
| **Ask Muse night test (XIAO mic, N=50)** | 0/20 routed (65.6% WER) | **14/20 routed (49.0% WER), 0 false** | Stage 2 output-projection replay (`models/ask-muse-stage2/README.md`) |
| **Broad 1,567-clip corpus WER** | 12.39% (`model-v1`) | **9.29% (`11.03%` on 833 unseen)** | Stage 2 improves general speech and cuts real-human WER `12.91% -> 9.76%` |
| **Clean-transcript parser** | N/A | **109/109 (100%)** | Covers 20 basic, 57 stress, and 32 everyday phrasings |

**Why these choices were made** (detailed in [docs/ENGINEERING_REPORT.md](docs/ENGINEERING_REPORT.md)):
- **Full transcript STT over keyword spotting:** Citrinet-256 outputs free text (`"add task buy milk"`) rather than a closed command list, and shows `"I heard"` on the e-paper for verification.
- **Internal flash `mmap` over SD card or 8-bit weights:** BabyTalk streams all weights per utterance at **~32 MB/s** via internal flash `mmap` (~20x faster than SPI microSD at 1 to 2 MB/s), while 4-bit codebooks shrink `9.78 MB` (8-bit, too large for 8 MiB flash/PSRAM) to `5.99 MB` at a cost of at most 1 command per held-out set.
- **PSRAM audio buffers + 84.5 KB internal SRAM staging:** `recBuffer` (`256 KB`), `wakeRing` (`384 KB`), and `wakePcm` (`48 KB`) live in 8 MiB OPI PSRAM, while BabyTalk's ESP32-S3 SIMD kernels stage weights in an `84.5 KB` internal SRAM pool (`sram_pool.c`, matching the 4-bit format BabyTalk benchmarks at `268 / 363 / 558 ms` on ESP32-S3 for 1 / 2 / 4 s of audio, with shared-pool staging adding ~10 to 17%).
- **F5-TTS voice cloning + acoustic damage augmentation:** Combined `136` XIAO board-mic clips with `427` F5-TTS clips cloned from a `10.8 s` sample (slang, `"uh/um"`, mid-sentence corrections), five acoustic damage modes (including real XIAO noise floor), and `400` LibriSpeech regularization sentences.
- **Frozen-encoder output-projection replay for Ask Muse:** Broad fine-tuning regressed human WER (`12.9% -> 28.8%`) and synthetic-only tuning degraded the corpus (`12.39% -> 24.92%`). Retraining only the final `640 -> 257` INT8 output layer against `host.dll` cached features with frozen-teacher replay gave `14/20` night-test routing and improved broad WER with `0` false actions.
- **Passive piezo, motor removal & hybrid e-paper refresh:** Replaced the unverified `2N2222`/`1N4148` coin motor driver (`motorWiringVerified = false`) with a passive piezo + `100`-ohm resistor for multi-note tones, and cleared e-paper ghosting with full refreshes every 8 partial updates (`FULL_REFRESH_EVERY`) plus a `700 ms` cooldown.
- **Wi-Fi task sync + optional BLE Muse bridge:** Tasks sync directly over TLS HTTPS with NVS offline queuing, while `epaper154_stt_muse` adds a separate NimBLE Link session solely for `"ask muse ..."` chat requests and e-paper reply pagination.

---

## Hardware & Wiring

- **MCU:** Seeed XIAO ESP32-S3 Sense (`8 MiB` flash, `8 MiB` OPI PSRAM, onboard PDM mic on `GPIO 42` CLK / `GPIO 41` DATA)
- **Display:** Waveshare `1.54-inch` B/W V2 Rev 2.1 (`GxEPD2_154_D67`, `200x200` SPI, `3V3` supply, `90` degree clockwise rotation)
- **Controls & Feedback:** 3 tactile pushbuttons (`INPUT_PULLUP` to `GND`), passive piezo buzzer via `100`-ohm resistor
- **Enclosure (`56.0 x 93.1 x 21.3 mm`):** 3D-printed shell with PDM mic port, piezo sound grille, separated USB-C (`9.6 x 3.9 mm` + `0.8 mm` counterbore) and SD slots, and `3.7 V` LiPo pocket

Current breadboard firmware pin assignments (`src/config.h`):

| XIAO Pin | Signal | Notes |
|---|---|---|
| `D0` | `DISPLAY_DATA_PIN` (DIN / MOSI) | Waveshare 1.54" SPI data |
| `D1` | `DISPLAY_CLOCK_PIN` (CLK) | Waveshare 1.54" SPI clock |
| `D2` | `DISPLAY_CS_PIN` (CS) | Display chip select |
| `D3` | `DISPLAY_DC_PIN` (DC) | Data / command |
| `D4` | `DISPLAY_RESET_PIN` (RST) | Display reset |
| `D6` | `DISPLAY_BUSY_PIN` (BUSY) | Busy status input |
| `D7` | `PIEZO_PIN` | Passive piezo + `100`-ohm series resistor (`piezoWiringVerified = true`) |
| `D5` | `MOTOR_PIN` | Disabled (`motorWiringVerified = false`) |
| `D8` | `MENU_PIN` | Active-low switch to `GND` |
| `D9` | `REC_PIN` | Active-low push-to-talk switch to `GND` (shares Sense SD MISO) |
| `D10` | `ACTION_PIN` | Active-low switch to `GND` |
| `GPIO 42 / 41` | `MIC_CLOCK_PIN / MIC_DATA_PIN` | Onboard Sense PDM microphone |

> **Rev 2 PCB Schematic Note:** A custom `50 x 40 mm` 2-layer PCB schematic and Gerber netlist check (`assets/schematic-rev2.png`, `PINOUT.md`) uses an alternate pin grouping (`D0=MENU, D1..D4=CS/DC/RST/BUSY, D5=REC, D6=Piezo, D8=CLK, D9=ACTION, D10=DIN`). Edit `src/config.h` to switch pin maps.

Flash partition table (`partitions.csv`, `8 MiB`):

| Partition | Offset | Size | Purpose |
|---|---:|---:|---|
| `phy_init` | `0x00e000` | `4 KiB` | RF calibration |
| `factory` | `0x010000` | `1.5 MiB` | MAP firmware (`epaper154_stt` / `epaper154_stt_muse`) |
| `model` | `0x190000` | `6.0 MiB` | BabyTalk 4-bit `.mmrt` weights (`5,991,488` bytes) |
| `nvs` | `0x790000` | `448 KiB` | Offline task queue (up to 64 tasks) and display preferences |

---

## Setup & Flashing

Install PlatformIO, copy `src/secrets.example.h` to `src/secrets.h`, and fill in your 2.4 GHz Wi-Fi name, password, and backend user URL. Never commit `src/secrets.h` or credential-bearing binaries.

```powershell
Copy-Item src/secrets.example.h src/secrets.h
pio run -e epaper154_stt
pio run -e epaper154_stt -t upload --upload-port COM3
pio device monitor --port COM3 --baud 115200
```

Replace `COM3` with your board's serial port and close the serial monitor before flashing. PlatformIO environments in `platformio.ini`:
- `epaper154_stt`: Standalone XIAO + 1.54" e-paper + `"Hey Nachos"` wake word + BabyTalk STT + Wi-Fi sync.
- `epaper154_stt_muse`: Adds Muse BLE Link chat (`NimBLE-Arduino`) alongside everything in `epaper154_stt`.
- `epaper154`: Display + tasks + timers without speech recognition.
- `headless_stt` / `headless`: Serial diagnostic builds without display drivers (`headless` is default).

### Speech Model Installation

Both speech models share the exact `5,991,488`-byte format and `0x190000` flash offset (`6 MiB` partition, preserved across normal firmware uploads). Do not erase all flash when keeping existing weights.

1. **Stage 2 Ask Muse + General Speech Model (included in repo):** `models/ask-muse-stage2/ask_muse_stage2_int4.mmrt` (`SHA-256: 6e8aad26b1e11ef2bbef2c3d816a83b192de413a78e64f2cfadedb4236c13b97`). See [`models/ask-muse-stage2/README.md`](models/ask-muse-stage2/README.md).
2. **Base Model v1 Release:** Download `smartnote_stt_int4.mmrt` (`SHA-256: 87afbdff99d9567434a993c93c465d58c267a49fcd7508085b4333dae7152b77`), `MODEL_CARD.md`, and `SHA256SUMS.txt` from the [model-v1 release](https://github.com/MinhHoag/map-device/releases/tag/model-v1). Derived from NVIDIA `stt_en_citrinet_256_ls` (CC BY 4.0) and quantized with [BabyTalk](https://github.com/tlack/babytalk) (MIT code license in [`lib/BabyTalk/LICENSE`](lib/BabyTalk/LICENSE); see [`MODEL_CARD.md`](MODEL_CARD.md) and [`lib/BabyTalk/SOURCE.md`](lib/BabyTalk/SOURCE.md)).

Verify checksum and flash once with `esptool` (`python -m pip install esptool`):

```powershell
Get-FileHash .\models\ask-muse-stage2\ask_muse_stage2_int4.mmrt -Algorithm SHA256
python -m esptool --chip esp32s3 --port COM3 write-flash 0x190000 models/ask-muse-stage2/ask_muse_stage2_int4.mmrt
```

---

## Muse BLE Chat Build (`epaper154_stt_muse`)

Select **`epaper154_stt_muse`** in PlatformIO to combine the 1.54-inch display, `"Hey Nachos"`, BabyTalk transcription, Wi-Fi task sync, and the Muse Bluetooth Link in one firmware image:

1. Keep the [Muse gadget SDK checkout](https://github.com/MinhHoag/muse-ai-pal-gadget/tree/249ec824ff779e087b33457ea34c0cd561b564dd) beside this repository, or set `MUSE_GADGET_SDK` to its root. The build uses its portable Link setup, token proof, sealed device session, and service message codec.
2. Put your own [Muse SDK token](https://gadgets.muse.ai/settings/sdk-tokens) in the SDK checkout's ignored `.sdk-token` file and rebuild (a token-free build is also available for development).
3. Flash `epaper154_stt_muse`, open gadget setup in Muse on the phone, select `MuseGadget-Nachos-XXXXXX`, and tap/release **ACTION** when the e-ink shows **Tap ACTION to pair.**
4. Say **"Hey Nachos, ask Muse what time the library closes"** or hold **REC** and say **"send this to Muse, what time does the library close?"**. The ESP32 transcribes locally, strips the trigger prefix, sends the text over BLE, displays **Waiting for Muse**, and paginates the completed response under **Muse reply** (**ACTION** advances pages / closes the last page; **MENU** dismisses).

If the phone is disconnected or another request is active, the board displays **Queued for Muse** and holds up to **8 requests** in PSRAM in capture order (**Muse queue full** when saturated). Serial `muse` prints status and `muse <message>` tests BLE chat without the microphone.

---

## Controls, Voice Commands & Backend Sync

### Voice & Button Controls
- **Hands-free wake (`"Hey Nachos"`):** Say `"Hey Nachos, add task buy milk"` in one utterance. A 1.5 s window is scored every 750 ms (`wakeCutoff = -17.25f`). After wake, capture gives a 4 s start grace window and ends after 2 s below the pre-wake adaptive room noise threshold. Utterances past 8 s split at word gaps and decode across successive segments (`[STT] Segment`), then run once the utterance ends.
- **Push-to-talk (`REC`):** Hold `REC` up to 8 s, release to transcribe locally (`Transcribing...`, then `I heard`), and execute.
- **Physical navigation:** `MENU` cycles Home / Tasks / Timers (hold `MENU` to return Home; dismisses transcript review). `ACTION` moves cursor selection (hold `ACTION` toggles task done or pauses/resumes timer; advances transcript pages).

Supported voice command grammar (`src/voice_commands.h`, skips up to 2 leading hesitation/breath tokens such as `"u uncheck task three"`):
- `add task <description>`
- `complete task <id>` / `check task ninety three` / `finish` / `done` / `mark task <id> done`
- `uncheck task <id>` / `reopen task <id>` / `undo task <id>`
- `delete task <id>` / `remove task <id>`
- `set a timer for five minutes` / `start timer for thirty seconds` (up to 8 concurrent timers, max 60 min)
- `pause timer one`, `resume timer one`, `cancel timer one`

Task voice commands operate on numeric backend IDs (`#93`, or spoken English numbers `0` to `99`). Serial diagnostics: `help`, `status`, `tasks`, `timers`, `test` (5 s audio diagnostic), `voice <text>`, `invert` (persist black/white polarity), `displaytest`, `mute`, `wifi`, `sync`, `clock <unix_s>`.

### Backend & Display Behavior
- **MockAPI schema (`MAP_BACKEND_URL`):** `GET` on user URL returns `{ "tasks": [...] }`; `/tasks` supports `GET`/`POST`, and `/tasks/<id>` supports `PUT`/`DELETE` with `id`, `text`, `checked`, `userId` (default `9`), `pushed`, `createdAt`, and `clientRequestId`.
- **Clock & TLS:** NTP (`pool.ntp.org`, `time.google.com`) with automatic HTTP `Date` header fallback (`src/sync_clock.h`), keeping Let's Encrypt root validation enabled (`src/backend_ca.h`).
- **E-Paper refresh policy:** Full refresh on page transitions, `REC` start/stop, wake, invert, and every `8` partial updates (`700 ms` minimum cooldown, `1 Hz` countdown throttle).

---

## Repository Structure & Verification

```text
map-device/
|-- assets/                  # Portfolio GIF, studio/CAD renders, schematic, bench photos, charts
|-- docs/
|   `-- ENGINEERING_REPORT.md # Full design rationale, PCB/CAD log, TinyML & sweep benchmarks
|-- lib/BabyTalk/            # ESP32-S3 SIMD Citrinet-256 inference runtime & KWS scorer (MIT)
|-- models/ask-muse-stage2/  # Drop-in 5.99 MB Stage 2 speech model & SHA-256 card
|-- src/                     # ESP32-S3 firmware (main, wake, STT review, NVS sync, Muse BLE)
|-- tests/                   # Host C++ unit tests & Python Ask Muse evaluation unit tests
|-- tools/ask_muse/          # XIAO audio recorder, host C decoder/eval scripts, trainer
|-- MODEL_CARD.md            # Model v1 attribution (NVIDIA CC BY 4.0) & flashing details
|-- partitions.csv           # 8 MiB flash partition layout (1.5 MiB app, 6 MiB model, 448 KiB NVS)
`-- platformio.ini           # PlatformIO environments (headless, epaper154_stt, epaper154_stt_muse)
```

### Running Host Tests

```powershell
# Host C++ tests (requires g++ and upstream cJSON source)
python tests/run_host_tests.py --cjson-dir PATH_TO_CJSON_SOURCE

# Offline Ask Muse evaluation and keyword-gate tests
python -m unittest discover -s tests -v
```

Voice dataset collection, F5-TTS cloning, and GPU fine-tuning scripts live in the separate private [map-voice-training](https://github.com/MinhHoag/map-voice-training) repository. Public assets contain no raw personal recordings or credentials.
