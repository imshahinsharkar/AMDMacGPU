#!/usr/bin/env bash
set -euo pipefail

export PATH="/opt/local/bin:/opt/local/sbin:/opt/homebrew/bin:/usr/local/bin:${PATH}"

CHECK_ONLY=0
case "${1:-}" in
  "") ;;
  --check-only) CHECK_ONLY=1 ;;
  -h|--help)
    echo "usage: $0 [--check-only]"
    echo "  --check-only  validate tools, patch files and cross-file, then stop before cloning Mesa"
    exit 0 ;;
  *) echo "error: unknown argument '$1' (try --help)" >&2; exit 2 ;;
esac

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MESA_TAG="${MESA_TAG:-mesa-26.2.4}"
MESA_REPO_URL="${MESA_REPO_URL:-https://gitlab.freedesktop.org/mesa/mesa.git}"
TARGET_ARCH="${TARGET_ARCH:-x86_64}"
HOST_ARCH="$(uname -m)"
WORK_DIR="${WORK_DIR:-${REPO_ROOT}/build/mesa-radv}"
MESA_DIR="${WORK_DIR}/mesa"
BUILD_DIR="${WORK_DIR}/build-darwin"
PKGCONFIG_DIR="${WORK_DIR}/pkgconfig"
METAL_BUNDLE_DIR="${REPO_ROOT}/userspace/metal-bundle"
PATCH_DIR="${REPO_ROOT}/patches/mesa-radv-darwin"
CROSS_FILE="${REPO_ROOT}/tools/meson/${TARGET_ARCH}-apple-darwin.ini"

# Apply every patch in the series, in lexical order (0001, 0002, ...).
# Previously only 0001 and 0002 were applied, silently skipping 0003 and 0004.

echo "=== AMDMacGPU Milestone 5B: Mesa RADV Darwin Builder ==="
echo "MESA_TAG    : ${MESA_TAG}"
echo "MESA_REPO   : ${MESA_REPO_URL}"
echo "TARGET_ARCH : ${TARGET_ARCH} (host=${HOST_ARCH})"
echo "WORK_DIR    : ${WORK_DIR}"

apply_darwin_patch() {
  local patch_file="$1"
  local lf_patch="${WORK_DIR}/$(basename "${patch_file}").lf"

  if [[ ! -s "${patch_file}" ]]; then
    echo "error: missing or empty patch file: ${patch_file}" >&2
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
  echo "git's reason (the hunk that did not match the source):" >&2
  git -C "${MESA_DIR}" apply --check -v --whitespace=nowarn "${lf_patch}" >&2 || true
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
Description: AMDMacGPU Darwin libdrm_amdgpu shim
Version: 2.4.133
Requires: libdrm
Cflags: -I\${includedir} -I\${includedir}/libdrm -DLIBDRM_DARWIN_SHIM=1
Libs: -L\${libdir} -lamdmacgpu_metal_bridge
EOF

echo "[3/6] Verifying Mesa Darwin patches & cross-file..."
for f in "${CROSS_FILE}" "${PATCH_DIR}"/*.patch; do
  if [[ ! -s "${f}" ]]; then
    echo "MISSING or EMPTY: ${f}" >&2
    exit 1
  fi
  echo "OK: ${f}"
done
# Structural check (no repo needed). git apply --stat is too lenient for this, so
# count each hunk's body lines against its @@ header ourselves.
for f in "${PATCH_DIR}"/*.patch; do
  if ! python3 - "${f}" <<'PY'
import re, sys
lines = open(sys.argv[1], encoding="utf-8").read().split("\n")
bad = False
i = 0
while i < len(lines):
    m = re.match(r"^@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", lines[i])
    if not m:
        i += 1
        continue
    want_old = int(m.group(1) or 1)
    want_new = int(m.group(2) or 1)
    i += 1
    old = new = 0
    while i < len(lines) and not lines[i].startswith(("@@", "diff --git", "-- ")):
        l = lines[i]
        if l == "" and i == len(lines) - 1:
            break
        if l.startswith("+"):
            new += 1
        elif l.startswith("-"):
            old += 1
        elif l.startswith("\\"):
            pass
        else:
            old += 1
            new += 1
        i += 1
    if (old, new) != (want_old, want_new):
        print(f"hunk header -{want_old}/+{want_new} but body is -{old}/+{new}")
        bad = True
sys.exit(1 if bad else 0)
PY
  then
    echo "error: malformed patch (hunk header does not match its body): ${f}" >&2
    exit 1
  fi
done
echo "Patch structure OK. Context is only verified against ${MESA_TAG} in step 5."

if [[ "${CHECK_ONLY}" == "1" ]]; then
  echo "--check-only: stopping before the Mesa clone. Nothing was cloned or built past step 3."
  exit 0
fi

# Preflight: fail before the ~108 MB clone if the Mesa build tools are missing.
if [[ "${CHECK_ONLY}" != "1" ]]; then
  missing=()
  for tool in meson ninja; do
    command -v "${tool}" >/dev/null 2>&1 || missing+=("${tool}")
  done
  for mod in mako yaml pycparser; do
    python3 -c "import ${mod}" >/dev/null 2>&1 || missing+=("python3 module '${mod}'")
  done
  if (( ${#missing[@]} > 0 )); then
    echo "error: missing Mesa build prerequisites: ${missing[*]}" >&2
    echo "install them with one of:" >&2
    echo "  brew install meson ninja && pip3 install --user mako pyyaml pycparser" >&2
    echo "  pip3 install --user meson ninja mako pyyaml pycparser" >&2
    exit 1
  fi
fi

echo "[4/6] Cloning upstream Mesa ${MESA_TAG}..."
rm -rf "${MESA_DIR}"
mkdir -p "${WORK_DIR}"
git clone --depth 1 --branch "${MESA_TAG}" "${MESA_REPO_URL}" "${MESA_DIR}"

echo "[5/6] Applying AMDMacGPU Darwin patches..."
git -C "${MESA_DIR}" config user.name "AMDMacGPU CI"
git -C "${MESA_DIR}" config user.email "ci@amdmacgpu.local"
for patch_file in "${PATCH_DIR}"/*.patch; do
  apply_darwin_patch "${patch_file}" || exit 1
done

# Overlay: addrlib's Apple-only header is shipped neither in Mesa's git tree nor
# its release tarballs. tools/mesa-overlay/ supplies it (integer typedefs only).
OVERLAY_DIR="${REPO_ROOT}/tools/mesa-overlay"
if [[ -d "${OVERLAY_DIR}" ]]; then
  while IFS= read -r -d '' overlay_file; do
    rel="${overlay_file#${OVERLAY_DIR}/}"
    mkdir -p "${MESA_DIR}/$(dirname "${rel}")"
    cp "${overlay_file}" "${MESA_DIR}/${rel}"
    echo "Overlay: ${rel}"
  done < <(find "${OVERLAY_DIR}" -type f -print0)
fi

echo "[6/6] Configuring Mesa RADV with Meson..."
export PKG_CONFIG_PATH="${PKGCONFIG_DIR}:${PKG_CONFIG_PATH:-}"
CPPFLAGS="${CPPFLAGS:-} -DLIBDRM_DARWIN_SHIM=1" \
CFLAGS="${CFLAGS:-} -DLIBDRM_DARWIN_SHIM=1" \
CXXFLAGS="${CXXFLAGS:-} -DLIBDRM_DARWIN_SHIM=1" \
meson setup "${BUILD_DIR}" "${MESA_DIR}" \
  --cross-file "${CROSS_FILE}" \
  -Dvulkan-drivers=amd \
  -Dgallium-drivers= \
  -Dplatforms= \
  -Dglx=disabled \
  -Degl=disabled \
  --wipe

ninja -C "${BUILD_DIR}"