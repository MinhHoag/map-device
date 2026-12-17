import csv
import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "ask_muse" / "evaluate.py"
spec = importlib.util.spec_from_file_location("evaluate", SCRIPT)
evaluate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(evaluate)


class EvaluationTests(unittest.TestCase):
    def test_prefixes_and_payload(self):
        for text in ("Ask Muse, What's up?", "as ask MUS: What's up?",
                     "Hey, Nachos! ASK muse... What's up?"):
            with self.subTest(text=text):
                self.assertEqual(evaluate.assumed_action(text), ("ask_muse", "What's up?"))
        self.assertEqual(evaluate.assumed_action("ask muse"), ("ask_muse", ""))
        self.assertEqual(evaluate.assumed_action("one two three ask Muse Keep My Case!"), ("ask_muse", "Keep My Case!"))
        self.assertEqual(evaluate.assumed_action("Send this to Muse: Keep My Case!"), ("ask_muse", "Keep My Case!"))
        self.assertEqual(evaluate.assumed_action("Hey Nachos, please ask Muse hello"), ("ask_muse", "hello"))

    def test_negative_phrases(self):
        for text in ("ask museum", "ask music", "ask me", "tell me", "tell Muse hello",
                     "Muse hello", "ask muse's friend", "hey nachos ask museum", "asask muse hello"):
            with self.subTest(text=text):
                self.assertIsNone(evaluate.assumed_action(text))

    def test_csv_round_trip(self):
        with tempfile.TemporaryDirectory() as directory:
            report = Path(directory) / "report.csv"
            output = Path(directory) / "result.csv"
            with report.open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream)
                writer.writerow(("file", "reference", "released", "candidate"))
                writer.writerows((("a.wav", "ask muse what time", "ask muse what rhyme", "ask muse WHAT time!"),
                                  ("b.wav", "ask me", "ask muse hello", "ask me"),
                                  ("c.wav", "ask muse", "ask muse", "ask muse")))
            run = subprocess.run([sys.executable, str(SCRIPT), "--report", str(report), "--output", str(output)],
                                 capture_output=True, text=True, check=True)
            with output.open(newline="", encoding="utf-8") as stream:
                rows = list(csv.DictReader(stream))
            self.assertEqual(rows[0]["released_action_match"], "True")
            self.assertEqual(rows[0]["released_exact_payload_match"], "False")
            self.assertEqual(rows[0]["released_payload_word_errors"], "1")
            self.assertEqual(rows[0]["candidate_exact_payload_match"], "True")
            self.assertEqual(rows[1]["released_false_action"], "True")
            self.assertEqual(rows[2]["candidate_exact_payload_match"], "False")
            self.assertIn("usable requests 1", run.stdout)
            self.assertIn("false actions 1", run.stdout)

    def test_invalid_csv(self):
        with tempfile.TemporaryDirectory() as directory:
            report = Path(directory) / "bad.csv"
            output = Path(directory) / "out.csv"
            for content, message in (("file,reference\na,b\n", "missing required columns"),
                                     ("file,reference,released,candidate\na,b,c\n", "malformed CSV")):
                report.write_text(content, encoding="utf-8")
                run = subprocess.run([sys.executable, str(SCRIPT), "--report", str(report), "--output", str(output)],
                                     capture_output=True, text=True)
                self.assertNotEqual(run.returncode, 0)
                self.assertIn(message, run.stderr)


if __name__ == "__main__":
    unittest.main()
