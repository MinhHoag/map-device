# MAP

Pocket task companion for the Seeed XIAO ESP32-S3 Sense, with a Waveshare 1.54-inch V2 e-paper display. This standalone firmware connects directly to a compatible MockAPI backend over Wi-Fi. It does not require Muse or the Muse SDK.

## Setup

Install PlatformIO, then copy `src/secrets.example.h` to `src/secrets.h` and fill in your 2.4 GHz Wi-Fi name, password, and backend user URL. Only the example file belongs in Git. Never commit the filled-in file or firmware binaries containing credentials.

```powershell
Copy-Item src/secrets.example.h src/secrets.h
pio run -e epaper154_stt
pio run -e epaper154_stt -t upload --upload-port COM3
pio device monitor --port COM3 --baud 115200
```

Replace COM3 with your board port. Close the serial monitor before flashing. Pin assignments and wiring flags are in `src/config.h`. `epaper154` omits speech recognition; `headless_stt` omits the display; `headless` is the default diagnostic environment.

## Muse with the e-ink and local speech build

Select **epaper154_stt_muse** in PlatformIO to build the 1.54-inch display, “Hey Nachos,” BabyTalk transcription and the Muse Bluetooth link in one application. It uses the same model and NVS partitions as `epaper154_stt`.

1. Keep the [Muse gadget SDK checkout](https://github.com/MinhHoag/muse-ai-pal-gadget/tree/249ec824ff779e087b33457ea34c0cd561b564dd) beside this repository, or set `MUSE_GADGET_SDK` to its root. The build uses its portable Link setup, token proof, sealed device session, and service message codec.
2. For pairing, put your own [Muse SDK token](https://gadgets.muse.ai/settings/sdk-tokens) in the SDK checkout's ignored `.sdk-token` file and rebuild. A token-free build is available for development. The token-bearing binary is private. The iPhone provisions separate device credentials during setup.
3. Build with `pio run -e epaper154_stt_muse`. On a board already using the verified speech layout and weights, use **epaper154_stt_muse → Upload** to install. Open gadget setup in Muse on the iPhone, select `MuseGadget-Nachos-XXXXXX`, then tap and release **ACTION** when the e-ink shows **Tap ACTION to pair.**
4. With Muse connected, say **“Hey Nachos, ask Muse what time the library closes”** or hold REC and say **“send this to Muse, what time does the library close?”** The ESP32 transcribes locally and sends the request text over the paired session. After **Waiting for Muse**, the first completed assistant answer for that question opens on the e-paper under **Muse reply**. ACTION advances to the next page and closes the last page. MENU dismisses the answer. If other answers arrived while you were reading, they open in order. **Check reply in Muse** means the board could not retrieve a matching answer. **Delivery unknown** means the connection or acknowledgment was lost after transmission.

If the phone is unavailable or another chat request is busy, the board shows **Queued for Muse** and holds up to eight Muse requests in RAM. Keep the board powered. Opening the paired Muse app lets it send the waiting requests in capture order, one at a time. A partially transmitted request stays in the queue. If the entire request went out and the acknowledgment was lost, check the app before repeating it. A full queue reports **Muse queue full** and preserves the earlier entries.

Serial `muse` prints status. Serial `muse <message>` exercises the chat request without the microphone. The combined target has passed a build and host tests. Pairing, a real reply and runtime memory use alongside inference still need a hardware check.

### Add a Google Task through Muse

In `epaper154_stt_muse`, say **"Hey Nachos, add task buy milk for tomorrow"** or hold REC and say **"add task buy milk for tomorrow."** To bypass the mic, enter `voice add task buy milk for tomorrow` over serial. Each command creates a separate task. The shorter command `add buy milk` uses the existing local task and MockAPI workflow.

The board saves the task in flash and shows **Queued for Muse**. When the paired Muse app responds, the board sends saved tasks over Bluetooth in capture order. The queue survives a restart. Muse needs permission to create and read Google Tasks in your account. Look for the item in Google Tasks or enable the Tasks calendar in Google Calendar.

**Muse confirmed** means Muse returned a Google task ID and the matching request key after being asked to check the title and date. **Check Muse** means the outcome is uncertain or needs your attention in the app. The board avoids resending a task that might already have been created. Checking or deleting a task on the board only changes the local copy.

## Speech model

The speech build requires the BabyTalk 4-bit `.mmrt` model. Download `smartnote_stt_int4.mmrt`, `MODEL_CARD.md`, and `SHA256SUMS.txt` from the [model-v1 release](https://github.com/MinhHoag/map-device/releases/tag/model-v1). Weights are release assets rather than Git source files. Read [model attribution and flashing details](MODEL_CARD.md). The current layout reserves 6 MiB at `0x190000` for the model, 1.5 MiB for the application, and the remaining storage for NVS. The tested model is 5,991,488 bytes and the board needs 8 MiB flash and 8 MiB PSRAM. See `lib/BabyTalk/SOURCE.md` for provenance and its included MIT license.

Check SHA-256 with `Get-FileHash .\smartnote_stt_int4.mmrt -Algorithm SHA256` and compare it with SHA256SUMS.txt. After verifying your model and this partition layout, install esptool (`python -m pip install esptool`) and flash the model once:

```powershell
python -m esptool --chip esp32s3 --port COM3 write-flash 0x190000 path/to/model.mmrt
```

Normal PlatformIO application uploads preserve that model partition. Do not erase flash or upload a full-flash image when retaining an existing model. A build alone does not install model weights.

## Controls and voice

With the standalone speech build, say “Hey Nachos, add task buy milk” in one utterance. An accepted wake trigger or REC press plays one short piezo tone when sound is enabled. Keep speaking through the mic screen refresh. Hands-free capture gives you four seconds to start and finishes after two seconds below the speech threshold, measured against the room level before the wake phrase. You can keep talking past eight seconds. The firmware transcribes successive clips locally while the mic keeps recording. It prefers short gaps between words when choosing where to split. Serial `[STT] Segment` prints each decoded piece. The e-paper shows the joined result and the command runs once when the utterance ends.

The wake detector checks a 1.5-second window every 750 ms. Serial `status` reports whether the detector is enabled and how many windows it has checked. If decoding falls behind the microphone history or the device runs out of memory, the review shows a capture failure and discards the incomplete command.

After capture, the e-paper shows **Transcribing...**, then **I heard** with the raw decoder text. ACTION advances longer results and closes the last page. MENU dismisses the result immediately. A saved wake-triggered task is selected in Tasks underneath the review. Empty and failed results show a retry hint. The latest transcript is held in RAM. Serial `[STT] Heard` lets you compare the display with the decoder output.

Hold REC to record up to 8 seconds; release to transcribe locally and execute a command. Wait for the result before recording again. Task cards show backend IDs, for example `#93 Buy milk`. New offline tasks show `[sync]` until assigned a backend ID.

- `add task buy milk`
- `complete task 93` or `check task ninety three`
- `uncheck task 93` or `reopen task 93`
- `delete task 93`
- `set timer for five minutes`
- `pause timer one`, `resume timer one`, `cancel timer one`

Task voice commands use backend IDs. Timer commands use timer IDs. Unknown IDs and unsupported commands leave tasks unchanged. Name matching is not implemented. Recognition accuracy depends on the onboard speech model.

MENU cycles pages; hold MENU to return Home. ACTION moves through tasks, and holding ACTION toggles the selected task. Timer actions depend on selection. Serial `help` lists diagnostics. Serial `voice complete task 93` exercises command handling without recording; `test` is a five-second recognition diagnostic that never executes an action. Direct serial `check`, `uncheck`, and `delete` use internal local IDs shown by the serial `tasks` command.

## Backend and clock

Set `MAP_BACKEND_URL` to your user endpoint. GET on that endpoint must return an object containing a `tasks` array. The child `/tasks` endpoint supports GET/POST, and `/tasks/<id>` supports PUT/DELETE. Required task fields are numeric-string `id`, `text`, and boolean `checked`. Creates also use `userId`, `pushed`, `createdAt`, and `clientRequestId`. The current schema uses user ID 9 for new tasks; adjust this to your backend account if needed.

Offline edits persist in NVS. Sync fetches periodically and after failed writes. Backend deletions remove cached tasks with known backend IDs; new unsynced tasks remain queued. Concurrent local edits are protected from stale responses.

Clock setup is automatic: NTP first, then an HTTP Date bootstrap if necessary. API HTTPS certificate validation remains enabled. The bootstrap, like default NTP, is unauthenticated. Serial `wifi` reports connection/clock state; `sync` requests synchronization. Manual `clock <Unix seconds>` remains available. The bundled CA roots target the compatible MockAPI backend; another provider may require different roots and schema changes.

## Display

The 1.54-inch display uses a 90° clockwise rotation. Five centered bars animate during REC and hands-free capture. Page changes, including REC entry and exit, use full refreshes. Within a page, changed regions use partial refreshes, followed by a full clear after eight partial updates. Wake, inversion, and initial display also require a full refresh. Completion-based cooldown is 700 ms; countdown-only updates are limited to once a second. Partial updates can leave ghosting, and physical screen appearance still needs evaluation.

Send `invert` in the terminal to swap black and white; the preference survives restart. `displaytest` runs a full black/white diagnostic.

## Verification

```powershell
python tests/run_host_tests.py --cjson-dir PATH_TO_CJSON_SOURCE
```

Requires g++ and upstream cJSON source. Tests cover offline persistence, storage failure, synchronization/retry recovery, concurrent edits, backend deletions, command routing and backend-ID lookup, spoken numbers, timers, clock parsing, and speech-engine guards. Hardware checks have verified model partition/microphone readiness and automatic clock/backend synchronization. End-to-end speech accuracy and visual refresh quality require physical checks.

Voice dataset collection and training tools live in the separate private [map-voice-training](https://github.com/MinhHoag/map-voice-training) repository. It requires explicit access from the owner. The public model release contains no raw recordings or trainable checkpoints.
