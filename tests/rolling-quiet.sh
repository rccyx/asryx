#!/usr/bin/env bash
set -euo pipefail
if [[ $# -ne 1 ]]; then
  printf 'usage: bash tests/rolling-quiet.sh ASRYX\n' >&2
  exit 2
fi

binary="$(realpath "$1")"
root="$(mktemp -d)"
model_dir="$HOME/.local/share/osyx/asryx/models"
mkdir -p "$root/home/.local/share/osyx/asryx" "$root/home/.config/osyx/asryx" "$root/runtime" "$root/bin"
ln -s "$model_dir" "$root/home/.local/share/osyx/asryx/models"
if [[ -f "$HOME/.config/osyx/asryx/config.conf" ]]; then
  sed '/^pipe_to=/d' "$HOME/.config/osyx/asryx/config.conf" > "$root/home/.config/osyx/asryx/config.conf"
fi
export HOME="$root/home" XDG_RUNTIME_DIR="$root/runtime" XDG_SESSION_TYPE=wayland
export PATH="$root/bin:$PATH"
export ASRYX_TEST_WRITTEN="$root/written" ASRYX_TEST_CLIPBOARD="$root/clipboard"
export ASRYX_TEST_NOTIFY="$root/notify"
# A mocked recorder, notification and clipboard with real worker/model inference.
session="$HOME/.local/state/osyx/asryx/sessions/active"
cleanup() {
  "$binary" cancel >/dev/null 2>&1 || true
  rm -rf -- "$root"
}
trap cleanup EXIT

cat > "$root/bin/pw-record" <<'PY'
#!/usr/bin/env python3
import os
import random
import signal
import struct
import sys
import time
import wave


stopping = False
def stop(*_):
    global stopping
    stopping = True

signal.signal(signal.SIGINT, stop)
signal.signal(signal.SIGTERM, stop)
mode = os.environ["ASRYX_TEST_MODE"]
random.seed(256)
length = {"empty": 0, "silence": 3200, "hiss": 8000, "click": 19200}[mode]
samples = [0] * length
if mode == "hiss":
    samples = [random.randint(-160, 160) for _ in samples]
if mode == "click":
    samples[300:310] = [10000, -7200, 5900, -4500, 2800, -1800, 800, -400, 100, 0]
with wave.open(sys.argv[-1], "wb") as w:
    w.setparams((1, 2, 16000, 0, 'NONE', 'not compressed'))
    w.writeframes(struct.pack("<" + "h" * length, *samples))
    w._file.flush()
    open(os.environ["ASRYX_TEST_WRITTEN"], "w").close()
    while not stopping:
        time.sleep(0.01)
PY
cat > "$root/bin/wl-copy" <<'MOCK'
#!/usr/bin/env sh
cat > "$ASRYX_TEST_CLIPBOARD"
MOCK
cat > "$root/bin/notify-send" <<'MOCK'
#!/usr/bin/env sh
for arg do last="$arg"; done
printf '%s\n' "$last" >> "$ASRYX_TEST_NOTIFY"
MOCK
chmod +x "$root/bin/"*
printf 'clipboard sentinel\n' > "$ASRYX_TEST_CLIPBOARD"
count=0
primaries=0
for mode in empty silence hiss click silence; do
  count=$((count + 1))
  export ASRYX_TEST_MODE="$mode"
  rm -f "$ASRYX_TEST_WRITTEN"
  "$binary"
  deadline=$((SECONDS + 15))
  until [[ -f "$ASRYX_TEST_WRITTEN" ]]; do
    if (( SECONDS >= deadline )); then
      printf 'capture did not start for %s fixture\n' "$mode" >&2
      cat "$session/stream.err" >&2
      exit 1
    fi
    sleep 0.02
  done
  # A silence regression must fail on latency as well as text correctness.
  started="$(date +%s%N)"
  limit=3s
  if [[ "$mode" == hiss || "$mode" == click ]]; then
    limit=30s
    primaries=$((primaries + 1))
  fi
  timeout "${ASRYX_TEST_QUIET_TIMEOUT:-$limit}" "$binary"
  elapsed_ms=$(( ($(date +%s%N) - started) / 1000000 ))
  [[ "$("$binary" status)" == idle ]]
  if [[ "$(tail -n 1 "$ASRYX_TEST_NOTIFY")" != "no output" ]]; then
    cat "$ASRYX_TEST_NOTIFY" >&2
    exit 1
  fi
  test "$(cat "$ASRYX_TEST_CLIPBOARD")" = "clipboard sentinel"
  test "$(find "${session%/*}" -mindepth 1 -maxdepth 1 -type d | wc -l)" -eq "$count"
  # Every nonzero fixture gets a primary decode even if Silero misses it.
  actual="$(awk '/^rolling: whisper / {n++} END {print n+0}' "${session%/*}"/*/stream.err)"
  if [[ "$actual" != "$primaries" ]]; then
    printf 'expected %d primary passes, got %d passes\n' "$primaries" "$actual" >&2
    exit 1
  fi
  printf 'silent rapid stop (%s): passed in %s ms\n' "$mode" "$elapsed_ms"
done
