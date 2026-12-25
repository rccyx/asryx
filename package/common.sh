#!/usr/bin/env bash
# shared paths are consumed by the scripts that source this file.
# shellcheck disable=SC2034
set -euo pipefail

die() {
  echo "asryx: $*" >&2
  exit 1
}

[[ ${HOME:-} == /* && $HOME != / ]] || die "expected an absolute, non-root HOME"
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." || die "cannot locate repository"
share="$HOME/.local/share/osyx/asryx"
binary="$HOME/.local/bin/asryx"
config="$HOME/.config/osyx/asryx/config.conf"

require() {
  local tool missing=()
  for tool; do
    command -v "$tool" >/dev/null || missing+=("$tool")
  done
  if (( ${#missing[@]} )); then
    die "missing required tools: ${missing[*]}"
  fi
}

if [[ -z ${CMAKE_GENERATOR:-} ]] && command -v ninja >/dev/null; then
  export CMAKE_GENERATOR=Ninja
fi

# fails in a second with one line, not minutes later in a wall of template errors
require_cxx23() {
  "$1" -std=c++23 -fsyntax-only -x c++ - &>/dev/null <<'CPP' ||
#include <expected>
struct Probe { std::expected<int, int> value(this Probe self); };
CPP
    die "$1 can't compile C++23, install Clang 19+ or GCC 14+"
}

build() {
  local preset=release
  (( $# <= 1 )) || die "choose one backend: --cuda or --vulkan"
  case ${1:-} in
    '') ;;
    --cuda)
      require "${CUDACXX:-nvcc}"
      preset=release-cuda ;;
    --vulkan)
      if [[ -z ${VULKAN_SDK:-} || ! -x $VULKAN_SDK/bin/glslc ]]; then
        require glslc
      fi
      preset=release-vulkan ;;
    *) die "unknown backend option: $1" ;;
  esac

  if [[ -z ${CC:-} || -z ${CXX:-} ]]; then
    if command -v clang >/dev/null && command -v clang++ >/dev/null; then
      export CC=clang CXX=clang++
    else
      export CC=gcc CXX=g++
    fi
  fi
  require "$CC" "$CXX"
  require_cxx23 "$CXX"
  ./package/setup
  cmake --fresh --preset "$preset"
  cmake --build --preset "$preset" --target asryx
  built_binary="build/$preset/asryx"
}
