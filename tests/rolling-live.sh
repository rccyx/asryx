#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
  printf 'usage: bash tests/rolling-live.sh ASRYX MONO_16KHZ_PCM16_WAV\n' >&2
  exit 2
fi

binary="$(realpath "$1")"
audio="$(realpath "$2")"
mode="${ASRYX_TEST_MODE:-normal}"
case "$mode" in
  normal|pid-gap|recorder-exit|recorder-crash) ;;
  *) printf 'unknown rolling live test mode: %s\n' "$mode" >&2; exit 2 ;;
esac
script_dir="$(dirname "$(realpath "${BASH_SOURCE[0]}")")"
root="$(mktemp -d)"
model_dir="$HOME/.local/share/osyx/asryx/models"
source_config="$HOME/.config/osyx/asryx/config.conf"

# A real worker and model, but isolated capture, clipboard, config and runtime.
mkdir -p "$root/home/.local/share/osyx/asryx" "$root/home/.config/osyx/asryx" "$root/runtime" "$root/bin"
ln -s "$model_dir" "$root/home/.local/share/osyx/asryx/models"
if [[ -f "$source_config" ]]; then
  sed '/^pipe_to=/d' "$source_config" > "$root/home/.config/osyx/asryx/config.conf"
fi
export HOME="$root/home"
export XDG_RUNTIME_DIR="$root/runtime"
export XDG_SESSION_TYPE=wayland
export PATH="$root/bin:$PATH"
export ASRYX_TEST_AUDIO="$audio"
export ASRYX_TEST_TAIL_SAMPLES="${ASRYX_TEST_TAIL_SAMPLES:-3200}"
export ASRYX_TEST_WRITTEN="$root/written"
export ASRYX_TEST_CLIPBOARD="$root/clipboard"
export ASRYX_TEST_NOTIFICATIONS="$root/notifications"
session="$HOME/.local/state/osyx/asryx/sessions/active"

cleanup() {
  if [[ -e "$root/stream.pid.saved" ]]; then
    mv -- "$root/stream.pid.saved" "$session/stream.pid"
  fi
  "$binary" cancel >/dev/null 2>&1 || true
  rm -rf -- "$root"
}
trap cleanup EXIT

cat > "$root/bin/pw-record" <<'PY'
#!/usr/bin/env python3
import os
import signal
import sys
import time
import wave

stopping = False

def stop(*_):
    global stopping
    stopping = True

signal.signal(signal.SIGINT, stop)
signal.signal(signal.SIGTERM, stop)

with wave.open(os.environ["ASRYX_TEST_AUDIO"], "rb") as source:
    assert source.getnchannels() == 1
    assert source.getsampwidth() == 2
    assert source.getframerate() == 16000
    assert source.getnframes() > 30 * 16000
    with wave.open(sys.argv[-1], "wb") as capture:
        capture.setparams(source.getparams())
        # Hold back the chosen tail until the recorder actually stops.
        tail = int(os.environ["ASRYX_TEST_TAIL_SAMPLES"])
        assert 0 < tail < source.getnframes() - 30 * 16000
        remaining = source.getnframes() - tail
        while remaining and not stopping:
            count = min(16000, remaining)
            capture.writeframesraw(source.readframes(count))
            capture._file.flush()
            remaining -= count
            time.sleep(0.1)
        if not stopping:
            open(os.environ["ASRYX_TEST_WRITTEN"], "w").close()
        while not stopping:
            time.sleep(0.04)
        capture.writeframes(source.readframes(tail))
PY
cat > "$root/bin/wl-copy" <<'SH'
#!/usr/bin/env sh
cat > "$ASRYX_TEST_CLIPBOARD"
SH
cat > "$root/bin/notify-send" <<'SH'
#!/usr/bin/env sh
for arg do message="$arg"; done
printf '%s\n' "$message" >> "$ASRYX_TEST_NOTIFICATIONS"
SH
chmod +x "$root/bin/"*

"$binary"
[[ "$("$binary" status)" == recording ]]

# Before stop, at least one speech window must already have been decoded.
deadline=$((SECONDS + 180))
until [[ -f "$ASRYX_TEST_WRITTEN" ]] &&
      grep -qE "^0 [0-9]+ [0-9]+ [1-8] 0$" "$session/chunk-0.txt" 2>/dev/null; do
  if [[ -f "$session/stream.failed" ]]; then
    cat "$session/stream.failed" >&2
    exit 1
  fi
  if (( SECONDS >= deadline )); then
    printf 'rolling worker did not decode while recording\n' >&2
    exit 1
  fi
  sleep 0.1
done
[[ ! -e "$ASRYX_TEST_CLIPBOARD" ]]
if [[ "$mode" != normal ]]; then
  case "$mode" in
    pid-gap)
      cp -- "$session/stream.pid" "$root/stream.pid.saved"
      head -n 1 "$root/stream.pid.saved" > "$root/worker-only"
      mv -- "$root/worker-only" "$session/stream.pid"
      mv -- "$session/rec.pid" "$root/rec.pid.saved"
      ;;
    recorder-exit) kill -TERM "$(cut -d " " -f 1 "$session/rec.pid")" ;;
    recorder-crash) kill -KILL "$(cut -d " " -f 1 "$session/rec.pid")" ;;
  esac
  deadline=$((SECONDS + 180))
  until grep -q '^rolling: recorder unavailable,' "$session/stream.err"; do
    if [[ -f "$session/stream.failed" ]] || (( SECONDS >= deadline )); then
      cat "$session/stream.err" >&2
      exit 1
    fi
    sleep 0.1
  done
  [[ ! -e "$session/stream.failed" ]]
  [[ ! -e "$ASRYX_TEST_CLIPBOARD" ]]
  [[ "$("$binary" status)" == recording ]]
  if [[ "$mode" == pid-gap ]]; then
    # Restore only the backup PID; the controller must still stop capture.
    mv -- "$root/stream.pid.saved" "$session/stream.pid"
  fi
fi
"$binary"
[[ "$("$binary" status)" == idle ]]
[[ -s "$ASRYX_TEST_CLIPBOARD" ]]
[[ ! -e "$session/stream.pid" ]]
[[ ! -e "$session" ]]
shopt -s nullglob
retained=("${session%/*}"/????-??-??_??-??-??*)
[[ ${#retained[@]} -eq 1 ]]
[[ -s "${retained[0]}/recording.wav" ]]
[[ -s "${retained[0]}/coverage.tsv" ]]
if [[ -e "${retained[0]}/error.log" ]]; then
  [[ "$(tail -n 1 "$ASRYX_TEST_NOTIFICATIONS")" == "unreliable, copied to clipboard (@see ${retained[0]##*/})." ]]
else
  [[ "$(tail -n 1 "$ASRYX_TEST_NOTIFICATIONS")" == "transcription copied to clipboard." ]]
fi

if [[ "$mode" == recorder-exit || "$mode" == recorder-crash ]]; then
  shopt -s nullglob
  retained=("${session%/*}"/????-??-??_??-??-??*)
  [[ ${#retained[@]} -eq 1 ]]
  retained_wav=("${retained[0]}/recording.wav")
  python3 - "$ASRYX_TEST_CLIPBOARD" "${retained[0]}/transcript.txt" <<'PYTEXT'
import pathlib
import sys
assert pathlib.Path(sys.argv[1]).read_text().strip() == pathlib.Path(sys.argv[2]).read_text().strip()
PYTEXT
  grep -q 'recorder exited before stop' "${retained[0]}/error.log"
  if [[ "$mode" == recorder-crash ]]; then
    grep -q 'Recovered available PCM' "${retained[0]}/error.log"
    # The killed writer never captured its withheld tail. Compare only the
    # samples it actually wrote, and leave the retained original unchanged.
    python3 - "$audio" "$root/expected-audio.wav" "${retained_wav[0]}" <<'PY'
import os
import pathlib
import sys
import wave

with wave.open(sys.argv[1], "rb") as source:
    pcm = source.readframes(source.getnframes() - int(os.environ["ASRYX_TEST_TAIL_SAMPLES"]))
    with wave.open(sys.argv[2], "wb") as output:
        output.setparams(source.getparams())
        output.writeframes(pcm)
assert pathlib.Path(sys.argv[3]).read_bytes()[44:] == pcm
PY
    audio="$root/expected-audio.wav"
  fi
else
  [[ ! -e "${retained[0]}/stream.warning" ]]
fi

# Compare with the same rolling pipeline fed the original complete file.
# Use CPU inference and an audio fixture with speech longer than 30 seconds.
if [[ "$mode" == recorder-exit || "$mode" == recorder-crash ]]; then
  ASRYX_TEST_ALLOW_PARTIAL=1 bash "$script_dir/rolling-wav.sh" "$binary" "$audio" > "$root/expected"
else
  bash "$script_dir/rolling-wav.sh" "$binary" "$audio" > "$root/expected"
fi
python3 - "$root/expected" "$ASRYX_TEST_CLIPBOARD" <<'PY'
import os
import pathlib
import re
import sys

expected, actual = (pathlib.Path(p).read_text().strip() for p in sys.argv[1:])
if expected != actual:
    raise SystemExit(f"live transcript differs from finalized WAV:\n{actual}\n!=\n{expected}")
suffix = os.environ.get("ASRYX_TEST_EXPECT_SUFFIX")
if suffix:
    # Test spoken words, not Whisper's optional punctuation at the seam.
    expected_words = re.findall(r"\w+", suffix.casefold())
    actual_words = re.findall(r"\w+", actual.casefold())
    if not expected_words or actual_words[-len(expected_words):] != expected_words:
        raise SystemExit(f"the final speech was not recovered:\n{actual}")
PY
printf 'rolling live (%s): passed\n' "$mode"
