#!/usr/bin/env bash
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

set -euo pipefail

KEXT_SRC="${1:-build/AMDMacGPUFB.kext}"
DEST="/Library/Extensions/AMDMacGPUFB.kext"

if [[ "${1:-}" == "--uninstall" ]]; then
    echo "Removing ${DEST}..."
    sudo kextunload -b org.amdmacgpu.Framebuffer 2>/dev/null || true
    sudo rm -rf "${DEST}"
    echo "Done. Reboot or rebuild Auxiliary KC if previously staged."
    exit 0
fi

if [[ ! -d "${KEXT_SRC}" ]]; then
    echo "error: ${KEXT_SRC} not found. Build it first with:"
    echo "  make -C kext/Framebuffer SDK=\"\$PWD/MacKernelSDK\" BUILD_DIR=\"\$PWD/build\""
    exit 1
fi

echo "Installing ${KEXT_SRC} -> ${DEST} (decoupled from OpenCore Boot KC)..."
sudo rm -rf "${DEST}"
sudo cp -R "${KEXT_SRC}" "${DEST}"
sudo chown -R root:wheel "${DEST}"
sudo chmod -R 755 "${DEST}"
sudo find "${DEST}" -type f -exec chmod 644 {} +
sudo chmod 755 "${DEST}/Contents/MacOS/AMDMacGPUFB"

echo ""
echo "Installed cleanly. To test dynamically without rebuilding Aux KC (requires SIP disabled):"
echo "  sudo kmutil load -p ${DEST}"
echo "  ioreg -rn AMDMacGPUFB -l"
echo ""
echo "Boot-arg progression:"
echo "  Stage 4A (GOP only)            : amdgpu_enable=1 amdgpu_stage=2 amdgpu_fb_enable=1"
echo "  Stage 4B (DCN + AUX EDID)      : ... amdgpu_fb_dcn_probe=1 amdgpu_fb_edid_probe=1"
echo "  Stage 4C (dry-run flip check)  : ... amdgpu_fb_flip_selftest=1"
echo "  Stage 4C (live opt-in writes)  : ... amdgpu_fb_dcn_flip_enable=1 amdgpu_fb_dcn_modeset=1"
echo "  Optional offset overrides      : amdgpu_fb_otg_lock_off=0xHEX amdgpu_fb_flip_ctrl_off=0xHEX"