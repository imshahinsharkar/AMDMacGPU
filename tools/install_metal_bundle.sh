#!/usr/bin/env bash
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

set -euo pipefail

BUNDLE_SRC="${1:-build/metal-bundle-x86_64/AMDMacGPUMetal.bundle}"
DEST="/Library/GPUBundles/AMDMacGPUMetal.bundle"

if [[ "${1:-}" == "--uninstall" ]]; then
    echo "Removing ${DEST}..."
    sudo rm -rf "${DEST}"
    echo "Done."
    exit 0
fi

if [[ ! -d "${BUNDLE_SRC}" ]]; then
    echo "error: ${BUNDLE_SRC} not found. Build it first with:"
    echo "  make -C userspace/metal-bundle/bundle ARCH=x86_64 \\"
    echo "    RUST_LIB=\"\$PWD/userspace/metal-bundle/target/x86_64-apple-darwin/release/libamdmacgpu_metal_bridge.a\""
    exit 1
fi

echo "Installing ${BUNDLE_SRC} -> ${DEST}..."
sudo mkdir -p /Library/GPUBundles
sudo rm -rf "${DEST}"
sudo cp -R "${BUNDLE_SRC}" "${DEST}"
sudo chown -R root:wheel "${DEST}"
sudo chmod -R 755 "${DEST}"
sudo find "${DEST}" -type f -exec chmod 644 {} +
sudo chmod 755 "${DEST}/Contents/MacOS/AMDMacGPUMetal"

echo ""
echo "Installed cleanly into /Library/GPUBundles."
echo ""
echo "Safe per-app interpose test (does not affect WindowServer):"
echo "  AMDMACGPU_MTL_INTERPOSE=1 \\"
echo "  DYLD_INSERT_LIBRARIES=\"\$PWD/build/metal-bundle-x86_64/libAMDMacGPUMetalHook.dylib\" \\"
echo "  /path/to/your_metal_test_binary"
