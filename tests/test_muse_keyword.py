"""The recovery gate must not silently rewrite unrelated words."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/ask_muse'))
from muse_keyword import recover_action, word_spans
import numpy as np


def spans(*texts):
    return [dict(text=text, start=i * 5, end=i * 5 + 3) for i, text in enumerate(texts)]


class KeywordTests(unittest.TestCase):
    def test_rescue_is_separate_from_raw_transcript(self):
        action, recovered = recover_action('as ask mes what time is it', spans('as', 'ask', 'mes', 'what', 'time', 'is', 'it'),
                                           -8, 10, 13, -13.5)
        self.assertEqual(action, ('ask_muse', 'what time is it'))
        self.assertEqual(recovered, 'mes')

    def test_keyword_must_overlap_an_eligible_word(self):
        for texts, score, start, end in ((('ask', 'me', 'what'), -20, 5, 8),
                                        (('play', 'some', 'music'), 0, 10, 13),
                                        (('visit', 'the', 'musum'), 0, 10, 13),
                                        (('ask', 'musicians', 'to'), 0, 5, 8),
                                        (('a', 'b', 'c', 'mes'), 0, 15, 18),
                                        (('pause', 'timer', 'one'), 0, 0, 3),
                                        (('mk', 'u', 'as'), -7.75, 0, 3),
                                        (('call', 'mom', 'now'), 0, 5, 8),
                                        (('must', 'do', 'laundry'), 0, 0, 3)):
            with self.subTest(texts=texts):
                self.assertEqual(recover_action(' '.join(texts), spans(*texts), score, start, end, -13.5), (None, None))

    def test_direct_muse_and_wake_counting(self):
        self.assertEqual(recover_action('please ask Muse Keep Case!', [], -100, 0, 0, -13.5),
                         (('ask_muse', 'Keep Case!'), None))
        action, _ = recover_action('hey nachos ask mes hello', spans('hey', 'nachos', 'ask', 'mes', 'hello'),
                                   -5, 15, 18, -13.5)
        self.assertEqual(action, ('ask_muse', 'hello'))
        action, _ = recover_action('one two three ask mes hello', spans('one', 'two', 'three', 'ask', 'mes', 'hello'),
                                   -5, 20, 23, -13.5)
        self.assertEqual(action, ('ask_muse', 'hello'))
        self.assertEqual(recover_action('tell mes hello', spans('tell', 'mes', 'hello'), -5, 5, 8, -13.5), (None, None))

    def test_ctc_word_boundaries_match_contractions(self):
        vocab = ['[PAD]'] * 256
        vocab[:5] = ['what', "'", 's', 'my', '##phone']
        logits = np.full((6, 257), -100, np.int16)
        for frame, token in enumerate([0, 256, 1, 2, 3, 4]):
            logits[frame, token] = 10
        self.assertEqual([w['text'] for w in word_spans(logits, vocab)], ["what's", 'myphone'])


if __name__ == '__main__':
    unittest.main()
