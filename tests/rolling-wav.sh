#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
  printf 'usage: bash tests/rolling-wav.sh ASRYX MONO_16KHZ_PCM16_WAV\n' >&2
  exit 2
fi

binary="$(realpath "$1")"
runtime_root="$(mktemp -d)"
trap 'rm -rf -- "$runtime_root"' EXIT
model_dir="$HOME/.local/share/osyx/asryx/models"
mkdir -p "$runtime_root/home/.local/share/osyx/asryx" "$runtime_root/home/.config/osyx/asryx"
ln -s "$model_dir" "$runtime_root/home/.local/share/osyx/asryx/models"
if [[ -f "$HOME/.config/osyx/asryx/config.conf" ]]; then
  cp -- "$HOME/.config/osyx/asryx/config.conf" "$runtime_root/home/.config/osyx/asryx/config.conf"
fi
export HOME="$runtime_root/home"
session="$HOME/.local/state/osyx/asryx/sessions/active"
mkdir -p "$session"
cp -- "$2" "$session/recording.wav"
touch "$session/stream.finish"

if ! "$binary" transcription-worker; then
  if [[ -f "$session/stream.failed" ]]; then
    cat "$session/stream.failed" >&2
  fi
  exit 1
fi

if [[ ! -f "$session/stream.done" ]]; then
  printf 'rolling worker did not publish a transcript\n' >&2
  exit 1
fi

if [[ -e "$session/stream.warning" && "${ASRYX_TEST_ALLOW_PARTIAL:-0}" != 1 ]]; then
  cat "$session/stream.warning" >&2
  exit 1
fi
cat "$session/transcript.txt"
printf '\n'
