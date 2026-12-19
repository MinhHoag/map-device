# MAP (Muse AI Pal) Engineering Report & Design Log

Technical record of hardware bring-up, enclosure and PCB revisions, on-device TinyML quantization, F5-TTS voice cloning and stress testing, hands-free wake-word detection, dual-transport connectivity (Wi-Fi HTTPS sync and Muse BLE chat), and the Ask Muse output-projection training sweep.

Every figure in this report comes directly from logged firmware checks, host C++ / Python unit suites, bit-exact desktop C runtime evaluations, and recorded XIAO PDM microphone sessions.

---

## 1. System Overview & Core Engineering Constraints

**MAP (Muse AI Pal)** is a pocket voice-note, task, and timer companion built on a **Seeed XIAO ESP32-S3 Sense** paired with a **Waveshare 1.54-inch B/W V2 Rev 2.1 e-paper display** (`200x200`, 1-bit SPI, 3.3 V logic).

The system was designed around four hard hardware and operational constraints:

1. **Zero PC or cloud dependency for core voice capture:** Speech recognition (`Citrinet-256`, 9.65M parameters) executes locally inside 8 MiB of internal flash and 8 MiB of OPI PSRAM on the ESP32-S3 via BabyTalk (`mmrt`).
2. **Always-readable display without continuous power:** A bistable 200x200 e-paper panel preserves tasks, timers, transcripts, and companion expressions with zero holding current between refreshes.
3. **Resilient offline state with direct Wi-Fi sync:** Tasks persist atomically in Non-Volatile Storage (NVS) across power cycles and synchronize over HTTPS with a REST backend when Wi-Fi is available, without requiring a phone app for task management.
4. **Optional BLE voice relay to Muse:** A separate `epaper154_stt_muse` build embeds NimBLE (`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1`) and the Muse Link sealed session codec so `"ask muse ..."` and `"send this to muse ..."` utterances are transcribed on-device, forwarded to the phone over BLE, and paginated back onto the e-paper display.

---

## 2. Hardware Design, Iterations & Bench Bring-Up

### 2.1 Component Selection (Why & How)

| Subsystem | Selected Component | Why Chosen | Implementation Details |
|---|---|---|---|
| **MCU & Mic** | Seeed XIAO ESP32-S3 Sense | Classic ESP32 lacks ESP32-S3 SIMD/vector instructions and 8 MiB OPI PSRAM needed by BabyTalk; Sense module integrates a PDM microphone and USB-C LiPo charging in a thumb-sized package. | 8 MiB QIO flash, 8 MiB OPI PSRAM, 512 KiB internal SRAM; onboard PDM mic on `GPIO 42` (CLK) and `GPIO 41` (DATA); external U.FL 2.4 GHz antenna. |
| **Display** | Waveshare 1.54" B/W V2 Rev 2.1 | Bistable `200x200` monochrome e-paper keeps tasks visible with no backlight draw and supports partial window updates (~0.6 s vs ~2 to 3 s full refresh). | Driven by `GxEPD2_154_D67` over 4-line SPI at 1 MHz; powered strictly from `3V3` (never 5 V); rotated 90 degrees clockwise (`EPD_ROTATION = 1`). |
| **Controls** | 3x momentary tactile switches | Dedicated physical affordances eliminate deep menu hierarchies for one-handed use (`MENU`, `REC` / push-to-talk, `ACTION`). | Wired active-low to common `GND` using ESP32-S3 internal `INPUT_PULLUP` resistors (no external pullup resistors required). |
| **Audio Feedback** | Passive piezo buzzer + 100-ohm resistor | Passive piezo allows firmware-synthesized multi-note melodies (startup chirp, click, record start, error, timer alarm), unlike an active buzzer fixed to one pitch. | Driven via `tone()` on `fxTask` (Core 1, priority 3) through a 100-ohm current-limiting resistor; `silence()` forces the pin `LOW` after playback so the transducer never buzzes continuously. |
| **Power** | 3.7 V single-cell LiPo pouch | Charged directly via the XIAO's integrated USB-C charger (`BAT+` / `BAT-` underside pads). | No onboard voltage/fuel gauge is fitted; firmware keeps `batteryPercent = -1` until hardware sensing is added. |

### 2.2 Mechanical Enclosure & CAD Revisions

![Exploded Mechanical Assembly](../assets/exploded-hardware.png)

![SmartNote Hardware Design Sheet](../assets/hardware-design-sheet.png)

The mechanical enclosure (`smartnote case only.step` / `smartnote_usbc_fix.step`) evolved through several CAD iterations to resolve real physical clearances and acoustic bottlenecks:

- **Final dimensions:** `56.0 x 93.1 x 21.3 mm`, 1.5 mm walls, 5 mm perimeter fillets, subtle 1.0 mm front/rear domes, three raised button keycaps, and a top keyring loop centered on the display end.
- **Acoustic ports added:** A sealed plastic shell severely attenuates both the Sense PDM microphone and piezo buzzer. Revisions added a 1.0 to 1.5 mm mic aperture aligned with the Sense mic port and a 1 mm hole grille positioned over `BZ1`.
- **PCB corner clearance:** An earlier 14 mm front-corner radius clipped the corners of the `50 x 40 mm` internal PCB; squaring the lower internal corners resolved the interference without widening the case.
- **Separated USB-C and microSD openings:** An initial wide opening merged the USB-C port and microSD slot into one structural weak spot. The revised CAD separates them with a >= 1.2 mm solid wall bar: a `9.6 x 3.9 mm` (1.5 mm corner radius) USB-C through-hole with a `12.5 x 6.8 mm` x 0.8 mm exterior counterbore for bulky cable overmolds, alongside an isolated `12.5 x 2.0 mm` SD slot.

### 2.3 2-Layer PCB Verification & Why the Bench Build Used Breadboard Wiring

![Rev 2 Schematic without Motor](../assets/schematic-rev2.png)

A `50 x 40 mm` 2-layer PCB was laid out and exported to Gerbers for rapid fabrication. Because raw Gerber files carry no logical net names, the complete electrical netlist was reconstructed directly from copper geometry and drill hits across both layers. Every net matched the schematic with zero shorts, zero missing connections, and SMD 0805 series resistors verified in place.

However, the physical prototype and demo ran on a breadboarded XIAO + Waveshare harness instead of a populated SMT PCB for two concrete engineering reasons:

1. **Through-hole parts blocked fast SMT turnaround:** On that board revision, `Q1` (TO-92 `2N2222`) and `D1` (DO-35 `1N4148`) were through-hole footprints and board-level decoupling capacitors (`100 nF` at display `J1` and `10 uF` at `J2`) were omitted. Converting to `MMBT2222A` (SOT-23) and `1N4148W` (SOD-123) plus JLCPCB assembly sourcing exceeded the schedule window.
2. **Underside battery pads and bench iteration:** The XIAO `BAT+` / `BAT-` pads sit underneath the module and become unreachable once plugged into female headers, while pin assignments were still being tuned between the schematic and bench harness.

### 2.4 Hardware & Wiring Changes Across Iterations

| Change | Before (Rev 1 / Tinkered) | After (Rev 2 & Current Firmware) | Why We Made This Change |
|---|---|---|---|
| **Coin vibration motor** | 3 V coin motor on `D7` driven by `2N2222` NPN + base resistor + `1N4148` flyback diode. | **Removed from Rev 2 schematic** (`hardware/PINOUT.md`); disabled in firmware (`motorWiringVerified = false`, moved to `D5`). | Mapped `2N2222` / `1N4148` and the 3.3 V supply rail were not verified for the coin motor's startup inrush current, whereas the passive piezo already provided clear tactile/audio feedback with one resistor. |
| **Piezo buzzer pin** | `D5` in early code, `D6` in Rev 2 schematic. | **`D7` in `src/config.h`** (commit `0b55659`), with `MOTOR_PIN` moved to `D5` (`piezoWiringVerified = true`). | Matches the physical breadboard jumper and guarantees the piezo and disabled motor pin never collide. |
| **Display & button pin grouping** | Interleaved pins (`D0=MENU, D1..D4=EPD, D5=REC, D8=CLK, D9=ACTION, D10=DIN`). | **Grouped in `src/config.h`** (commit `dcff599`): `D0..D4, D6` for display SPI/control; `D8, D9, D10` for `MENU, REC, ACTION`. | Matched the physical breadboard layout cleanly and kept jumper wires organized. |
| **Onboard microSD slot** | Available if `D9` remained free. | **Traded away** (`D9` used by a physical push button). | `D9` shares the Sense board's SD `MISO` line. Because BabyTalk reads weights from internal flash rather than SD, using `D9` for a button had zero runtime downside. |

### 2.5 Bench Prototype Photos & Hardware Bring-Up Debugging Log

| Breadboard Prototype | Waveshare 1.54" V2 Rev 2.1 Module | Partial-Refresh Ghosting Observed |
| :---: | :---: | :---: |
| ![Breadboard Prototype](../assets/prototype-breadboard.jpg) | ![Waveshare 1.54-inch Module](../assets/prototype-epaper-module.jpg) | ![E-Paper Bring-Up Ghosting](../assets/prototype-epaper-bringup.jpg) |

Three concrete hardware faults were diagnosed and resolved during physical bring-up:

1. **`Busy Timeout!` and blank e-paper panel:** Initial Waveshare 1.54" bring-up hung with `Busy Timeout!` and no screen flash. Probing directly across display `VCC` and `GND` with a multimeter measured an erratic `-2.5 V` reading while adjacent bus wires measured ~3 V, isolating a defective/loose breadboard power jumper. Replacing the `3V3` jumper restored a solid `+3.3 V` at the panel header, cleared `Busy Timeout!`, and enabled immediate display updates.
2. **E-paper partial-refresh ghosting (visible in right photo above):** Rapid consecutive partial updates on the 1.54" V2 panel accumulated gray background artifacts and overlapping remnants (`Timers` / `05:00` ghosting). **Fix (`src/main.cpp`):** Implemented a hybrid refresh controller with a `700 ms` completion cooldown (`MIN_REDRAW_MS`), 1 Hz throttling for countdown-only updates, full refreshes on every screen transition, `REC` start/stop, wake, polarity inversion, and an automatic full clear every `8` partial updates (`FULL_REFRESH_EVERY = 8`). On `MAP_REAL_154`, partial refreshes also compute a byte-diff bounding box (`previousFrame[5000]`) so only changed pixel regions update.
3. **External U.FL antenna dependency for RF:** Hardware diagnostics on a Sense board with a damaged external U.FL antenna confirmed that Wi-Fi HTTPS sync and NimBLE advertising require an intact external antenna per Seeed specifications, whereas local microphone capture, BabyTalk STT, NVS task storage, timers, and display output remain fully functional without RF.

**Rendered 200x200 1-Bit E-Paper UI Screens (`home`, `tasks`, `checked`, `timers`, `recording`, `sleep`):**

![Rendered 200x200 E-Paper UI Screens](../assets/epaper-ui-screens.png)

---

## 3. On-Device TinyML Architecture: Citrinet-256 + BabyTalk 4-Bit

![TinyML Memory Map and PSRAM Allocation](../assets/tinyml-memory-map.png)

### 3.1 Why Full Speech-to-Text Transcripts Instead of Keyword Spotting (KWS)

- **Why not KWS:** Traditional microcontroller KWS (e.g., classifying 4 to 12 fixed words) can only detect closed intents like `"yes"`, `"no"`, or `"timer"`. It cannot capture arbitrary free-text tasks such as `"add task buy milk"` or `"add task finish the lab report"`.
- **Why transcript-first Citrinet-256:** Running full CTC speech-to-text on-device produces an editable lowercase text string that supports both structured commands and open-ended task titles, and lets the user visually inspect what the device heard on the e-paper `"I heard"` screen (`src/transcript_review.h`).
- **Base model:** NVIDIA [`stt_en_citrinet_256_ls`](https://huggingface.co/nvidia/stt_en_citrinet_256_ls) (9.65M deployed parameters, 1D time-channel separable convolutional CTC encoder, 256 SentencePiece tokens + blank token = 257 output classes, CC BY 4.0), compiled and executed via Thomas Lackner's [BabyTalk](https://github.com/tlack/babytalk) `mmrt` runtime with ESP32-S3 SIMD assembly kernels (`lib/BabyTalk/src/mmrt_s3.S`).

### 3.2 Why 4-Bit GPTQ Codebooks & Internal Flash `mmap` (Not 8-Bit, Not SD Card)

| Format / Storage | Model Size | Fits 8 MiB Internal Flash? | Fits 8 MiB PSRAM? | Why Chosen / Rejected |
|---|---:|---|---|---|
| Float32 (`.nemo`, PC) | 39 MB | No | No | Desktop training and reference evaluation only. |
| 8-bit quantized (`.mmrt`) | 9.78 MB | No | No | Exceeds both the 8 MiB flash chip and 8 MiB PSRAM; would require a 16 MiB (`N16R8`) module. |
| **4-bit GPTQ codebooks (`smartnote_stt_int4.mmrt`)** | **5,991,488 B (5.99 MB)** | **Yes (6.5x compression)** | Not needed in RAM | **Shipped:** Fits cleanly inside a 6 MiB flash partition and costs at most 1 command per held-out set vs 8-bit. |

**Why internal flash `mmap` instead of an external microSD card:**
1. BabyTalk streams every model weight layer-by-layer during each inference pass. Internal QIO flash via `esp_partition_mmap` sustains **~32 MB/s**, whereas microSD over SPI sustains only **~1 to 2 MB/s** (~20x slower) and cannot be memory-mapped directly by the CPU.
2. Dropping the microSD slot freed `D9` for the physical button layout.

### 3.3 Flash Partition Layout & Dual-RAM Execution Budget

**8 MiB Flash Layout (`partitions.csv`):**

| Partition | Offset | Size | Purpose |
|---|---:|---:|---|
| `phy_init` | `0xe000` | 4 KiB | PHY calibration data |
| `factory` | `0x10000` | 1.5 MiB (`0x180000`) | Application firmware (no OTA slots, freeing space for speech weights) |
| `model` | `0x190000` | 6.0 MiB (`0x600000`) | BabyTalk 4-bit `.mmrt` weights (5,991,488 bytes, preserved across firmware uploads) |
| `nvs` | `0x790000` | 448 KiB (`0x70000`) | Up to 64 persisted offline tasks (`~16 KB` rewritten atomically), display polarity |

> **Partition change note:** Early SmartNote drafts placed the model at `0x210000` with only `20 KB` for NVS at `0x9000`. Consolidating firmware into a `1.5 MiB` slot at `0x10000` and moving NVS to `0x790000` (`448 KiB`) gave atomic `~16 KB` NVS task snapshots generous wear-leveling headroom while leaving a contiguous `6.0 MiB` slot at `0x190000`.

**8 MiB PSRAM vs 512 KiB Internal SRAM Allocation:**
- **PSRAM buffers:**
  - `recBuffer`: **256 KB** (`8 s` at `16 kHz`, 16-bit mono PCM, `src/main.cpp`)
  - `wakeRing`: **384 KB** (`12 s` continuous ring buffer, `src/wake_audio.h`)
  - `wakePcm`: **48 KB** (`1.5 s` wake-word scoring window, `src/wake_word.h`)
  - `kws_phrase_t`: **~41 KB** (`lib/BabyTalk/src/stt_engine.c`)
- **Internal SRAM (`sram_pool.c`):** BabyTalk reserves one contiguous **84.5 KB** block (`SRAM_POOL_BYTES = 84 * 1024 + 512`) early at boot before heap fragmentation occurs, keeping a `40 KB` reserve (`s_act_reserve`) for DMA and stack. BabyTalk's published ESP32-S3 benchmark for this 4-bit format (without PSRAM weight caching) is **268 / 363 / 558 ms** for 1 / 2 / 4 seconds of audio, with shared-pool staging adding roughly 10 to 17%.
- **Audio/UI concurrency:** `audioTask` runs pinned on **Core 0** at `configMAX_PRIORITIES - 1`, reading I2S PDM frames into `recBuffer` and `wakeRing` continuously so blocking e-paper refreshes (0.6 to 3 s) never drop audio samples.
- **Bit-exact desktop verification:** Compiling the firmware's BabyTalk C runtime (`stt_core.c`, `mmrt.c`, `mmrt_ref.c`, `mmrt_port.c`) into a desktop shared library (`host.dll` / `host.dylib`) produces outputs bit-identical to the ESP32-S3, enabling deterministic regression testing over thousands of audio clips.

---

## 4. Voice Cloning, Stress Testing & Model v1 Fine-Tuning

![4-Bit Compression and Held-Out Results](../assets/tinyml-compression-results.png)

### 4.1 Why Stock Citrinet Failed & How the Training Dataset Was Constructed

Out of the box, stock 4-bit Citrinet-256 achieved only **3/12 commands (65.3% WER)** on held-out recordings from the XIAO PDM microphone. Typical failures showed acoustic mismatch and domain bias (`"lock the door"` decoded as `"lock the noor"`; `"wash my dishes"` decoded as `"wash my dis"`).

To adapt the model without recording thousands of live takes by hand, a 4-part dataset pipeline (`map-voice-training`) was built:

1. **Real XIAO Board-Mic Captures (`136` clips, `77` labeled):** Recorded directly through the XIAO PDM mic over USB serial (`bridge.py` / `collect.py`), including a 50-phrase guided session. Real clips were repeated `3x` to `4x` (`--user-repeat`) during training so genuine PDM microphone frequency response anchored the weights.
2. **F5-TTS Voice Cloning (`427` synthetic clips, `clone.py`):** Cloned the speaker's voice from a **10.8-second** reference sample (`me.m4a`) using F5-TTS (`16 kHz` output) to cover conversational variation that is slow to collect manually:
   - `20` direct command baselines
   - `57` stress phrases containing mid-utterance corrections (`"Add a task to email Sam. Wait, I meant Alex."`), pauses, and fillers (`"Uh, add, um, finish the slides, uh, for Thursday."`)
   - `200` casual/slang style utterances
   - `150` heavy-disfluency phrases (`"uh"`, `"um"`, `"like"`, restarts)
3. **Acoustic Damage Augmentation (`finetune.py`):** Generated `1` damaged copy per training clip randomly sampled across five real failure modes:
   - `board_noise`: tiled real silence-floor noise recorded from the XIAO PDM mic
   - `noise`: additive white noise
   - `quiet`: low-gain attenuation
   - `dropout`: short zeroed audio dropouts
   - `muffle`: moving-average low-pass filter simulating pocket/covered microphone attenuation
4. **General English Anchor (`400` LibriSpeech sentences):** Mixed `400` utterances from LibriSpeech `dev-clean` into every training batch to prevent catastrophic collapse of broad English vocabulary.

Training ran in NeMo (`finetune.py`) on an RTX 3050 Laptop (4 GB VRAM) using `AdamW` (`lr = 5e-5` to `1e-4`, `weight_decay = 1e-3`, `CosineAnnealing` with 10-step warmup, 15 epochs, batch size 8, `16-mixed` precision), producing `citrinet_ls_ho.nemo`, then mapped via `export_babytalk.py` and quantized to 4-bit codebooks via BabyTalk's Docker GPTQ exporter (`smartnote_stt_int4.mmrt`, **5,991,488 bytes**, SHA-256 `87afbdff99d9567434a993c93c465d58c267a49fcd7508085b4333dae7152b77`).

### 4.2 Held-Out Benchmarks: Stock vs Fine-Tuned & Precision Trade-Off

Evaluated on held-out clips never included in training, using the bit-exact BabyTalk C runtime (`board_eval_heldout_round.json` and `board_eval.json`):

| Evaluation Set | Stock FP32 (PC) | Stock 8-bit | Stock 4-bit (Board) | Fine-Tuned FP32 (PC) | Fine-Tuned 8-bit | **Fine-Tuned 4-bit (Shipped)** |
|---|---|---|---|---|---|---|
| **Real Voice, XIAO Mic (`N=12`)** | 3/12 (69.8% WER) | 3/12 (63.1% WER) | 3/12 (65.3% WER) | 10/12 (6.5% WER) | 9/12 (10.2% WER) | **9/12 (75.0%, 9.3% WER)** |
| **Cloned Voice (`N=19`)** | 11/19 (30.7% WER) | 9/19 (38.3% WER) | 7/19 (43.6% WER) | 17/19 (5.8% WER) | 16/19 (6.2% WER) | **15/19 (78.9%, 8.7% WER)** |
| **Distraction / Messy Speech (`N=58`)** | 21/58 (55.8% WER) | 17/58 (58.2% WER) | 14/58 (59.4% WER) | 44/58 (9.1% WER) | 43/58 (10.0% WER) | **42/58 (72.4%, 8.2% WER)** |
| **Unseen Teammate Speaker (`N=6`, `board_eval.json`)** | 1/6 (43.7% WER) | 1/6 (63.7% WER) | 1/6 (59.7% WER) | 5/6 (11.6% WER) | 4/6 (13.4% WER) | **3/6 (50.0%, 22.1% WER)** |
| **LibriSpeech `test-clean` (`N=100`)** | 4.3% WER | 6.8% WER | 9.1% WER | 19.8% WER | 23.6% WER | **34.5% WER** *(domain trade-off)* |

**Key quantitative takeaways:**
- Dropping from 8-bit (`9.78 MB`, cannot fit) to 4-bit GPTQ codebooks (`5.99 MB`, fits flash) cost **at most 1 command per held-out set** while reducing model footprint by **6.5x** from FP32 (`39 MB -> 5.99 MB`).
- Fine-tuning produced large gains on target-domain command speech (real voice `65.3% -> 9.3%` WER; distraction speech `59.4% -> 8.2%` WER), at the cost of higher error on out-of-domain literary LibriSpeech audio (`9.1% -> 34.5%` WER).
- On an unseen teammate speaker (`N=6`), accuracy improved from `1/6` to `3/6` (4-bit) and `4/6` (8-bit), showing partial speaker generalization alongside an expected unseen-speaker gap.

### 4.3 Stress-Test & Parser Benchmarks

- **Cloned Stress-Test Suite (`me_phrases_stress.csv`, `N=57`):** Self-corrections, pauses, filler words, and casual phrasing scored **51/57 (89.5%)** end-to-end command extraction pass. Example: *"Uh, add, um, finish the slides, uh, for Thursday."* -> heard `"a ha add finish the slides for thursday."` -> parsed command `add finish the slides for thursday` (`pass=True`).
- **Clean-Transcript Parser Benchmark:** **109/109 (100%)** pass across 20 basic, 57 stress, and 32 everyday phrasing variants.
- **Live PC-Bridge Test:** Speaking live into the XIAO PDM mic with the exported 4-bit model running on the PC achieved **~70% end-to-end** command completion.

---

## 5. Hands-Free Wake Word ("Hey Nachos") & Continuous Capture

### 5.1 Why Reuse Citrinet CTC Scoring Instead of a Separate Wake Model

Adding a separate always-on wake-word engine (such as Espressif WakeNet or microWakeWord) either restricted us to vendor-fixed wake words (e.g. `"Hi ESP"`) or required extra SRAM/flash alongside BabyTalk. Instead, `src/wake_word.h` reuses the already-open Citrinet-256 model via `stt_engine_set_phrase({"hey nachos"})` (`lib/BabyTalk/src/kws.c`), performing CTC forced-alignment log-likelihood scoring directly on the `16 kHz` ring buffer.

### 5.2 How Continuous Capture & Adaptive Endpointing Work

1. **Sliding Detector Window (`src/wake_audio.h`):** Core 0 streams `16 kHz` mono PCM continuously into the `384 KB` PSRAM `wakeRing` (`12 s`). Every **750 ms** (`wakeHop = 12,000` samples), the firmware copies a **1.5 s** window (`wakeWindow = 24,000` samples) into `wakePcm` and checks the `"hey nachos"` score against `wakeCutoff = -17.25f`.
2. **Pre-Wake Adaptive Room Noise Floor (`wakeThresholdBefore`):** Rather than relying on a fixed energy threshold that breaks in slightly louder or quieter rooms, the firmware inspects `50` frames of `20 ms` each (`1.0 s`) immediately *before* the wake phrase boundary, removes the PDM microphone's DC offset per frame, computes frame power, sorts the 50 powers, and sets the speech threshold from the 25th percentile (`power[12]`):
   $$\text{threshold} = \max\left(32^2,\ \min(P_{25}, 16384^2) \times 4\right)$$
   Using the 25th percentile ignores brief transients and gives an adaptive threshold of 2x ambient RMS.
3. **Grace Period, Endpointing & Multi-Segment Utterances:** Once triggered, the user has a **4-second** start grace window (`wakeStartGrace`) to begin speaking; capture ends after **2 seconds** below the adaptive speech threshold (`wakeEndPause`). Utterances longer than 8 seconds do not truncate: the firmware slices audio at inter-word pauses, transcribes successive segments (`[STT] Segment`), joins them, and executes the command once the utterance ends.

### 5.3 Wake-Word Test Results & Power Cost Analysis

- **Live Board Tone Test (`wake-test`):** **4/6** valid live attempts woke the board across normal (`1/1`), loud (`2/3`), and soft (`1/2`) vocal levels (2 silent warm-up takes excluded where the user did not speak).
- **Synthetic Compatibility Regression Check (`muse-word-v2/MODEL_CARD.md`):** **8/8** `"hey nachos"` detections with **0/30** false triggers on non-wake clips at the unchanged `-17.25` threshold.
- **Power & Battery Trade-Off Analysis:** Because the current firmware keeps the CPU and Wi-Fi radio awake while only the e-paper panel hibernates (`display.hibernate()`), continuous mic streaming plus periodic 750 ms wake scoring adds steady current draw (Seeed's XIAO ESP32-S3 Sense reference lists ~64.5 mA for active mic + SD recording; an illustrative +20 mA delta represents ~4 percentage points/hr on a 500 mAh cell or ~2%/hr on a 1,000 mAh cell). Direct active/idle/sleep mA rail measurements have not been logged with a power meter yet.

---

## 6. Dual-Transport Connectivity: Standalone Wi-Fi Sync & Muse BLE Bridge

### 6.1 Standalone Wi-Fi Task Sync (`src/task_sync.h`, `src/task_store.h`, `src/sync_clock.h`)

- **Why direct Wi-Fi HTTPS:** Works fully standalone without requiring the Muse app or any phone relay running in the background.
- **Offline persistence & conflict protection:** Edits write atomically to NVS (`tasks-v1` blob inside `map-tasks` namespace, up to `64` tasks) before updating UI state. Every offline creation carries a 128-bit hex `clientRequestId` (`clientKey`) for idempotent retry recovery across dropped HTTP responses, a monotonic `revision` and `taskGeneration` counter so stale background `GET` snapshots never overwrite newer local checkbox edits, and tombstone retention until backend `DELETE` confirmation.
- **Clock & TLS:** Sync runs TLS HTTPS validated against bundled Let's Encrypt roots (`ISRG Root X1` and `X2` in `src/backend_ca.h`). System time initializes via NTP (`pool.ntp.org`, `time.google.com`) with an automatic unauthenticated HTTP `HEAD` `Date` header fallback (`parseHttpClock`) when NTP is blocked.

### 6.2 Why Muse Chat Uses BLE While Task Sync Stays on Wi-Fi (`epaper154_stt_muse`)

During integration, we evaluated consolidating everything onto BLE using `muse-gadget-sdk` (including upstream BLE Standalone mode). Inspecting `protocols/mgcommands.h` and `mg_proto.c` showed that the Muse Gadget BLE service (`65E6635D-174A-4AF0-805E-D1EDED7C2A63`) exposes audio streaming, UI input, captions, and an encrypted Noise VM tunnel (`mg_command_session`), not a generic REST proxy for third-party task backends, and consumes the gadget's single NimBLE peripheral connection (`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1`).

Consequently, MAP uses **clean transport separation** in `epaper154_stt_muse`:
- **Task management & timers** stay standalone over Wi-Fi HTTPS + NVS.
- **Conversational AI queries** (`"Hey Nachos, ask Muse ..."` or `"send this to Muse ..."`) are transcribed locally on-device, matched and stripped of their prefix (`src/muse_bridge.h`), and transmitted over the encrypted Muse Link BLE session (`src/muse_bridge.cpp`, `src/muse_chat.h`).
- **Offline/busy resilience (`src/muse_pending.h` & `src/muse_reply.h`):** Up to **8 outbound requests** (`queueCapacity = 8`, max 3,800 escaped bytes per 4,096-byte service frame) queue in PSRAM while disconnected and drain in FIFO order once the phone connects (partial frames retry safely; lost post-send ACKs transition to `Delivery unknown` rather than duplicating). Incoming NDJSON stream replies buffer in PSRAM (`ReplyReader`, matching `message_id` / `reply_to_message_id` / `session_id`) and paginate onto the 200x200 e-paper screen under **Muse reply**.

---

## 7. "Ask Muse" Adaptation & Overnight 3-Stage Training Sweep

### 7.1 Baseline Failure & Corpus Audit

Across the consolidated, SHA-deduplicated speech evaluation corpus (`accuracy-corpus`: **2,329** scanned WAV files -> **2,164** unique PCM hashes -> **1,567** labeled clips totaling **5,733.5 seconds** across Minh, Quy, F5 clones, Windows TTS synthetic voices, and augmented clips), `model-v1` scored **0/101** `"ask muse"` prefix matches (`0/20` on real XIAO recordings). In acoustic decoding, `"ask muse"` collapsed to `"ask use"`, `"ask me"`, `"task use"`, or `"ask mese"`.

### 7.2 Why Naive Fine-Tuning & Synthetic-Only Training Failed (and What Proved Feasibility)

Three intermediate experiments shaped the final training design:

| Experiment | Method | Positive Gain | General Speech Impact | Conclusion |
|---|---|---|---|---|
| **1. Broad full-model fine-tuning** | Unfrozen Citrinet fine-tune on new phrase clips | Improved phrase recall | **Regressed human WER `12.9% -> 28.8%`** | Too destructive without frozen encoder and strong replay controls. |
| **2. Synthetic-only phrase fine-tune (`ask-muse-synthetic-v1`)** | 90 Microsoft David + 9 padded short clips, Zira dev, Mark blind | Mark exact prefixes `0/9 -> 6/9` (`0/9` false) | **Degraded 1,567-clip corpus WER `12.39% -> 24.92%`** (exact sentences `53.7% -> 14.2%`) | Synthetic TTS voices overfit output weights and broke real human acoustics. |
| **3. Post-hoc frozen-logit keyword rescue (`muse_keyword.py`)** | Zero weight changes; forced-align `"muse"` on baseline logits (`cutoff = -13.5`) over short `m[euysw]*` words | Recovered **`69/104`** positives (`5/6` human Muse), **`0/1,463`** false actions | `0` raw transcripts modified | **Crucial insight:** The frozen 4-bit Citrinet encoder *already* preserved `"muse"` acoustic information; only the final output projection misranked it. |

### 7.3 How Output-Projection Replay Training Works

To fix `"ask muse"` without touching the 4-bit quantized encoder or destabilizing general speech:

1. **Feature extraction via bit-exact firmware engine:** Ran every clip once through the firmware's C runtime (`host.dll` `mmrt_trace`) to cache exact quantized encoder representations (`640`-dim frames).
2. **INT8 output-projection-only updates:** Trained only selected or full rows of the final `640 -> 257` INT8 output linear layer using integer-aware rounding, strict per-row weight delta bounds, and **frozen-teacher replay** (`model-v1` teacher logits/argmax) across **662 control clips**.
3. **Exact binary drop-in packaging:** Exported `.mmrt` images remain exactly **5,991,488 bytes** with every header and encoder byte bit-identical to `model-v1`, verified `24/24` identical between training decode and `host.dll` C runtime decode.

**Intermediate F5-TTS Muse Clone Check (`muse-word-v2`):**
- Conditioned F5-TTS on 4 real Minh XIAO Muse clips (`7.75 s`, DC-removed, 150 ms gaps, RMS-normalized, resampled `16 -> 24 kHz`) to create 48 clone clips (24 train / 24 test). Minh's qualitative check noted: *"mine a bit more mumbling but that works"*, so clone scores served only as development signals, never as human accuracy proof.
- Updating only the 3 subword rows (`m`, `##us`, `##e`) across 758 clips (96 Muse positives + 662 controls) yielded `muse-word-v2` (`d80517fd...`): held-out clone recognition jumped `0/12 -> 9/12` (6 `"muse"`, 3 `"mus"`, `0/12` false), while older human WER remained unchanged (`10.85% -> 11.00%`, 73 vs 74 errors across 673 words).

### 7.4 Overnight 3-Stage Sweep Results (2026-12-10)

All candidates were evaluated against an untouched **50-clip Night Test Split** (Minh's real voice recorded on the XIAO PDM mic: 20 Ask Muse requests + 30 negatives including 5 deliberate near-misses: `"ask my mom"`, `"ask amy"`, `"ask the news"`, `"the museum"`, `"ask the music teacher"`), never used for training or checkpoint selection.

| Model | Night Test: Ask Muse Routed | Night Test: Exact Payloads | Night Test: Overall WER | Night Test: Wh Words | Night Test: Exact Sentences | Corpus WER (1,567) | Unseen Corpus WER (833) | Real-Human WER | Replay Holdout (163) | False Actions (All Sets) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Original (`model-v1`) | 0/20 | 0/20 | 65.6% (193/294) | 14/31 | 1/50 | 12.39% | 12.59% | 12.91% | 9.39% | 0 |
| `muse-word-v2` (3 rows) | 5/20 | 0/20 | 64.3% (189/294) | 14/31 | 1/50 | 12.07% | 12.59% | 12.77% | 9.23% | 0 |
| Stage 1 (`s1D`, 7 rows, step 450) | 9/20 | 0/20 | 60.2% (177/294) | 14/31 | 1/50 | 11.60% | 12.37% | 12.48% | 9.23% | 0 |
| **Stage 2 (`s2F`, all 257 rows, step 5000, shipped)** | **14/20** | 0/20 | **49.0% (144/294)** | **18/31** | **3/50** | **9.29%** | **11.03%** | **9.76%** | **8.89%** | **0** |
| Stage 3 (`s3E`, all rows + 152 F5 wh clips, step 1600) | 13/20 | 0/20 | 48.3% (142/294) | 19/31 | 3/50 | 9.55% | 11.24% | 9.47% | 8.89% | 0 |

**Why Stage 2 (`models/ask-muse-stage2/ask_muse_stage2_int4.mmrt`, SHA-256 `6e8aad26b1e11ef2bbef2c3d816a83b192de413a78e64f2cfadedb4236c13b97`) was selected:**
- **Stage 1 stopped early:** Extending Stage 1 (`as`, `##k`, `m`, `##us`, `##e`, `##se`, `##ic`) past step 450 pushed `"ask"` / `"as"` weights too aggressively, causing `"ask musicians to play"` to decode as `"ask mus ..."` and falsely trigger the router.
- **Stage 2 delivered broad wins without regressions:** Opening all 257 output projection rows with a per-row delta bound of 10 and strong teacher replay lifted night-test routing from **0/20 to 14/20**, cut night-test WER by **16.6 percentage points** (`65.6% -> 49.0%`), improved wh-word recognition (`14/31 -> 18/31`), and *simultaneously improved* broad speech across all 1,567 corpus clips (`12.39% -> 9.29%`), 833 completely unseen corpus clips (`12.59% -> 11.03%`), and real human speech (`12.91% -> 9.76%`), with **0 false actions**.
- **Stage 3 rejected by pre-declared gate:** A pre-declared selection rule required Stage 3 to achieve `routed >= stage2 AND WER <= stage2 AND wh >= stage2 + 1`. Although Stage 3 gained 1 wh-word (`19/31`) and trimmed 2 word errors (`48.3%`), it dropped 1 Ask Muse route (`13/20`) and surrendered `+0.26` points of Stage 2's corpus gain.

**What did NOT work (negative results documented):**
- Training only wh-word output rows (`what`, `when`, `wh`, `##ere`, `who`, `which`, `were`) yielded no measurable wh-word improvement across any sweep variant; wh errors arise from whole-frame acoustic scoring rather than isolated output row biases.
- On the night test, **0/20** routed Ask Muse clips had a 100% typo-free payload after `"ask muse"` (typically one or two minor errors such as `"what tim do is the store close"`), which the remote LLM handles in practice.
- Near-miss watch item: Stage 2 and Stage 3 decoded `"ask the news about today"` as `"ask the muse ..."` (rejected safely by the router because `"the"` intervenes, logged as drift to monitor).

### 7.5 Selected Before / After Selection-Set Examples (`EXAMPLES.md`)

| Spoken Prompt | Original (`model-v1`) | `muse-word-v2` | **Stage 2 (Shipped)** |
|---|---|---|---|
| `ask muse how far is the library` | `ask me how far is the library` | `ask muse how far is the library` | `ask muse how far is the library` |
| `ask muse where is the library` | `ask mw wh the libry` | `ask muse wh the libry` | `ask muse where is the library` |
| `ask muse set a timer for five minutes` | `ask use set a timer for five minutes` | `ask use set a timer for five minutes` | `ask muse set a timer for five minutes` |
| `ask muse when is breakfast` | `ask uwe one breakf` | `ask muse onee breakfus` | `ask muse when is breckfuse` |
| `ask muse tell me a story` | `ask u tim me storery` | `ask muse tim me storery` | `ask muse tell me story` |
| `tell muse where is the library` | `te mees where eas the libry` | `te mes where eas the libre` | `tell muse where is the library` |
| `ask musicians to play` *(negative)* | `as miss to blay` | `as mus to blay` | `ask mussi to blay` *(0 false route)* |

---

## 8. Paired Board-Mic Acoustics, Live Command Stress Test & Parser Fixes

### 8.1 Simultaneous Board PDM Mic vs Laptop Mic Comparison (`N=38` Paired Takes)

Recording simultaneous audio from the XIAO PDM mic and a laptop mic (`paired-recorder`) quantified why quiet/whispered speech struggled and proved domain adaptation mattered more than raw gain:

| Microphone | Raw Peak Amplitude (Normalized) | Stage 2 WER (`N=38`, 242 words) |
|---|---|---|
| **XIAO Sense PDM Mic (onboard)** | **0.022 to 0.051 (mean 0.033)** | **45.9% (111 / 242 errors)** |
| Laptop Condenser Mic (simultaneous) | 0.384 to 1.000 | 52.5% (127 / 242 errors) |

Despite roughly 24x lower raw peak amplitude on average (14.7x to 37.0x across the 38 takes) on the unamplified PDM capsule, Stage 2 outperformed the laptop mic on the board mic by 6.6 WER points because its training set matched XIAO PDM spectral characteristics. During live paired capture, concurrent background TLS task sync also triggered `SSL - Memory allocation failed` mid-recording over serial, confirming internal SRAM contention when TLS and audio decoding overlap.

### 8.2 Word-Level Reliability Profile (`88` Real XIAO Takes)

Combining the 38 paired takes and 50 night-test takes exposed clear lexical reliability tiers on the board mic with Stage 2:
- **Reliable (>= 85%):** `add`, `task`, `set`, `timer`, `for`, `minutes`, `to`, `ask` (30/35), `you`
- **Moderate (50% to 85%):** `muse` (24/33), `what` (9/13), `is`, `the`, `my`, `how`, `why`, `which`, `tell`, `today`, `tonight`
- **Weak (< 50%):** `when` (3/7), `where` (3/8), `who` (2/6), `i`, `on`, `open`, `did`, `turn`, `in`

### 8.3 Live 20-Command Test & Parser Hardening (`src/voice_commands.h`)

A structured 20-command live XIAO mic test on pre-fix firmware scored **9/20 exact actions** (**12/20** counting 3/3 `"ask muse"` requests that routed cleanly to Muse with minor payload typos):

- `check / complete / delete / resume / cancel`: **5/5**
- `timer two minutes / set timer for five minutes`: **2/2**
- `ask muse ...` routing: **3/3 routed** (minor word typos like `"watrher"`, `"how f is"`, `"remind mely"`)
- `add task`: **2/4** (`"buy milk"` -> `"by musk"`, `"book a dentist appointment"` -> `"the dentist appointm"`)
- `uncheck / pause`: **0/2**, caused by leading breath/hesitation artifacts (`"u uncheck task three"`, `"is pause timer one"`)
- `set timer for ten minutes`: **0/1**, caused by the natural article `"a"` (`"set a timer for ten minutes"`)

**Parser Fix Implemented (`src/voice_commands.h`, unit-tested in `tests/test_sync.cpp`):**
1. Allow `handleVoice()` to skip up to **two leading non-verb tokens** when followed by a recognized command verb (`add`, `check`, `complete`, `finish`, `done`, `mark`, `uncheck`, `reopen`, `undo`, `delete`, `remove`, `set`, `start`, `timer`, `pause`, `resume`, `cancel`), turning `"u uncheck task ninety three"` and `"uh um resume timer two"` into valid commands while still rejecting `"one two three pause timer one"`.
2. Accept optional `"a "` or `"the "` after `"set"` / `"start"` before `"timer "` (`"set a timer for ten minutes"`, `"start the timer for thirty seconds"`).

---

## 9. Verification Matrix & Current Known Limits

| Area | Verification Method | Verified Outcome |
|---|---|---|
| **Offline storage, sync & voice parser** | `tests/test_sync.cpp` (host g++) | **Pass:** NVS persistence & rollback on flash error, offline queue, 128-bit `clientRequestId` recovery after lost `POST`, concurrent edit protection, snapshot validation, backend deletions, spoken numbers 0 to 99, timer verbs, leading stray-word skip (`<= 2` words), `"set a timer"` / `"start the timer"`. |
| **Speech engine guards & review UI** | `tests/test_speech.cpp` (host g++) | **Pass:** Mic/PSRAM guards, 5 s test capture, busy/wake arbitration, invalid `.mmrt` rejection, empty clip handling, 14/18-column transcript pagination, Muse reply sanitization. |
| **Wake-word capture & continuous decode** | `tests/test_wake.cpp` (host g++) | **Pass:** Ring-buffer capture across >8 s multi-segment utterances, pause/resume handling, adaptive `wakeThresholdBefore`, stalled-loop overflow guard, silent session rejection. |
| **Muse BLE codec, queue & stream parser** | `tests/test_muse_chat.cpp` (host g++) | **Pass:** `"ask muse"` / `"ask mus"` / `"send this to muse"` routing with near-miss rejection, 8-entry pending RAM queue, chunked registration/NDJSON `ReplyReader` framing, foreign-session isolation. |
| **Offline Ask Muse evaluation & recovery** | `tests/test_muse_evaluation.py` & `tests/test_muse_keyword.py` | **Pass:** All 8 Python unit tests covering prefix/payload matching, negative near-misses, CSV validation, and CTC boundary keyword gating. |
| **ESP32-S3 firmware build (`epaper154_stt`)** | PlatformIO (`pio run -e epaper154_stt`) | **Pass:** Compiled `firmware.bin` cleanly (`88,644 / 327,680 B` static RAM, `27.1%`; `1,289,653 / 1,572,864 B` flash, `82.0%` of `1.5 MiB` `factory` partition). |
| **Export binary & runtime parity** | `host.dll` vs training decode | **Pass:** `24/24` identical decodes per stage; exact `5,991,488`-byte drop-in layout preserved. |
| **Physical bench bring-up** | XIAO ESP32-S3 Sense + Waveshare 1.54" V2 | **Verified:** `3.3 V` display bring-up, hybrid full/partial refresh clearing ghosting, onboard PDM mic capture, Wi-Fi NTP/HTTP Date clock & MockAPI HTTPS sync, live 4/6 wake tone test, live 20-command test. |

**Measured Limits & Unlogged Bench Telemetry:**
- **Raw PDM sensitivity:** XIAO onboard mic raw peak averages `0.033` (`0.022` to `0.051`), so whispering or distant speech degrades rapidly compared to normal close-range voice (~30 cm).
- **Noisy-environment robustness:** Models were evaluated on clean/quiet room takes and artificial damage augmentations; live noisy-room accuracy is not yet measured.
- **Ask Muse payload precision:** Stage 2 routes `14/20` night-test requests with `0` false actions, yet `0/20` post-prefix payloads are 100% typo-free on spontaneous speech.
- **Task voice commands require numeric backend IDs:** `"complete task 93"` works; task-name matching is not implemented.
- **Power & battery telemetry:** `batteryPercent` remains `-1` (no fuel gauge hardware). Active, idle, and deep-sleep mA measurements on the 3.7 V LiPo rail have not been logged on a bench power meter.
- **Combined `epaper154_stt_muse` hardware endurance:** Compiles and passes all host codec/chat unit tests (`test_muse_chat.cpp`), while full live iPhone pairing, real Muse reply round-trips, and concurrent NimBLE + BabyTalk internal SRAM headroom still require physical hardware verification.
