# Record and fine-tune “ask Muse” on a Mac

The XIAO records the audio. The Mac labels the clips and trains a new BabyTalk model that fits the existing Nachos speech partition. Start in the root of this Git checkout, with Python 3.11 installed. For a separate checkout, run:

```sh
git clone https://github.com/MinhHoag/map-device.git map-device-training
cd map-device-training
python3.11 -m venv .pio/training-venv
source .pio/training-venv/bin/activate
python -m pip install pyserial
```

## Record from the XIAO

Plug in the Nachos XIAO over USB and close the PlatformIO serial monitor. The firmware must support `rec start` and `rec stop`. Recording works offline.

```sh
python tools/ask_muse/record_xiao.py --speaker anh
```

Press Return, wait for **Recording now**, speak into the board, and press Return to stop. Keep each take under eight seconds. Press Return again to accept the displayed label, type what you actually said to correct it, or enter `/retry`. Use `q` between takes to finish early. Complete the session for all 12 training and 6 test takes. Each teammate can use a different speaker name.

The 16 kHz mono WAVs go under `~/Nachos-recordings/<speaker>/`. The shared `manifest.csv` records relative paths, speaker IDs, spoken words and train/test assignments. A new run appends takes. To select the board manually, use `python -m serial.tools.list_ports`, then pass its path with `--port`.

## Train and evaluate

Activate the same virtual environment. Run these commands from the repository root. The compiler comes with the Xcode Command Line Tools (`xcode-select --install`). The base weights are the project's [model-v1 release](https://github.com/MinhHoag/map-device/releases/tag/model-v1).

```sh
python -m pip install numpy torch
mkdir -p .pio/phrase-training
curl -fL https://github.com/MinhHoag/map-device/releases/download/model-v1/smartnote_stt_int4.mmrt -o .pio/phrase-training/model-v1.mmrt
cc -O3 -dynamiclib -Ilib/BabyTalk/src tools/ask_muse/host.c \
  lib/BabyTalk/src/stt_core.c lib/BabyTalk/src/mmrt.c lib/BabyTalk/src/mmrt_ref.c \
  tools/ask_muse/vendor/mmrt_port.c -o .pio/phrase-training/host.dylib
python tools/ask_muse/train.py --base .pio/phrase-training/model-v1.mmrt \
  --clips ~/Nachos-recordings --output .pio/phrase-training/human \
  --logit-library .pio/phrase-training/host.dylib --decoder-library .pio/phrase-training/host.dylib
```

The trainer checks the base model's SHA-256, freezes the acoustic encoder, and fine-tunes the output weights for the word pieces in “ask muse.” It saves `ask_muse_int4.mmrt` and an `evaluation.csv` containing the original and new transcripts for each test clip. Inspect the trigger words, the rest of the sentence, and any accidental triggers on similar phrases. Reserve fresh recordings for the final board test.

The host kernel in `vendor/mmrt_port.c` comes from the same [BabyTalk revision](https://github.com/tlack/babytalk/blob/25c9a73b1d54a48b649b781572ac37fdad761d80/mmrt/mmrt_port.c) as the firmware. Its [MIT license](../../lib/BabyTalk/LICENSE) is included. Model attribution and license terms are in the [base model card](../../MODEL_CARD.md).

## Use or reproduce the synthetic fine-tune

The [ask-muse-synthetic-v1 prerelease](https://github.com/MinhHoag/map-device/releases/tag/ask-muse-synthetic-v1) includes the trained weights and per-clip reports in `Nachos-Ask-Muse-Model.zip`. The separate `ask-muse-synthetic-clips.zip` contains generated WAVs and manifests. To train on the same clips on a Mac, use the setup above, then run:

```sh
curl -fL https://github.com/MinhHoag/map-device/releases/download/ask-muse-synthetic-v1/ask-muse-synthetic-clips.zip -o .pio/phrase-training/synthetic.zip
unzip -o .pio/phrase-training/synthetic.zip -d .pio/phrase-training
python tools/ask_muse/train.py --base .pio/phrase-training/model-v1.mmrt \
  --clips .pio/phrase-training/synthetic/development --output .pio/phrase-training/synthetic-model \
  --logit-library .pio/phrase-training/host.dylib --decoder-library .pio/phrase-training/host.dylib
```

The published model used 90 synthetic Microsoft David clips, plus nine padded examples of the short phrase. Microsoft Zira supplied the development set. The independent Microsoft Mark test improved from 0/9 to 6/9 exact “ask muse” prefixes, with 0/9 false triggers. The standalone phrase on Mark still failed. On 14 earlier general speech clips, word errors went from 35 to 37 per 48 reference words. The candidate still needs a human XIAO microphone test. On Windows, `make_clips.ps1 -OutputDirectory DIR` regenerates the development fixtures and `make_blind_test.ps1 -OutputDirectory DIR` generates the Mark set using the named installed voices.

## Try the model on a board

On a configured 8 MiB XIAO ESP32-S3 Sense using this project's [partition table](../../partitions.csv), the speech weights start at `0x190000`. Close the serial monitor and use the port printed by `python -m serial.tools.list_ports`. To install your human-trained candidate:

```sh
python -m pip install esptool==4.5.1
python -m esptool --chip esp32s3 --port /dev/cu.usbmodemXXXX write_flash 0x190000 .pio/phrase-training/human/ask_muse_int4.mmrt
```

Use the same command with the extracted prerelease model to try the synthetic fine-tune, or with `.pio/phrase-training/model-v1.mmrt` to restore the release weights. Try several newly spoken requests and compare the board's `[STT] Heard:` output with your words.
