#!/usr/bin/env bash

# shellcheck disable=SC2034

DEP_NAME="ryx"
DEP_REPO="https://github.com/rccyx/ryx.git"
DEP_REV="b1f0ad1f98bf2d5b917856f0e593ff898bf346c3"
DEP_DIR_REL="${ASRYX_RYX_DIR_REL}"
DEP_READY_PATH_REL="${ASRYX_RYX_DIR_REL}/install/lib/cmake/ryx/ryxConfig.cmake"

dep_repo_url() {
  local ssh_repo="git@github.com:rccyx/ryx.git"
  local ssh_command="${GIT_SSH_COMMAND:-}"
  if [[ -z "${ssh_command}" ]]; then
    ssh_command="$(git config --get core.sshCommand || true)"
  fi
  if [[ -z "${ssh_command}" ]]; then
    ssh_command="${GIT_SSH:-ssh} -o BatchMode=yes -o ConnectTimeout=5"
  fi

  if GIT_SSH_COMMAND="${ssh_command}" timeout 8s git ls-remote "${ssh_repo}" HEAD >/dev/null 2>&1; then
    printf '%s\n' "${ssh_repo}"
  else
    printf '%s\n' "${DEP_REPO}"
  fi
}

dep_build() {
  _asryx_log "installing ${DEP_NAME}"
  cmake -E rm -f "${DEP_READY_PATH}"
  cmake -S "${DEP_SOURCE_DIR}" -B "${DEP_BUILD_DIR}" \
    -DCMAKE_INSTALL_PREFIX="${DEP_INSTALL_DIR}" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_TESTING=OFF
  cmake --install "${DEP_BUILD_DIR}"
}
