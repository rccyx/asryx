#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
  printf 'usage: bash tests/rolling-reference.sh ASRYX MONO_16KHZ_PCM16_WAV REFERENCE_TXT\n' >&2
  exit 2
fi
script_dir="$(dirname "$(realpath "${BASH_SOURCE[0]}")")"
actual="$(mktemp)"
trap 'rm -f -- "$actual"' EXIT
bash "$script_dir/rolling-wav.sh" "$1" "$2" > "$actual"
python3 - "$3" "$actual" <<'PYREF'
import os
import pathlib
import re
import sys

reference, hypothesis = (re.findall(r"[^\W_]+", pathlib.Path(p).read_text().casefold())
                         for p in sys.argv[1:])
if not reference or not hypothesis:
    raise SystemExit("empty reference or hypothesis")
row = [(j, 0, 0, j) for j in range(len(hypothesis) + 1)]
for i, expected in enumerate(reference, 1):
    next_row = [(i, 0, i, 0)]
    for j, observed in enumerate(hypothesis, 1):
        cost, s, d, ins = row[j - 1]
        different = int(expected != observed)
        substitution = (cost + different, s + different, d, ins)
        cost, s, d, ins = row[j]
        deletion = (cost + 1, s, d + 1, ins)
        cost, s, d, ins = next_row[j - 1]
        insertion = (cost + 1, s, d, ins + 1)
        next_row.append(min((substitution, deletion, insertion), key=lambda x: (x[0], x[2], x[3])))
    row = next_row
errors, substitutions, deletions, insertions = row[-1]
wer = errors / len(reference)
deletion_rate = deletions / len(reference)
print(f"words: {len(reference)} reference, {len(hypothesis)} actual")
print(f"WER: {wer:.2%}; deletions: {deletion_rate:.2%}; S/D/I: {substitutions}/{deletions}/{insertions}")
if wer > float(os.environ.get("ASRYX_TEST_MAX_WER", "0.15")) or deletion_rate > float(os.environ.get("ASRYX_TEST_MAX_DELETION_RATE", "0.05")):
    raise SystemExit("reference accuracy threshold exceeded")
PYREF
