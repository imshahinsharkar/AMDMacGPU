#!/usr/bin/env bash
set -euo pipefail

export PATH="/opt/local/bin:/opt/local/sbin:/opt/homebrew/bin:/usr/local/bin:${PATH}"

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOCAL_TEST_DIR="${REPO_ROOT}/build/local-tests"
RADV_WORK_DIR="${WORK_DIR:-${HOME}/.cache/amdmacgpu-radv}"
RUN_RADV="${RUN_RADV:-0}"
TARGET_ARCH="${TARGET_ARCH:-x86_64}"

mkdir -p "${LOCAL_TEST_DIR}" "${RADV_WORK_DIR}"

echo "[1/4] Building and running C++ bring-up tests..."
clang++ -std=c++17 -Wall -Wextra -Werror \
  -I"${REPO_ROOT}/kext/Bringup" \
  "${REPO_ROOT}/tests/ip_discovery_test.cpp" \
  -o "${LOCAL_TEST_DIR}/ip_discovery_test"
"${LOCAL_TEST_DIR}/ip_discovery_test"

clang++ -std=c++17 -Wall -Wextra -Werror \
  -I"${REPO_ROOT}/kext/Bringup" \
  "${REPO_ROOT}/tests/smn_status_test.cpp" \
  -o "${LOCAL_TEST_DIR}/smn_status_test"
"${LOCAL_TEST_DIR}/smn_status_test"

echo "[2/4] Running air_to_spirv test suite..."
(
  cd "${REPO_ROOT}/userspace/metal-bundle"
  cargo test --features air-translate --test air_to_spirv -- --nocapture
)

echo "[3/4] Building ${TARGET_ARCH}-apple-darwin shim and checking pkg-config..."
cargo build \
  --manifest-path "${REPO_ROOT}/userspace/metal-bundle/Cargo.toml" \
  --release \
  --target "${TARGET_ARCH}-apple-darwin"

PKG_DIR="${REPO_ROOT}/build/mesa-radv/pkgconfig"
if [[ -d "${PKG_DIR}" ]] && command -v pkg-config >/dev/null 2>&1; then
  PKG_CONFIG_PATH="${PKG_DIR}" pkg-config --cflags --libs libdrm libdrm_amdgpu
fi

echo "[4/4] Mesa RADV Darwin build (RUN_RADV=${RUN_RADV})..."
if [[ "${RUN_RADV}" == "1" ]]; then
  WORK_DIR="${RADV_WORK_DIR}" bash "${REPO_ROOT}/tools/build_radv_darwin.sh"
else
  echo "Skipping Mesa clone/patch/meson build (set RUN_RADV=1 to execute)."
fi