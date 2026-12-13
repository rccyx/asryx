#!/usr/bin/env bash

# shellcheck disable=SC2034

DEP_NAME="whisper.cpp"
DEP_REPO="https://github.com/ggml-org/whisper.cpp.git"
DEP_REV="fc674574ca27cac59a15e5b22a09b9d9ad62aafe"
DEP_DIR_REL="${ASRYX_WHISPER_DIR_REL}"
DEP_READY_PATH_REL="${DEP_DIR_REL}/install/bin/whisper-quantize"
DEP_READY_EXECUTABLE=1
DEP_SYNC_SUBMODULES=1

dep_build() {
  _asryx_log "building ${DEP_NAME} quantizer (cpu)"
  cmake --fresh -S "${DEP_SOURCE_DIR}" -B "${DEP_BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DGGML_CUDA=OFF \
    -DGGML_VULKAN=OFF \
    -DGGML_METAL=OFF \
    -DGGML_RPC=OFF \
    -DGGML_BLAS=OFF \
    -DWHISPER_COREML=OFF \
    -DWHISPER_BUILD_TESTS=OFF \
    -DWHISPER_BUILD_EXAMPLES=ON \
    -DWHISPER_BUILD_SERVER=OFF \
    -DWHISPER_CURL=OFF \
    -DWHISPER_SDL2=OFF \
    -DWHISPER_FFMPEG=OFF
  cmake --build "${DEP_BUILD_DIR}" --target whisper-quantize

  local binary="${DEP_BUILD_DIR}/bin/whisper-quantize"
  [[ -x "${binary}" && -s "${binary}" ]] || _asryx_die "missing built quantizer: ${binary}"
  _asryx_ensure_dir "$(dirname "${DEP_READY_PATH}")"
  install -m 0755 "${binary}" "${DEP_READY_PATH}.tmp"
  mv -f -- "${DEP_READY_PATH}.tmp" "${DEP_READY_PATH}"
}
