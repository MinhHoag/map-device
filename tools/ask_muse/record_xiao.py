"""Record labeled 16 kHz speech directly from the Nachos XIAO over USB."""
import argparse
import base64
import binascii
import csv
import os
import re
import sys
import time
import uuid
import wave
from pathlib import Path

TRAIN = (
    "ask muse", "ask muse what time is it", "ask me what time it is",
    "ask muse where is my phone", "add task buy milk", "ask muse",
    "ask muse how cold is it", "play some music", "ask muse for a joke",
    "ask muse what color is the sky", "write this down", "ask muse",
)
TEST = ("ask muse", "ask muse when is lunch", "ask my sister",
        "ask muse where is the library", "open the museum", "ask muse what day is it")
COLUMNS = ("file", "reference", "speaker", "split", "prompt", "sample_rate", "samples")


def choose_port(ports):
    devices = [p.device for p in ports if p.vid in (0x303A, 0x2886)]
    if not devices:
        devices = [p.device for p in ports if p.device.startswith("/dev/cu.usbmodem")]
    if len(devices) == 1:
        return devices[0]
    names = ", ".join(p.device for p in ports) or "none"
    raise ValueError(f"Choose the XIAO with --port PORT. Detected ports: {names}")


def check_error(line):
    if line.startswith((b"REC_ERROR", b"[TEST] Busy", b"[TEST] Recording stops")):
        raise ValueError(line.decode(errors="replace"))


def record(port, ask):
    port.reset_input_buffer()
    port.write(b"\nrec start\n")
    try:
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            line = port.readline().strip()
            check_error(line)
            if line == b"REC_STARTED":
                break
        else:
            raise TimeoutError("No REC_STARTED from the board. Check the port and Nachos firmware.")
        ask("Recording now. Speak into the XIAO, then press Return to stop: ")
    finally:
        port.write(b"\nrec stop\n")

    # Nachos dumps little-endian mono PCM as Base64, interleaved with serial logs.
    deadline = time.monotonic() + 45
    samples = None
    audio = bytearray()
    while time.monotonic() < deadline:
        line = port.readline().strip()
        check_error(line)
        if line.startswith(b"AUDIO "):
            parts = line.split()
            if samples is not None or len(parts) != 4:
                raise ValueError("Invalid AUDIO header")
            samples, rate, maximum = map(int, parts[1:])
            if rate != 16000 or not 0 < samples <= maximum <= 128000:
                raise ValueError("Invalid board sample count or rate")
        elif line == b"AUDIO_END":
            if samples is None or len(audio) != samples * 2:
                raise ValueError("Incomplete clip. Please record it again.")
            if samples == maximum:
                raise ValueError("Recording reached the board's limit. Try a shorter take.")
            return bytes(audio)
        elif samples is not None and line:
            try:
                audio.extend(base64.b64decode(line, validate=True))
            except binascii.Error:
                continue
            if len(audio) > samples * 2:
                raise ValueError("Audio exceeded the declared size. Retry this take.")
    raise TimeoutError("Timed out waiting for AUDIO_END. Close other serial monitors.")


def session(port, speaker, folder, ask=input):
    clips = folder / speaker
    clips.mkdir(parents=True, exist_ok=True)
    manifest = folder / "manifest.csv"
    with manifest.open("a+", newline="", encoding="utf-8") as log:
        log.seek(0)
        reader = csv.DictReader(log)
        if reader.fieldnames is not None and tuple(reader.fieldnames) != COLUMNS:
            raise ValueError("Different manifest format. Choose a new folder with --out.")
        writer = csv.DictWriter(log, COLUMNS)
        if reader.fieldnames is None:
            writer.writeheader()
            log.flush()
        for split, prompts in (("train", TRAIN), ("test", TEST)):
            for prompt in prompts:
                while True:
                    print(f"\nSay: {prompt}")
                    if ask("Return to start, or q to finish: ").strip().lower() == "q":
                        return
                    try:
                        pcm = record(port, ask)
                    except (ValueError, TimeoutError) as err:
                        print(err)
                        continue
                    label = ask("Return if correct, type your exact words, or /retry: ").strip()
                    if label == "/retry":
                        continue
                    reference = (label or prompt).lower()
                    name = clips / (uuid.uuid4().hex + ".wav")
                    with wave.open(str(name), "wb") as audio:
                        audio.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
                        audio.writeframes(pcm)
                    writer.writerow(dict(file=name.relative_to(folder).as_posix(),
                                         reference=reference, speaker=speaker, split=split,
                                         prompt=prompt, sample_rate=16000, samples=len(pcm)//2))
                    log.flush()
                    print(f"Saved {name.name} ({len(pcm)/32000:.2f}s, {split})")
                    break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--speaker", required=True, help="speaker name or nickname")
    parser.add_argument("--port", help="USB serial port, detected automatically when possible")
    parser.add_argument("--out", type=Path, default=Path.home() / "Nachos-recordings")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,40}", args.speaker):
        parser.error("Use a nickname with 1-40 letters, digits, underscores or hyphens.")
    import serial
    from serial.tools import list_ports
    try:
        device = args.port or choose_port(list(list_ports.comports()))
        port = serial.Serial(port=None, baudrate=115200, timeout=.2, write_timeout=3)
        if os.name == "posix":
            port.exclusive = True
        port.dtr = port.rts = False
        port.port = device
        print(f"Board: {device}\nRecordings: {args.out.expanduser()}\nUse short takes (under 8 seconds).")
        with port:
            session(port, args.speaker, args.out.expanduser())
    except (OSError, ValueError) as err:
        sys.exit(f"{err}\nClose the PlatformIO serial monitor before recording.")
    except (KeyboardInterrupt, EOFError):
        print("\nFinished. Previously labeled takes are saved.")


if __name__ == "__main__":
    main()
