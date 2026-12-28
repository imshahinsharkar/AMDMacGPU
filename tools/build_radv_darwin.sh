#!/usr/bin/env bash
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT
#
# Builds Mesa RADV (libvulkan_radeon.dylib + ACO, without LLVM) for x86_64 macOS
# linked against AMDMacGPU's Darwin libdrm_amdgpu winsys shim.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MESA_TAG="${MESA_TAG:-mesa-26.2.4}"
MESA_REPO="${MESA_REPO:-https://gitlab.freedesktop.org/mesa/mesa.git}"
TARGET_ARCH="${TARGET_ARCH:-x86_64}"
RUST_TARGET="${TARGET_ARCH}-apple-darwin"

WORK_DIR="${WORK_DIR:-${REPO_ROOT}/build/mesa-radv}"
MESA_SRC="${WORK_DIR}/mesa"
MESA_BUILD="${WORK_DIR}/build-${TARGET_ARCH}"
MESA_INSTALL="${WORK_DIR}/install-${TARGET_ARCH}"
PKGCONFIG_DIR="${WORK_DIR}/pkgconfig"
PATCH_DIR="${REPO_ROOT}/patches/mesa-radv-darwin"
CROSS_FILE="${REPO_ROOT}/tools/meson/x86_64-apple-darwin.ini"

CHECK_ONLY=0
SKIP_RUST_BUILD=0

for arg in "$@"; do
    case "${arg}" in
        --check-only)      CHECK_ONLY=1 ;;
        --skip-rust-build) SKIP_RUST_BUILD=1 ;;
        -h|--help)
            echo "Usage: $0 [--check-only] [--skip-rust-build]"
            echo "Env:   MESA_TAG=${MESA_TAG} TARGET_ARCH=${TARGET_ARCH} WORK_DIR=${WORK_DIR}"
            exit 0
            ;;
        *)
            echo "error: unknown option: ${arg}" >&2
            exit 2
            ;;
    esac
done

echo "=== AMDMacGPU Milestone 5B: Mesa RADV Darwin Builder ==="
echo "  MESA_TAG    : ${MESA_TAG}"
echo "  TARGET_ARCH : ${TARGET_ARCH} (host=$(uname -m))"
echo "  WORK_DIR    : ${WORK_DIR}"

# 1. Build Darwin libdrm_amdgpu shim unless already built
SHIM_LIBDIR="${REPO_ROOT}/userspace/metal-bundle/target/${RUST_TARGET}/release"
if [[ "${SKIP_RUST_BUILD}" -eq 0 ]]; then
    echo "[1/6] Building Darwin libdrm_amdgpu shim (${RUST_TARGET})..."
    rustup target add "${RUST_TARGET}" >/dev/null 2>&1 || true
    cargo build \
        --manifest-path "${REPO_ROOT}/userspace/metal-bundle/Cargo.toml" \
        --release \
        --target "${RUST_TARGET}" \
        --lib
fi

if [[ ! -f "${SHIM_LIBDIR}/libamdmacgpu_metal_bridge.dylib" ]]; then
    echo "error: missing ${SHIM_LIBDIR}/libamdmacgpu_metal_bridge.dylib" >&2
    exit 1
fi

# 2. Generate & validate libdrm.pc + libdrm_amdgpu.pc
echo "[2/6] Generating & validating pkg-config files..."
bash "${REPO_ROOT}/tools/gen_libdrm_pc.sh" "${RUST_TARGET}" "${PKGCONFIG_DIR}" "${SHIM_LIBDIR}"
export PKG_CONFIG_PATH="${PKGCONFIG_DIR}:${PKG_CONFIG_PATH:-}"

if command -v pkg-config >/dev/null 2>&1; then
    pkg-config --validate libdrm
    pkg-config --validate libdrm_amdgpu
    echo "  libdrm        : $(pkg-config --modversion libdrm)"
    echo "  libdrm_amdgpu : $(pkg-config --modversion libdrm_amdgpu)"
    echo "  cflags        : $(pkg-config --cflags libdrm_amdgpu)"
    echo "  libs          : $(pkg-config --libs libdrm_amdgpu)"
else
    echo "  note: pkg-config not installed; skipping pkg-config --validate"
fi

# 3. Verify patch files & Meson cross-file exist and are non-empty
echo "[3/6] Verifying Mesa Darwin patches & cross-file..."
for req_file in \
    "${CROSS_FILE}" \
    "${PATCH_DIR}/0001-meson-enable-radv-on-darwin.patch" \
    "${PATCH_DIR}/0002-radv-darwin-winsys-shim.patch"; do
    if [[ ! -s "${req_file}" ]]; then
        echo "error: missing or empty required file: ${req_file}" >&2
        exit 1
    fi
    echo "  OK: ${req_file}"
done

if [[ "${CHECK_ONLY}" -eq 1 ]]; then
    echo "=== --check-only completed cleanly ==="
    exit 0
fi

# 4. Verify Mesa build tools
for tool in git meson ninja python3 pkg-config; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "error: required build tool '${tool}' not found (install via Homebrew: brew install meson ninja pkg-config)" >&2
        exit 1
    fi
done

# 5. Clone & patch pinned Mesa tree
mkdir -p "${WORK_DIR}"
if [[ ! -d "${MESA_SRC}/.git" ]]; then
    echo "[4/6] Cloning Mesa ${MESA_TAG}..."
    git clone --depth 1 --branch "${MESA_TAG}" "${MESA_REPO}" "${MESA_SRC}"
else
    echo "[4/6] Reusing existing Mesa checkout at ${MESA_SRC}..."
fi

echo "[5/6] Applying AMDMacGPU Darwin patches..."
for patch in "${PATCH_DIR}"/*.patch; do
    if git -C "${MESA_SRC}" apply --reverse --check "${patch}" >/dev/null 2>&1; then
        echo "  already applied: $(basename "${patch}")"
    else
        echo "  applying: $(basename "${patch}")"
        git -C "${MESA_SRC}" apply --3way "${patch}" || {
            echo "error: failed to apply $(basename "${patch}") cleanly against ${MESA_TAG}" >&2
            exit 1
        }
    fi
done

# 6. Configure & compile RADV + ACO (without LLVM, OpenGL, X11, or Wayland)
echo "[6/6] Configuring & building Mesa RADV via Meson + Ninja..."
MESON_ARGS=(
    setup "${MESA_BUILD}" "${MESA_SRC}"
    --prefix="${MESA_INSTALL}"
    --buildtype=release
    -Dvulkan-drivers=amd
    -Dgallium-drivers=
    -Dplatforms=
    -Dglx=disabled
    -Degl=disabled
    -Dopengl=false
    -Dgles1=disabled
    -Dgles2=disabled
    -Dllvm=disabled
    -Dxmlconfig=disabled
    -Dlibunwind=disabled
    -Dzstd=disabled
    -Dvalgrind=disabled
    -Dvulkan-beta=true
)

if [[ "$(uname -m)" != "${TARGET_ARCH}" && "${TARGET_ARCH}" == "x86_64" ]]; then
    echo "  enabling cross-compilation via ${CROSS_FILE}"
    MESON_ARGS+=(--cross-file "${CROSS_FILE}")
fi

if [[ -d "${MESA_BUILD}" ]]; then
    MESON_ARGS+=(--reconfigure)
fi

meson "${MESON_ARGS[@]}"
ninja -C "${MESA_BUILD}" -j "$(sysctl -n hw.ncpu)"
ninja -C "${MESA_BUILD}" install

# Emit macOS Vulkan Loader ICD JSON pointing to libvulkan_radeon.dylib
ICD_DIR="${MESA_INSTALL}/share/vulkan/icd.d"
RADV_DYLIB="${MESA_INSTALL}/lib/libvulkan_radeon.dylib"
mkdir -p "${ICD_DIR}"
cat > "${ICD_DIR}/radeon_icd.${TARGET_ARCH}.json" <<EOF
{
  "file_format_version": "1.0.0",
  "ICD": {
    "library_path": "${RADV_DYLIB}",
    "api_version": "1.3.280",
    "is_portability_driver": false
  }
}
EOF

echo ""
echo "=== Mesa RADV Darwin build complete ==="
echo "  RADV library : ${RADV_DYLIB}"
echo "  Vulkan ICD   : ${ICD_DIR}/radeon_icd.${TARGET_ARCH}.json"
echo ""
echo "Test enumeration on macOS (requires Homebrew vulkan-loader + vulkan-tools):"
echo "  DYLD_LIBRARY_PATH=\"${SHIM_LIBDIR}\" \\"
echo "  VK_ICD_FILENAMES=\"${ICD_DIR}/radeon_icd.${TARGET_ARCH}.json\" \\"
echo "  RADV_DEBUG=info vulkaninfo --summary"
