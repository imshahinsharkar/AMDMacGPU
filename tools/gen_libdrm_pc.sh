#!/usr/bin/env bash
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH_TARGET="${1:-x86_64-apple-darwin}"
OUT_DIR="${2:-${REPO_ROOT}/build/pkgconfig}"

LIBDIR="${REPO_ROOT}/userspace/metal-bundle/target/${ARCH_TARGET}/release"
INCLUDEDIR="${REPO_ROOT}/userspace/metal-bundle/include"
TEMPLATE="${REPO_ROOT}/userspace/metal-bundle/libdrm_amdgpu_darwin.pc.in"

mkdir -p "${OUT_DIR}"

sed \
  -e "s|@PREFIX@|${REPO_ROOT}|g" \
  -e "s|@LIBDIR@|${LIBDIR}|g" \
  -e "s|@INCLUDEDIR@|${INCLUDEDIR}|g" \
  "${TEMPLATE}" > "${OUT_DIR}/libdrm_amdgpu.pc"

echo "Generated ${OUT_DIR}/libdrm_amdgpu.pc"
echo "Use with Meson/Mesa RADV:"
echo "  PKG_CONFIG_PATH=\"${OUT_DIR}\" pkg-config --cflags --libs libdrm_amdgpu"
