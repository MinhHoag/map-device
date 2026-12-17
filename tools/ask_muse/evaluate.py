"""Simulate Ask Muse actions from an existing transcription report, offline."""

import argparse
import csv
import re
import sys
from pathlib import Path

SEPARATORS = " \t\n\r\v\f,:.!?"
SEP = "[" + re.escape(SEPARATORS) + "]"
WAKE = re.compile(r"^" + SEP + r"*hey" + SEP + r"+nachos(?=$|" + SEP + ")", re.IGNORECASE)
SEND = re.compile(r"^" + SEP + r"*send" + SEP + r"+this" + SEP + r"+to" + SEP + r"+muse(?=$|" + SEP + ")", re.IGNORECASE)
ASK = re.compile(r"(?:^|" + SEP + r")ask" + SEP + r"+mus(?:e)?(?=$|" + SEP + ")", re.IGNORECASE)
WORDS = re.compile(r"\w+", re.UNICODE)
REQUIRED = ("file", "reference", "released", "candidate")


def assumed_action(text):
    # Mirror the fetched firmware's museVoiceRequest at c3d030d.
    if text is None:
        return None
    wake = WAKE.match(text)
    if wake:
        text = text[wake.end():].lstrip(SEPARATORS)
    match = SEND.match(text) or ASK.search(text)
    return ("ask_muse", text[match.end():].lstrip(SEPARATORS)) if match else None


def words(text):
    return WORDS.findall(text.casefold())


def edit_distance(left, right):
    previous = list(range(len(right) + 1))
    for i, word in enumerate(left, 1):
        current = [i]
        for j, other in enumerate(right, 1):
            current.append(min(current[-1] + 1, previous[j] + 1,
                               previous[j - 1] + (word != other)))
        previous = current
    return previous[-1]


def evaluate(report, output):
    with open(report, newline="", encoding="utf-8-sig") as source:
        reader = csv.DictReader(source, strict=True)
        if not reader.fieldnames or len(set(reader.fieldnames)) != len(reader.fieldnames):
            raise ValueError("CSV must have a header with unique column names")
        missing = [name for name in REQUIRED if name not in reader.fieldnames]
        if missing:
            raise ValueError("missing required columns: " + ", ".join(missing))
        rows = []
        for row in reader:
            if None in row or any(row[name] is None for name in REQUIRED):
                raise ValueError(f"malformed CSV row near line {reader.line_num}")
            if not row["file"].strip():
                raise ValueError(f"empty file field near line {reader.line_num}")
            rows.append(row)

    fields = list(REQUIRED)
    for model in ("released", "candidate"):
        fields.extend(f"{model}_{name}" for name in (
            "action", "payload", "action_match", "exact_payload_match",
            "payload_word_errors", "false_action", "raw_word_errors"))
    totals = {model: dict(detection=0, usable=0, exact=0, false=0, errors=0)
              for model in ("released", "candidate")}
    with open(output, "w", newline="", encoding="utf-8") as destination:
        writer = csv.DictWriter(destination, fieldnames=fields)
        writer.writeheader()
        for row in rows:
            result = {name: row[name] for name in REQUIRED}
            reference = assumed_action(row["reference"])
            for model in totals:
                action = assumed_action(row[model])
                both = reference is not None and action is not None
                exact = both and bool(words(reference[1])) and words(reference[1]) == words(action[1])
                false = reference is None and action is not None
                errors = edit_distance(words(row["reference"]), words(row[model]))
                result.update({f"{model}_action": action[0] if action else "",
                               f"{model}_payload": action[1] if action else "",
                               f"{model}_action_match": bool(reference) == bool(action),
                               f"{model}_exact_payload_match": exact,
                               f"{model}_payload_word_errors": edit_distance(words(reference[1]), words(action[1])) if both else "",
                               f"{model}_false_action": false,
                               f"{model}_raw_word_errors": errors})
                totals[model]["detection"] += int(both)
                totals[model]["usable"] += int(both and bool(words(reference[1])) and bool(words(action[1])))
                totals[model]["exact"] += int(exact)
                totals[model]["false"] += int(false)
                totals[model]["errors"] += errors
            writer.writerow(result)
    positives = sum(assumed_action(row["reference"]) is not None for row in rows)
    print(f"Clips: {len(rows)}; reference actions: {positives}")
    for model, counts in totals.items():
        print(f"{model}: detection {counts['detection']}/{positives}, usable requests {counts['usable']}, "
              f"exact payloads {counts['exact']}, false actions {counts['false']}, "
              f"total raw word errors {counts['errors']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    if args.report.resolve() == args.output.resolve():
        parser.error("report and output must be different files")
    try:
        evaluate(args.report, args.output)
    except (OSError, UnicodeError, csv.Error, ValueError) as exc:
        parser.exit(2, f"error: {exc}\n")


if __name__ == "__main__":
    main()

