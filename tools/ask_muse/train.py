"""Fit the released model's integer CTC projection from labeled mono 16 kHz WAVs."""
import argparse
import csv
import ctypes
import hashlib
import random
import re
import struct
import wave
from pathlib import Path

import numpy as np
import torch
import torch.nn.functional as F

parser = argparse.ArgumentParser(description=__doc__)
for name in ("base", "clips", "output", "logit-library", "decoder-library"):
    parser.add_argument("--" + name, required=True, type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
base = args.base.read_bytes()
assert hashlib.sha256(base).hexdigest() == "87afbdff99d9567434a993c93c465d58c267a49fcd7508085b4333dae7152b77"
torch.set_num_threads(2)
header = struct.unpack_from('<16I', base)
op = struct.unpack_from('<4B5bB2x4H2I',base,header[7]+28*(header[3]-1))
assert op[:6] == (2,0,1,1,0,9) and op[8:14] == (-2,0,368,65535,369,0)
wo, bo = header[8]+op[-2], header[8]+op[-1]
packed = np.frombuffer(base, np.int8, 272*640, wo).reshape(17,640,16)
original = torch.tensor(packed.transpose(0,2,1).reshape(272,640).copy()).float()
bias = torch.tensor(np.frombuffer(base,'<i4',272,bo).copy()).float()
vocab = re.findall('"([^"]*)"',(root/'lib/BabyTalk/src/citrinet_tables.h').read_text().split('VOCAB[256] = {')[1].split('};')[0])
indices = {s:i for i,s in enumerate(vocab)}
def tokens(text):
    ids = []
    for part in re.findall("[a-z]+|'",text):
        i=0
        while i<len(part):
            for j in range(len(part),i,-1):
                symbol=('##' if i else '')+part[i:j]
                if symbol in indices:
                    ids.append(indices[symbol]); i=j; break
            else: raise ValueError(part)
    return ids
lib=ctypes.CDLL(str(args.logit_library.resolve()))
extract=lib.extract_logits
extract.argtypes=[ctypes.c_void_p,ctypes.c_size_t,ctypes.c_void_p,ctypes.c_int,ctypes.c_void_p,ctypes.c_size_t,ctypes.POINTER(ctypes.c_int)]
callback_type=ctypes.CFUNCTYPE(None,ctypes.c_int,ctypes.c_void_p,ctypes.POINTER(ctypes.c_int8),ctypes.c_int,ctypes.c_int)
trace=ctypes.c_void_p.in_dll(lib,'mmrt_trace')
def acoustic(image,pcm,collect=False):
    captured=[]
    @callback_type
    def capture(idx,op_ptr,data,frames,channels):
        if idx==header[3]-2:
            captured.append(np.ctypeslib.as_array(data,shape=(frames,channels)).copy())
    trace.value=ctypes.cast(capture,ctypes.c_void_p).value if collect else None
    arr=np.empty((len(pcm)//160+2,257),np.int16)
    exp=ctypes.c_int()
    try:
        count=extract(image,len(image),pcm.ctypes.data,len(pcm),arr.ctypes.data,arr.size,ctypes.byref(exp))
    finally: trace.value=None
    assert count>0 and exp.value==-2
    return torch.from_numpy(arr[:count].copy()), torch.from_numpy(captured[0]).float() if collect else None


def load_pcm(path):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) == (16000, 1, 2)
        return np.frombuffer(wav.readframes(wav.getnframes()), dtype="<i2").copy()


with (args.clips / "manifest.csv").open(encoding="utf-8-sig") as manifest:
    rows = list(csv.DictReader(manifest))
if not any(row["split"] == "train" for row in rows):
    parser.error("The manifest must include at least one labeled training clip.")
if any(row["split"] not in ("train", "test") for row in rows):
    parser.error("Use train or test for every row of manifest.csv.")
print(f"Extracting encoder features from {sum(r['split'] == 'train' for r in rows)} training clips.", flush=True)
train = []
for row in rows:
    if row["split"] != "train":
        continue
    raw, x = acoustic(base, load_pcm(args.clips / row["file"]), True)
    reference = torch.tensor(tokens(row["reference"].lower()), dtype=torch.long)
    if not len(reference) or len(reference) + (reference[1:] == reference[:-1]).sum() > len(x):
        parser.error(f"Check the label and recording length for {row['file']}.")
    original_logits = ((x @ original[:257].T + bias[:257]) / 512 + 0.5).floor().clamp(-128, 127)
    assert torch.equal(raw, original_logits)
    train.append((x, reference))
    if row["reference"] == "ask muse":
        # End-of-utterance padding changes encoder activations in real REC clips.
        pcm = load_pcm(args.clips / row["file"])
        for leading, trailing in [(0, 2400), (1600, 8000), (3200, 4000)]:
            _, padded_x = acoustic(base, np.pad(pcm, (leading, trailing)), True)
            train.append((padded_x, reference))

# Fit the projection under the same integer clipping and rounding used in flash.
# Restrict updates to the pieces of "ask muse" to retain the rest of the vocabulary.
mask = torch.zeros(257)
mask[tokens("ask muse")] = 1
delta = torch.nn.Parameter(torch.zeros_like(original[:257]))
optimizer = torch.optim.Adam([delta], lr=0.17)
rng = random.Random(731)
for epoch in range(30):
    rng.shuffle(train)
    for start in range(0, len(train), 8):
        batch = train[start:start+8]
        inputs = torch.nn.utils.rnn.pad_sequence([x for x, _ in batch], batch_first=True)
        weight = (original[:257] + delta * mask[:, None]).clamp(-128, 127)
        weight = weight + (weight.round() - weight).detach()
        scores = ((inputs @ weight.T + bias[:257]) / 512).clamp(-128, 127)
        scores = scores + ((scores + 0.5).floor() - scores).detach()
        loss = F.ctc_loss((scores * 0.25).log_softmax(-1).transpose(0, 1),
                          torch.cat([target for _, target in batch]),
                          [len(x) for x, _ in batch], [len(target) for _, target in batch],
                          blank=256)
        assert torch.isfinite(loss)
        optimizer.zero_grad()
        loss.backward()
        optimizer.step()
    if (epoch + 1) % 10 == 0:
        print(f"Completed epoch {epoch + 1}/30.", flush=True)

weights = original.clone()
weights[:257] = (original[:257] + delta.detach() * mask[:, None]).round().clamp(-128, 127)
image = bytearray(base)
image[wo:wo+272*640] = weights.to(torch.int8).numpy().reshape(17,16,640).transpose(0,2,1).tobytes()
args.output.mkdir(parents=True, exist_ok=True)
candidate_file = args.output / "ask_muse_int4.mmrt"
candidate_file.write_bytes(image)
candidate = candidate_file.read_bytes()
assert len(candidate) == len(base) and candidate != base

# Independently decode the exported bytes with the firmware's unmodified C decoder.
host = ctypes.CDLL(str(args.decoder_library.resolve()))
host.transcribe.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                            ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t]
def transcribe(weights, pcm):
    out = ctypes.create_string_buffer(1024)
    if host.transcribe(weights, len(weights), pcm.ctypes.data, len(pcm), out, len(out)) < 0:
        raise RuntimeError("Firmware decoder could not transcribe the evaluation clip.")
    return out.value.decode()

with (args.output / "evaluation.csv").open("w", newline="") as report:
    writer = csv.DictWriter(report, ["file", "reference", "released", "candidate"])
    writer.writeheader()
    for row in rows:
        if row["split"] == "train":
            continue
        pcm = load_pcm(args.clips / row["file"])
        writer.writerow(dict(file=row["file"], reference=row["reference"],
                             released=transcribe(base, pcm), candidate=transcribe(candidate, pcm)))
print(candidate_file, hashlib.sha256(candidate).hexdigest())
