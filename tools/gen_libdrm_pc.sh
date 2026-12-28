#!/usr/bin/env bash
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH_TARGET="${1:-x86_64-apple-darwin}"
OUT_DIR="${2:-${REPO_ROOT}/build/pkgconfig}"
CUSTOM_LIBDIR="${3:-}"

if [[ -n "${CUSTOM_LIBDIR}" ]]; then
    LIBDIR="${CUSTOM_LIBDIR}"
else
    LIBDIR="${REPO_ROOT}/userspace/metal-bundle/target/${ARCH_TARGET}/release"
fi

INCLUDEDIR="${REPO_ROOT}/userspace/metal-bundle/include"
DRM_TEMPLATE="${REPO_ROOT}/userspace/metal-bundle/libdrm_darwin.pc.in"
AMDGPU_TEMPLATE="${REPO_ROOT}/userspace/metal-bundle/libdrm_amdgpu_darwin.pc.in"

mkdir -p "${OUT_DIR}"

render_pc() {
    local src="$1"
    local dst="$2"
    sed \
      -e "s|@PREFIX@|${REPO_ROOT}|g" \
      -e "s|@LIBDIR@|${LIBDIR}|g" \
      -e "s|@INCLUDEDIR@|${INCLUDEDIR}|g" \
      "${src}" > "${dst}"
}

render_pc "${DRM_TEMPLATE}" "${OUT_DIR}/libdrm.pc"
render_pc "${AMDGPU_TEMPLATE}" "${OUT_DIR}/libdrm_amdgpu.pc"

echo "Generated:"
echo "  ${OUT_DIR}/libdrm.pc"
echo "  ${OUT_DIR}/libdrm_amdgpu.pc"
echo "Verify with:"
echo "  PKG_CONFIG_PATH=\"${OUT_DIR}\" pkg-config --cflags --libs libdrm libdrm_amdgpu"