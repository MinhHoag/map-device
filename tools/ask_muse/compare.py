"""Decode held-out WAVs with two model images using the same host engine as training."""
import argparse
import csv
import ctypes
import sys
import wave
from pathlib import Path


class Decoder:
    def __init__(self, model, library):
        self.image = model.read_bytes()
        self.engine = ctypes.CDLL(str(library.resolve()))
        self.engine.transcribe.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                          ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t]

    def __call__(self, pcm):
        text = ctypes.create_string_buffer(1024)
        if self.engine.transcribe(self.image, len(self.image), pcm, len(pcm) // 2, text, len(text)) < 0:
            raise ValueError("Speech engine could not transcribe the clip")
        return text.value.decode("utf-8")


def compare(base, candidate, clips, library, output):
    with (clips / "manifest.csv").open(encoding="utf-8-sig", newline="") as source:
        reader = csv.DictReader(source)
        if not {"file", "reference"}.issubset(reader.fieldnames or []):
            raise ValueError("manifest.csv needs file and reference columns")
        rows = list(reader)
    if any("split" in row and row["split"] not in ("train", "test") for row in rows):
        raise ValueError("Use train or test for every split")
    rows = [row for row in rows if row.get("split", "test") == "test"]
    if not rows:
        raise ValueError("No held-out test clips in the manifest")
    decoders = [Decoder(base, library), Decoder(candidate, library)]
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w", newline="", encoding="utf-8") as destination:
        writer = csv.DictWriter(destination, ["file", "reference", "released", "candidate"])
        writer.writeheader()
        for row in rows:
            path = (clips / row["file"]).resolve()
            if not path.is_relative_to(clips.resolve()):
                raise ValueError("Clip path leaves the dataset directory")
            with wave.open(str(path), "rb") as audio:
                if (audio.getframerate(), audio.getnchannels(), audio.getsampwidth()) != (16000, 1, 2):
                    raise ValueError(f"Expected mono 16 kHz 16-bit PCM: {path}")
                samples = audio.getnframes()
                if not 0 < samples <= 128000:
                    raise ValueError(f"Use nonempty clips of at most eight seconds: {path}")
                pcm = audio.readframes(samples)
                if len(pcm) != samples * 2:
                    raise ValueError(f"Truncated WAV: {path}")
            decoded = [decode(pcm) for decode in decoders]
            writer.writerow(dict(file=row["file"], reference=row["reference"],
                                 released=decoded[0], candidate=decoded[1]))
            print(f"{row['file']}: {decoded[1]}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("base", "candidate", "clips", "library", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    if args.output.resolve() in (args.base.resolve(), args.candidate.resolve(),
                                 (args.clips / "manifest.csv").resolve()):
        parser.error("Choose an output CSV separate from the inputs")
    try:
        compare(args.base, args.candidate, args.clips, args.library, args.output)
    except (OSError, ValueError, KeyError, csv.Error, wave.Error) as exc:
        sys.exit(f"error: {exc}")


if __name__ == "__main__":
    main()
