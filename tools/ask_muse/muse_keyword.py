"""Muse-only keyword recovery on frozen baseline logits; raw transcription is unchanged."""
import ctypes
import hashlib
import re
from pathlib import Path

import numpy as np

from compare import Decoder
from evaluate import assumed_action


class Phrase(ctypes.Structure):
    _fields_ = [('n_seqs', ctypes.c_int), ('lengths', ctypes.c_uint8 * 512),
                ('pieces', (ctypes.c_uint16 * 40) * 512)]


def word_spans(logits, vocab):
    words, previous, glue = [], -1, False
    for frame, best in enumerate(logits.argmax(axis=1)):
        if best != previous and best != 256:
            token = vocab[best]
            if not token.startswith('['):
                continuation = token.startswith('##')
                piece = token[2:] if continuation else token
                if words and (continuation or glue or token == "'"):
                    words[-1]['text'] += piece
                    words[-1]['end'] = frame
                else:
                    words.append(dict(text=piece, start=frame, end=frame))
                glue = token == "'"
        elif best == previous and best != 256 and words and not vocab[best].startswith('['):
            words[-1]['end'] = frame
        previous = best
    return words


def recover_action(text, words, score, start, end, cutoff):
    direct = assumed_action(text)
    if direct is not None:
        return direct, None
    offset = 2 if [w['text'].casefold() for w in words[:2]] == ['hey', 'nachos'] else 0
    candidates = words[offset:]
    if not candidates or score < cutoff:
        return None, None
    overlaps = [max(0, min(w['end'], end) - max(w['start'], start) + 1) for w in candidates]
    index = max(range(len(candidates)), key=lambda i: overlaps[i])
    token = candidates[index]['text'].casefold()
    # shortcut: recover only short Muse-like errors; recalibrate on fresh negatives before broadening.
    if not overlaps[index] or not eligible_word(token):
        return None, None
    corrected = [w['text'] for w in words]
    corrected[offset + index] = 'muse'
    action = assumed_action(' '.join(corrected))
    return (action, candidates[index]['text']) if action else (None, None)


def eligible_word(token):
    return len(token) <= 4 and re.fullmatch(r'm[euysw]*', token.casefold()) is not None


class MuseDecoder(Decoder):
    def __init__(self, model, library, cutoff=-13.5):
        super().__init__(model, library)
        if hashlib.sha256(self.image).hexdigest() != '87afbdff99d9567434a993c93c465d58c267a49fcd7508085b4333dae7152b77':
            raise ValueError('Muse keyword calibration requires the original model-v1 weights')
        self.cutoff = cutoff
        self.last_action = None
        self.recovered_word = None
        self.last_score = None
        root = Path(__file__).resolve().parents[2]
        tables = (root / 'lib/BabyTalk/src/citrinet_tables.h').read_text()
        self.vocab = re.findall('"([^"]*)"', tables.split('VOCAB[256] = {')[1].split('};')[0])
        self.c_vocab = (ctypes.c_char_p * len(self.vocab))(*[s.encode() for s in self.vocab])
        self.engine.extract_logits.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                               ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t,
                                               ctypes.POINTER(ctypes.c_int)]
        self.engine.stt_ctc_greedy.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                                             ctypes.POINTER(ctypes.c_char_p), ctypes.c_void_p, ctypes.c_size_t]
        self.engine.kws_init.argtypes = [ctypes.POINTER(ctypes.c_char_p), ctypes.c_int]
        self.engine.kws_add_spelling.argtypes = [ctypes.POINTER(Phrase), ctypes.c_char_p, ctypes.c_int]
        self.engine.kws_score.argtypes = [ctypes.POINTER(Phrase), ctypes.c_void_p, ctypes.c_int,
                                         ctypes.c_int, ctypes.c_int, ctypes.POINTER(ctypes.c_int),
                                         ctypes.POINTER(ctypes.c_int)]
        self.engine.kws_score.restype = ctypes.c_float
        self.engine.kws_init(self.c_vocab, len(self.vocab))
        self.phrase = Phrase()
        if self.engine.kws_add_spelling(ctypes.byref(self.phrase), b'muse', 64) <= 0:
            raise ValueError('Muse could not be tokenized')

    def __call__(self, pcm):
        self.last_action = self.recovered_word = self.last_score = None
        samples = len(pcm) // 2
        logits = np.empty((samples // 160 + 2, 257), np.int16)
        exponent = ctypes.c_int()
        frames = self.engine.extract_logits(self.image, len(self.image), pcm, samples,
                                            logits.ctypes.data, logits.size, ctypes.byref(exponent))
        if frames <= 0:
            raise ValueError('Speech engine could not extract Muse features')
        wide = logits[:frames].copy()
        out = ctypes.create_string_buffer(1024)
        if self.engine.stt_ctc_greedy(wide.ctypes.data, frames, 256, self.c_vocab, out, len(out)) < 0:
            raise ValueError('Speech engine could not decode the clip')
        text = out.value.decode('utf-8')
        words = word_spans(wide, self.vocab)
        offset = 2 if [w['text'] for w in words[:2]] == ['hey', 'nachos'] else 0
        limit = frames
        begin = words[offset]['start'] if offset and len(words) > offset else 0
        raw = wide.astype(np.int8)
        window = raw[begin:limit].copy()
        start, end = ctypes.c_int(), ctypes.c_int()
        self.last_score = self.engine.kws_score(ctypes.byref(self.phrase), window.ctypes.data, len(window),
                                                257, exponent.value, ctypes.byref(start), ctypes.byref(end))
        self.last_action, self.recovered_word = recover_action(
            text, words, self.last_score, begin + start.value, begin + end.value, self.cutoff)
        return text
