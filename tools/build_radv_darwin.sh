#!/usr/bin/env bash
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESA_TAG="${MESA_TAG:-mesa-26.2.4}"
TARGET_ARCH="${TARGET_ARCH:-x86_64}"
HOST_ARCH="$(uname -m)"
WORK_DIR="${WORK_DIR:-${REPO_ROOT}/build/mesa-radv}"
MESA_DIR="${WORK_DIR}/mesa"
BUILD_DIR="${WORK_DIR}/build-darwin"
PKGCONFIG_DIR="${WORK_DIR}/pkgconfig"
METAL_BUNDLE_DIR="${REPO_ROOT}/userspace/metal-bundle"
PATCH_DIR="${REPO_ROOT}/patches/mesa-radv-darwin"
CROSS_FILE="${REPO_ROOT}/tools/meson/${TARGET_ARCH}-apple-darwin.ini"

PATCH_0001="${PATCH_DIR}/0001-meson-enable-radv-on-darwin.patch"
PATCH_0002="${PATCH_DIR}/0002-radv-darwin-winsys-shim.patch"

echo "=== AMDMacGPU Milestone 5B: Mesa RADV Darwin Builder ==="
echo "MESA_TAG    : ${MESA_TAG}"
echo "TARGET_ARCH : ${TARGET_ARCH} (host=${HOST_ARCH})"
echo "WORK_DIR    : ${WORK_DIR}"

apply_darwin_patch() {
  local patch_file="$1"
  local lf_patch="${WORK_DIR}/$(basename "${patch_file}").lf"

  if [[ ! -f "${patch_file}" ]]; then
    echo "error: missing patch file: ${patch_file}" >&2
    return 1
  fi

  tr -d '\r' < "${patch_file}" > "${lf_patch}"

  if git -C "${MESA_DIR}" am --3way "${lf_patch}" >/dev/null 2>&1; then
    rm -f "${lf_patch}"
    return 0
  fi

  git -C "${MESA_DIR}" am --abort >/dev/null 2>&1 || true

  if git -C "${MESA_DIR}" apply --check --whitespace=nowarn "${lf_patch}" >/dev/null 2>&1; then
    git -C "${MESA_DIR}" apply --index --whitespace=nowarn "${lf_patch}"
    git -C "${MESA_DIR}" commit -m "apply $(basename "${patch_file}")" >/dev/null 2>&1
    rm -f "${lf_patch}"
    return 0
  fi

  echo "error: failed to apply $(basename "${patch_file}") cleanly against ${MESA_TAG}" >&2
  rm -f "${lf_patch}"
  return 1
}

echo "[1/6] Building Darwin libdrm_amdgpu shim (${TARGET_ARCH}-apple-darwin)..."
cargo build \
  --manifest-path "${METAL_BUNDLE_DIR}/Cargo.toml" \
  --release \
  --target "${TARGET_ARCH}-apple-darwin"

SHIM_LIB_DIR="${METAL_BUNDLE_DIR}/target/${TARGET_ARCH}-apple-darwin/release"

echo "[2/6] Generating & validating pkg-config files..."
mkdir -p "${PKGCONFIG_DIR}"

cat > "${PKGCONFIG_DIR}/libdrm.pc" <<EOF
prefix=${REPO_ROOT}
includedir=${METAL_BUNDLE_DIR}/include
libdir=${SHIM_LIB_DIR}

Name: libdrm
Description: AMDMacGPU Darwin libdrm shim
Version: 2.4.133
Cflags: -I\${includedir} -I\${includedir}/libdrm -DLIBDRM_DARWIN_SHIM=1
Libs: -L\${libdir} -framework IOKit -framework CoreFoundation
EOF

cat > "${PKGCONFIG_DIR}/libdrm_amdgpu.pc" <<EOF
prefix=${REPO_ROOT}
includedir=${METAL_BUNDLE_DIR}/include
libdir=${SHIM_LIB_DIR}

Name: libdrm_amdgpu
Description: AMDMacGPU Darwin libdrm_amdgpu winsys shim
Version: 2.4.133
Requires: libdrm
Cflags: -I\${includedir} -I\${includedir}/libdrm -DLIBDRM_DARWIN_SHIM=1
Libs: -L\${libdir} -framework IOKit -framework CoreFoundation -lamdmacgpu_metal_bridge -framework IOKit -framework CoreFoundation
EOF

echo "Generated:"
echo "  ${PKGCONFIG_DIR}/libdrm.pc"
echo "  ${PKGCONFIG_DIR}/libdrm_amdgpu.pc"
if command -v pkg-config >/dev/null 2>&1; then
  echo "Verify with:"
  echo "  PKG_CONFIG_PATH=\"${PKGCONFIG_DIR}\" pkg-config --cflags --libs libdrm libdrm_amdgpu"
  echo "  libdrm         : $(PKG_CONFIG_PATH="${PKGCONFIG_DIR}" pkg-config --modversion libdrm)"
  echo "  libdrm_amdgpu  : $(PKG_CONFIG_PATH="${PKGCONFIG_DIR}" pkg-config --modversion libdrm_amdgpu)"
  echo "  cflags         : $(PKG_CONFIG_PATH="${PKGCONFIG_DIR}" pkg-config --cflags libdrm_amdgpu)"
  echo "  libs           : $(PKG_CONFIG_PATH="${PKGCONFIG_DIR}" pkg-config --libs libdrm_amdgpu)"
fi

echo "[3/6] Verifying Mesa Darwin patches & cross-file..."
for f in "${CROSS_FILE}" "${PATCH_0001}" "${PATCH_0002}"; do
  if [[ ! -f "${f}" ]]; then
    echo "MISSING: ${f}" >&2
    exit 1
  fi
  echo "OK: ${f}"
done

echo "[4/6] Cloning Mesa ${MESA_TAG}..."
rm -rf "${MESA_DIR}"
mkdir -p "${WORK_DIR}"
git clone --depth 1 --branch "${MESA_TAG}" https://gitlab.freedesktop.org/mesa/mesa.git "${MESA_DIR}"

echo "[5/6] Applying AMDMacGPU Darwin patches..."
git -C "${MESA_DIR}" config user.name "AMDMacGPU CI"
git -C "${MESA_DIR}" config user.email "ci@amdmacgpu.local"
apply_darwin_patch "${PATCH_0001}"
apply_darwin_patch "${PATCH_0002}"

echo "[6/6] Configuring Mesa RADV with Meson..."
export PKG_CONFIG_PATH="${PKGCONFIG_DIR}:${PKG_CONFIG_PATH:-}"
meson setup "${BUILD_DIR}" "${MESA_DIR}" \
  --cross-file "${CROSS_FILE}" \
  -Dvulkan-drivers=amd \
  -Dgallium-drivers= \
  -Dplatforms= \
  -Dglx=disabled \
  -Degl=disabled \
  -Dlibdrm_darwin_shim="${PKGCONFIG_DIR}" \
  --wipe

ninja -C "${BUILD_DIR}"