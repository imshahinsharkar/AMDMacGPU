# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

#!/usr/bin/env bash
set -euo pipefail

# Usage: ./tools/fetch_amd_fw.sh green_sardine  (or navi32 / navi48 / yellow_carp)
PREFIX="${1:?Pass AMD firmware family prefix, e.g. green_sardine, yellow_carp, or psp_13_0_10}"
OUT_DIR="third_party/firmware/${PREFIX}"
mkdir -p "${OUT_DIR}"

BASE="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain"
curl -fsSL "${BASE}/LICENSE.amdgpu" -o "third_party/firmware/LICENSE.amdgpu"

echo "Fetched LICENSE.amdgpu into third_party/firmware/."
echo "Next: list exact filenames from amdgpu_linux_capture.json (amdgpu_dmesg) and download them from:"
echo "  ${BASE}/amdgpu/<filename>.bin -> ${OUT_DIR}/"
