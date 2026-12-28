# AMDMacGPU

Open-source x86_64 macOS graphics bring-up stack, decoupled `IOFramebuffer` kext, Darwin `libdrm_amdgpu` winsys shim, Mesa RADV Darwin build system, and `/Library/GPUBundles` Metal-on-Vulkan bundle for unsupported AMD Radeon GPUs and APUs on Hackintosh systems.

> **Project Status: Milestones M0 – M4B & M5A – M5D Complete (Experimental Bring-Up)**
> The repository currently implements staged PCI/BAR/MMIO/IP-Discovery bring-up, read-only SMN/PSP/SMU firmware telemetry, a safe VRAM & GART BO allocator with `IOConnectMapMemory64` mapping, a GART-backed GFX0 PM4 command ring & 64-bit fence tracker, a decoupled `AMDMacGPUFB.kext` (`IOFramebuffer`) with DCN OTG0/HUBP0 & DP AUX EDID probing + 16-mode reporting, a `libdrm`/`libdrm_amdgpu`-compatible Darwin winsys shim (`2.4.133`), a Mesa 26.2.x RADV Darwin cross-build & patch pipeline, and `AMDMacGPUMetal.bundle` + `libAMDMacGPUMetalHook.dylib` with `MTLComputePipelineState`, `MTLComputeCommandEncoder`, `metal2vulkan` AIR-to-SPIR-V compilation, and dynamic Vulkan 1.3 compute dispatch. Full desktop rendering requires completing live DCN mode-setting/flips (M4C) and Metal render pipelines (`MTLTexture`/`MTLRenderCommandEncoder`, M5E).

---

## Architecture

Because macOS ships no shader compiler backend or kernel driver for AMD GPUs released after RDNA 2 (and lacks clean support for many mobile APUs), **AMDMacGPU** follows a split kernel/userspace translation stack:

```text
macOS Apps & WindowServer (Metal API + .metallib / AIR Bitcode)
        │  /Library/GPUBundles/AMDMacGPUMetal.bundle  (or DYLD_INSERT_LIBRARIES hook)
        ▼
AMDMacGPUMetal.bundle (Objective-C) ──► Rust metal_runtime + metal2vulkan (AIR → SPIR-V)
        │                                       │
        │  PM4 IB & 64-bit Fence Path           │  Dynamic Vulkan 1.3 Compute Dispatch (opt-in)
        │                                       ▼
        │                       Darwin Mesa RADV + ACO (libvulkan_radeon.dylib)
        │                                       │
        └───────────────┬───────────────────────┘
                        ▼  libdrm / libdrm_amdgpu Darwin Shim (xf86drm.h + amdgpu_darwin_drm.h)
                           IOKit UserClient (AMDGPUBringupUserClient, Selectors 0–8 + MapMemory64)
                        │
        ┌───────────────┴───────────────────────────────────────┐
        ▼                                                       ▼
kext/Bringup (AMDGPUBringup.kext)                kext/Framebuffer (AMDMacGPUFB.kext)
  • OpenCore Boot-KC injectable                    • Installed in /Library/Extensions (Aux/Sys KC)
  • Staged PCI/BAR/MMIO/IP-Discovery               • Links IOGraphicsFamily (IOFramebuffer)
  • Read-only SMN / PSP / SMU probe                • Matches AMDGPUBringup via IORegistry only
  • Safe VRAM + Shadow GART BO allocator           • UEFI GOP inheritance + DCN OTG0/HUBP0 probe
  • GFX0 PM4 Ring + WB Fence + BAR2 DB             • DP I2C-over-AUX EDID + 16-mode table + DDC
        │                                                       │
        └───────────────────────────┬───────────────────────────┘
                                    ▼
                        AMD Radeon GPU / APU Silicon
```

### Why the Two-Kext Split Matters
`IOGraphicsFamily` resides in the macOS System Kernel Collection, so OpenCore rejects boot-injected kexts that link against it. Keeping **`AMDGPUBringup.kext`** strictly free of `IOGraphicsFamily` allows safe OpenCore Boot-KC injection, while **`AMDMacGPUFB.kext`** links `IOGraphicsFamily` in `/Library/Extensions` and reads hardware geometry (`BAR0`, `BAR5`, `VRAMSizeMB`, `IP_DMU_0_0`) dynamically from `AMDGPUBringup`'s IORegistry properties with zero cross-kext symbol coupling.

---

## Target Hardware Table

PCI IDs currently registered in `kext/Bringup/AMDGPUDeviceTable.hpp`:

| PCI Device ID | Family | Codename / Example Hardware | Type |
|---|---|---|---|
| `0x15E7` | GFX9 | Barcelo / Vega iGPU | APU |
| `0x1638` | GFX9 | Cezanne / Vega iGPU | APU |
| `0x1636` | GFX9 | Renoir / Vega iGPU | APU |
| `0x1681` | RDNA 2 | Rembrandt / Radeon 680M | APU |
| `0x164D` | RDNA 2 | Rembrandt-R / 680M | APU |
| `0x15BF` | RDNA 3 | Phoenix / Radeon 780M | APU |
| `0x747E` | RDNA 3 | Navi 32 / RX 7800 XT | dGPU |
| `0x744C` | RDNA 3 | Navi 31 / RX 7900 XTX | dGPU |
| `0x7550` | RDNA 4 | Navi 48 / RX 9070 XT | dGPU |

Other AMD Display Controllers (`Vendor 0x1002`, PCI Class `0x03`) will still attach for diagnostic telemetry and report as `Unknown AMD GPU` until added to `kKnownDevices`.

---

## Repository Layout

```text
AMDMacGPU/
├── .github/workflows/build.yml                 # CI: 6 C++ tests, kexts, C11/ObjC/Rust tests, shader harness, RADV job
├── kext/
│   ├── Bringup/                                # OpenCore Boot-KC kext (org.amdmacgpu.Bringup)
│   │   ├── AMDGPUDeviceTable.hpp               # PCI IDs, register offsets, UserClient ABI (selectors 0–8)
│   │   ├── AMDGPUIPDiscovery.hpp               # Zero-alloc IP Discovery v2/v3/v4 binary parser
│   │   ├── AMDGPUSmnStatus.hpp                 # NBIF SMN & MP0/MP1 firmware status layout/decoder
│   │   ├── AMDGPUAllocator.hpp                 # Safe VRAM carveout, range allocator, 64-bit GART PTEs
│   │   ├── AMDGPUPm4Ring.hpp                   # PM4 Type-3 circular ring & 64-bit WB fence tracker
│   │   ├── AMDGPUBringup.{hpp,cpp}             # IOService + AMDGPUBringupUserClient implementation
│   │   ├── Info.plist / kmod_info.c / Makefile
│   └── Framebuffer/                            # Decoupled System/Aux KC kext (org.amdmacgpu.Framebuffer)
│       ├── AMDGPUDcnProbe.hpp                  # DMU parser, DCN 2.x–4.0 OTG0/HUBP0 & EDID/16-mode builder
│       ├── AMDGPUDcnAux.hpp                    # DisplayPort I2C-over-AUX 128/256-byte EDID reader
│       ├── AMDMacGPUFB.{hpp,cpp}               # IOFramebuffer subclass (GOP inheritance, DDC, multi-mode)
│       └── Info.plist / kmod_info.c / Makefile
├── patches/
│   └── mesa-radv-darwin/                       # Minimal Mesa 26.2.x Darwin RADV patch set (M5B)
│       ├── 0001-meson-enable-radv-on-darwin.patch
│       └── 0002-radv-darwin-winsys-shim.patch
├── userspace/
│   └── metal-bundle/                           # Rust IOKit/DRM/Metal runtime, CLI, ObjC bundle & shader harness
│       ├── Cargo.toml                          # cdylib + staticlib + rlib + amdgpu-probe + optional air-translate
│       ├── libdrm_darwin.pc.in                 # pkg-config template for libdrm (2.4.133)
│       ├── libdrm_amdgpu_darwin.pc.in          # pkg-config template for libdrm_amdgpu (2.4.133)
│       ├── include/
│       │   ├── amdgpu_darwin_drm.h             # libdrm_amdgpu C ABI header (M5A)
│       │   ├── xf86drm.h                       # xf86drm compatibility facade (M5B)
│       │   ├── libdrm/{amdgpu,amdgpu_drm}.h    # Forwarding headers for Mesa RADV (M5B)
│       │   └── amdmacgpu_metal_bridge.h        # Objective-C <-> Rust Metal runtime C ABI (M5C/M5D)
│       ├── src/
│       │   ├── lib.rs                          # GpuSession, MappedBo (IOConnectMapMemory64) & ABI tests
│       │   ├── drm_shim.rs                     # libdrm + libdrm_amdgpu shim (live IOKit + Navi 32 mock)
│       │   ├── metal_runtime.rs                # Device, Buffer, Queue, CmdBuf, Library, Function, PSO, Encoder
│       │   ├── vk_dispatch.rs                  # SPIR-V OpEntryPoint parser & dynamic Vulkan 1.3 compute dispatch
│       │   └── bin/amdgpu-probe.rs             # Live telemetry, Linux diff, --bo-test & --cs-test CLI
│       ├── bundle/                             # /Library/GPUBundles Objective-C Metal bundle & DYLD hook (M5C/M5D)
│       │   ├── Info.plist
│       │   ├── AMDMacGPUMTLDevice.{h,m}        # MTLDevice..MTLComputeCommandEncoder Objective-C classes
│       │   ├── AMDMacGPUMetalHook.m            # Opt-in DYLD_INSERT_LIBRARIES MTLCreateSystemDefaultDevice hook
│       │   └── Makefile                        # Builds self-contained MH_BUNDLE + libAMDMacGPUMetalHook.dylib
│       └── tests/
│           ├── air_to_spirv.rs                 # Metal → AIR → SPIR-V → spirv-val integration tests
│           └── fixtures/                       # smoke_shaders.metal & radv_vulkan13_profile.json
├── tests/                                      # Host-side C++17, C11, and Objective-C tests (CI verified)
│   ├── ip_discovery_test.cpp
│   ├── smn_status_test.cpp
│   ├── allocator_test.cpp
│   ├── pm4_ring_test.cpp
│   ├── dcn_probe_test.cpp
│   ├── dcn_aux_test.cpp
│   ├── drm_shim_c_test.c                       # C11 xf86drm + libdrm_amdgpu ABI & winsys test
│   └── metal_bundle_objc_test.m                # Dynamic NSBundle load & Metal compute lifecycle test
├── tools/
│   ├── linux_capture.py                        # Read-only Linux amdgpu BAR/IP-Discovery/dmesg capture
│   ├── fetch_amd_fw.sh                         # Local AMD microcode helper (respects LICENSE.amdgpu)
│   ├── install_fb_kext.sh                      # Installs/uninstalls AMDMacGPUFB.kext in /Library/Extensions
│   ├── gen_libdrm_pc.sh                        # Generates libdrm.pc and libdrm_amdgpu.pc
│   ├── build_radv_darwin.sh                    # Builds Mesa RADV (libvulkan_radeon.dylib + ACO) & Vulkan ICD
│   ├── install_metal_bundle.sh                 # Installs/uninstalls AMDMacGPUMetal.bundle in /Library/GPUBundles
│   └── meson/x86_64-apple-darwin.ini           # Meson cross-file for arm64 -> x86_64 Mesa RADV builds
├── LICENSE                                     # MIT License (Copyright 2026 Shahin Sharkar)
└── README.md
```

---

## Building & Running Tests

### Prerequisites
- macOS with Xcode Command Line Tools (`xcrun clang++`, `xcrun -sdk macosx metal`)
- [`acidanthera/MacKernelSDK`](https://github.com/acidanthera/MacKernelSDK)
- Rust toolchain (`cargo`; **Rust 1.98+** required when enabling `--features air-translate`)
- Optional for shader validation: `brew install spirv-tools` (`spirv-val`)
- Optional for Mesa RADV compilation: `brew install meson ninja pkg-config bison flex` and `python3 -m pip install mako pyyaml`

### Local Build & Host Verification

```bash
# 1. Clone MacKernelSDK
git clone [https://github.com/acidanthera/MacKernelSDK.git](https://github.com/acidanthera/MacKernelSDK.git)

# 2. Run all 6 host-side C++17 kernel module unit tests
for t in ip_discovery_test smn_status_test allocator_test pm4_ring_test dcn_probe_test dcn_aux_test; do
  clang++ -std=c++17 -Wall -Wextra -Werror "tests/${t}.cpp" -o "/tmp/${t}"
  "/tmp/${t}"
done

# 3. Build both kexts (x86_64) with symbol audits
make -C kext/Bringup SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"
make -C kext/Framebuffer SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"

# 4. Run Rust ABI/runtime tests and C11 xf86drm + libdrm_amdgpu test (native arch)
cd userspace/metal-bundle
cargo test
cargo build --release --lib
clang -std=c11 -Wall -Wextra -Werror -Iinclude \
  ../../tests/drm_shim_c_test.c \
  target/release/libamdmacgpu_metal_bridge.a \
  -framework IOKit -framework CoreFoundation \
  -o /tmp/drm_shim_c_test
/tmp/drm_shim_c_test
cd ../..

# 5. Build and test AMDMacGPUMetal.bundle + libAMDMacGPUMetalHook.dylib (native arch)
make -C userspace/metal-bundle/bundle \
  ARCH="$(uname -m)" \
  RUST_LIB="$PWD/userspace/metal-bundle/target/release/libamdmacgpu_metal_bridge.a" \
  BUILD_DIR="$PWD/build/metal-bundle-native"
clang -fobjc-arc -Wall -Wextra -Werror tests/metal_bundle_objc_test.m \
  -framework Foundation -framework Metal -o /tmp/metal_bundle_objc_test
/tmp/metal_bundle_objc_test "$PWD/build/metal-bundle-native/AMDMacGPUMetal.bundle"

# 6. Cross-build x86_64 Hackintosh artifacts (CLI, libdrm shim, Metal bundle & hook)
cd userspace/metal-bundle
rustup target add x86_64-apple-darwin
cargo build --release --target x86_64-apple-darwin --lib --bin amdgpu-probe
cd ../..
make -C userspace/metal-bundle/bundle \
  ARCH=x86_64 \
  RUST_LIB="$PWD/userspace/metal-bundle/target/x86_64-apple-darwin/release/libamdmacgpu_metal_bridge.a" \
  BUILD_DIR="$PWD/build/metal-bundle-x86_64"
```

### Offline Metal AIR → Vulkan SPIR-V & Compute Pipeline Tests

```bash
brew install spirv-tools
AMDMACGPU_REQUIRE_SPIRV_VAL=1 cargo test \
  --manifest-path userspace/metal-bundle/Cargo.toml \
  --features air-translate --test air_to_spirv -- --nocapture

# Compile smoke_shaders.metal into a real .metallib and test MTLComputePipelineState + encoder
cargo test \
  --manifest-path userspace/metal-bundle/Cargo.toml \
  --features air-translate --lib metal_runtime::tests -- --nocapture
```

### Building Mesa RADV for x86_64 macOS (Milestone 5B)

```bash
# Quick check of shim, pkg-config files, patches, and Meson cross-file
bash tools/build_radv_darwin.sh --check-only

# Full Mesa 26.2.4 RADV + ACO build (without LLVM/OpenGL/X11/Wayland)
bash tools/build_radv_darwin.sh
```

This outputs `build/mesa-radv/install-x86_64/lib/libvulkan_radeon.dylib` and a Vulkan Loader ICD manifest at `build/mesa-radv/install-x86_64/share/vulkan/icd.d/radeon_icd.x86_64.json`. You can also trigger this build on GitHub Actions via **Actions → Build AMDMacGPU → Run workflow → `build_mesa_radv: true`**.

### GitHub Actions CI
Every push and pull request runs `.github/workflows/build.yml` on `macos-15`:
- **`build` job:** Executes all 6 C++ unit tests, compiles `AMDGPUBringup.kext` and `AMDMacGPUFB.kext`, runs Rust unit/ABI tests, C11 `drm_shim_c_test`, and Objective-C `metal_bundle_objc_test`, cross-compiles all `x86_64` deliverables, validates the Mesa RADV build scaffold (`--check-only`), and uploads 5 artifacts (`AMDGPUBringup-kext`, `AMDMacGPUFB-kext`, `amdgpu-probe-macos-x86_64`, `libdrm-amdgpu-darwin-x86_64`, and `AMDMacGPUMetal-bundle-x86_64`).
- **`shader-harness` job:** Updates stable Rust (`>= 1.98`), installs `spirv-tools`, runs `air_to_spirv` (validating emitted SPIR-V with `spirv-val --target-env vulkan1.3`), and runs `metal_runtime::tests` with `--features air-translate`.
- **`mesa-radv-darwin` job *(manual `workflow_dispatch`)*:** Installs Meson/Ninja/Mako and builds `libvulkan_radeon.dylib` for `x86_64-apple-darwin`.

---

## Full Boot-Arg & Environment Matrix

All kexts, hardware probes, and userspace hooks are **disabled by default** unless explicitly enabled.

### `AMDGPUBringup.kext` Boot-Args (OpenCore Boot KC)

| Boot-Arg | Default | Effect |
|---|---|---|
| `amdgpu_enable=1` | `0` | Required for `AMDGPUBringup` to attach to AMD PCI display devices (`0x1002`, Class `0x03`). |
| `amdgpu_stage=0` | `0` | Read-only PCI config & BAR0/BAR2/BAR5 geometry inspection. |
| `amdgpu_stage=1` | — | Maps BAR5 MMIO and reads `RCC_CONFIG_MEMSIZE` (`0x0DE3`) to report VRAM size. |
| `amdgpu_stage=2` | — | Reads top 64 KiB VRAM TMR (BAR0 direct or automatic `MM_INDEX`/`MM_DATA` fallback) and parses IP Discovery v2/v3/v4 tables. |
| `amdgpu_stage=3` | — | Read-only MP0 (PSP) & MP1 (SMU) MMIO + NBIF SMN (`PCIE_INDEX2`/`DATA2`) firmware status probe. |
| `amdgpu_stage=4` | — | Initializes safe middle-VRAM carveout (reserves bottom 64 MiB GOP & top 32 MiB TMR) and 128 MiB shadow GART BO allocator. Zero GPU register writes. |
| `amdgpu_stage=5` | — | Allocates GART-backed 64 KiB GFX0 PM4 ring + 4 KiB WB/fence page and enables `kSelectorSubmitCs`/`kSelectorWaitFence` in safe **dry-run/staging mode**. |
| `amdgpu_force_indirect=1` | `0` | Forces `MM_INDEX`/`MM_INDEX_HI`/`MM_DATA` indirect VRAM reading during Stage 2 even when BAR0 covers all of VRAM. |
| `amdgpu_allow_apu_smn=1` | `0` | Opts into BAR5 SMN reads on integrated APUs during Stage 3 (skipped by default on APUs). |
| `amdgpu_ring_hw_doorbell=1` | `0` | Opts into mapping BAR2 and ringing the 64-bit GFX0 hardware doorbell (`WDOORBELL64`) instead of dry-run completion. Use only once CP/GFX registers and `VM_CONTEXT0` are initialized. |

### `AMDMacGPUFB.kext` Boot-Args (`/Library/Extensions` — System/Aux KC)

| Boot-Arg | Default | Effect |
|---|---|---|
| `amdgpu_fb_enable=1` | `0` | Required for `AMDMacGPUFB` (`IOFramebuffer`) to attach to `AMDGPUBringup`. Inherits active UEFI GOP `PE_Video` geometry safely. |
| `amdgpu_fb_dcn_probe=1` | `0` | Enables strictly read-only BAR5 DCN OTG0/HUBP0 timing and primary scanout surface address probing (DCN 2.x, 3.0, 3.1, 3.2, 4.0). |
| `amdgpu_fb_edid_probe=1` | `0` | Enables DCN DisplayPort I2C-over-AUX 128/256-byte EDID probing (only if no passive `AAPL,EDID`/`EDID` property is injected in IORegistry). |
| `amdgpu_fb_aux_idx=N` | *(scan all)* | Restricts AUX EDID probing to a single `DP_AUXn` channel index (`0` to `auxCount - 1`). |
| `amdgpu_fb_aux_base=0xHEX` | `0x0` | Overrides the DMU segment 2 base dword offset used when locating `DP_AUXn` registers. |
| `amdgpu_fb_allow_soft_modeset=1` | `0` | Allows `setDisplayMode()` to switch mode IDs for EDID modes `<=` GOP width/height without CRTC reprogramming; otherwise locks `setDisplayMode()` to Mode 1 (safe GOP). |

### Userspace Runtime Environment Variables (Milestones 5A–5D)

| Environment Variable | Default | Effect |
|---|---|---|
| `AMDMACGPU_DARWIN_MOCK=1` | `0` | Routes `drm_shim`, `xf86drm`, and `AMDMacGPUMetal.bundle` through the in-memory Navi 32 mock backend (no kext required). |
| `AMDMACGPU_MTL_INTERPOSE=1` | `0` | Activates `MTLCreateSystemDefaultDevice` and `MTLCopyAllDevices` interception inside `libAMDMacGPUMetalHook.dylib` when loaded via `DYLD_INSERT_LIBRARIES`. |
| `AMDMACGPU_VK_DISPATCH=1` | `0` | Enables live Vulkan 1.3 compute execution inside `AMDMacGPUMTLCommandBuffer.commit` when pipelines carry compiled SPIR-V (`--features air-translate`). |
| `AMDMACGPU_VK_DRIVER_PATH` | *(auto)* | Explicit path to `libvulkan.1.dylib` or `libvulkan_radeon.dylib` for `vk_dispatch.rs` `dlopen()` lookup. |
| `AMDMACGPU_VK_PROFILE` | *(bundled RADV JSON)* | Overrides the Khronos Vulkan 1.3 profile JSON used by `metal2vulkan` during compute/render pipeline compilation. |
| `VK_ICD_FILENAMES` | *(unset)* | Standard Vulkan Loader ICD manifest path pointing to `radeon_icd.x86_64.json`. |
| `AMDMACGPU_REQUIRE_SPIRV_VAL=1` | `0` | Causes `air_to_spirv` tests to fail if external `spirv-val` is missing rather than skipping validation. |

---

## Safe Installation & Testing Workflow

### 1. Capture Ground Truth on Linux
```bash
python3 tools/linux_capture.py
# Produces amdgpu_linux_capture.json
```

### 2. Install `AMDGPUBringup.kext` in OpenCore (Boot KC)
1. Keep a **clean recovery OpenCore USB stick** without `AMDGPUBringup.kext` and enable **SSH (`Remote Login`)** on macOS.
2. Add **only** `AMDGPUBringup.kext` to OpenCore `config.plist` (`Kernel -> Add`) and disable conflicting AMD graphics patching kexts on your test EFI entry.
3. Step up `amdgpu_stage` incrementally (`0` → `1` → `2` → `3` → `4` → `5`):
   ```text
   -v keepsyms=1 debug=0x100 amdgpu_enable=1 amdgpu_stage=5
   ```
4. Verify in Terminal or over SSH:
   ```bash
   kextstat | grep amdmacgpu
   ioreg -rn AMDGPUBringup -l
   ```

### 3. Install & Test `AMDMacGPUFB.kext` (Outside OpenCore Boot KC)
**Do NOT add `AMDMacGPUFB.kext` to OpenCore `Kernel -> Add`.** Install it into `/Library/Extensions`:

```bash
chmod +x tools/install_fb_kext.sh
./tools/install_fb_kext.sh build/AMDMacGPUFB.kext

# Dynamically test-load without rebuilding Auxiliary KC (requires SIP disabled)
sudo kmutil load -p /Library/Extensions/AMDMacGPUFB.kext
ioreg -rn AMDMacGPUFB -l
```

Boot-arg progression for `AMDMacGPUFB.kext`:
- **Stage 4A (GOP inheritance only):** `amdgpu_enable=1 amdgpu_stage=5 amdgpu_fb_enable=1`
- **Stage 4B (DCN OTG0/HUBP0 + DP AUX EDID + multi-mode):** `... amdgpu_fb_dcn_probe=1 amdgpu_fb_edid_probe=1`

Rollback: `./tools/install_fb_kext.sh --uninstall`

### 4. Test `AMDMacGPUMetal.bundle` & Per-App Metal Interposer (Milestones 5C–5D)
Before installing system-wide, test individual Metal binaries safely via `libAMDMacGPUMetalHook.dylib` (leaves `WindowServer` untouched):

```bash
# Per-app test against live AMDGPUBringupUserClient (or add AMDMACGPU_DARWIN_MOCK=1 offline)
AMDMACGPU_MTL_INTERPOSE=1 \
DYLD_INSERT_LIBRARIES="$PWD/build/metal-bundle-x86_64/libAMDMacGPUMetalHook.dylib" \
/path/to/your_metal_test_binary

# With compiled SPIR-V (--features air-translate) + Mesa RADV Vulkan 1.3 compute dispatch
AMDMACGPU_MTL_INTERPOSE=1 \
AMDMACGPU_VK_DISPATCH=1 \
VK_ICD_FILENAMES="$PWD/build/mesa-radv/install-x86_64/share/vulkan/icd.d/radeon_icd.x86_64.json" \
DYLD_INSERT_LIBRARIES="$PWD/build/metal-bundle-x86_64/libAMDMacGPUMetalHook.dylib" \
/path/to/your_metal_compute_binary
```

To install the bundle into `/Library/GPUBundles`:
```bash
chmod +x tools/install_metal_bundle.sh
./tools/install_metal_bundle.sh build/metal-bundle-x86_64/AMDMacGPUMetal.bundle
# Rollback: ./tools/install_metal_bundle.sh --uninstall
```

---

## `amdgpu-probe` CLI Reference

| Flag | Description |
|---|---|
| *(no flags)* | Prints live PCI/BAR telemetry, IP Discovery table, PSP/SMU firmware status, Stage 4 VRAM/GART allocator stats, and Stage 5 PM4 ring stats. |
| `--diff <FILE>` | Diffs live macOS PCI IDs, BAR sizes/bases, VRAM size, and parsed IP Discovery blocks against `amdgpu_linux_capture.json`, plus prints Linux `dmesg` PSP/SMU reference lines. |
| `--gpu-index <N>` | Selects a specific GPU index in `amdgpu_linux_capture.json` (default: auto-matches PCI Device ID). |
| `--bo-test` | Live Stage 4 test: allocates a 64 KiB GART BO, maps via `IOConnectMapMemory64`, verifies 16-page read/write patterns & shadow GART PTE accounting, tests safe-VRAM BO allocation, and confirms zero leaks. |
| `--cs-test` | Live Stage 5 test: submits NOP + `WRITE_DATA` and 4-dword IB + `RELEASE_MEM` packets on GFX0, waits via `kSelectorWaitFence`, verifies 8-dword ring alignment, and confirms zero leaks. |
| `--json` | Serializes the full `ProbeSnapshot` (`gpu_info`, `ip_discovery`, `fw_status`, `mem_stats`, `ring_stats`) as pretty JSON. |
| `--from-json <FILE>` | Loads a saved macOS JSON snapshot for offline `--diff` debugging. |

```bash
./amdgpu-probe --diff amdgpu_linux_capture.json
./amdgpu-probe --bo-test --cs-test
./amdgpu-probe --json > macos_probe.json
```

---

## `AMDGPUBringupUserClient` Selector ABI

Compile-time ABI-locked via `static_assert` in `AMDGPUDeviceTable.hpp` and offset/size unit tests in `userspace/metal-bundle/src/lib.rs`.

| Selector | Name | Input Struct | Output Struct | Notes |
|---|---|---|---|---|
| `0` | `kSelectorGetGpuInfo` | — | `AMDGpuInfoOut` (72 B) | PCI IDs, BAR0/2/5 geometry, VRAM MB, IP Discovery magic |
| `1` | `kSelectorAllocBo` | `AMDGpuAllocBoIn` (16 B) | `AMDGpuAllocBoOut` (40 B) | Client-owned GART or safe-VRAM BO; mappable via `IOConnectMapMemory64` |
| `2` | `kSelectorSubmitCs` | `AMDGpuSubmitCsIn` (24 B) | `AMDGpuSubmitCsOut` (32 B) | Emits `INDIRECT_BUFFER`/`NOP` + `WRITE_DATA`/`RELEASE_MEM` on GFX0 ring |
| `3` | `kSelectorGetIpBlocks` | `AMDGpuIpBlocksIn` (8 B) | `AMDGpuIpBlocksOut` (3104 B) | Paginated (48 blocks/call, `< 4096 B` IOKit inline limit) |
| `4` | `kSelectorGetFwStatus` | — | `AMDGpuFwStatusOut` (72 B) | Resolved NBIF/MP0/MP1 bases, raw C2PMSG/SMN reads & decoded flags |
| `5` | `kSelectorFreeBo` | `AMDGpuFreeBoIn` (8 B) | — | Frees client-owned BO & clears shadow GART PTEs |
| `6` | `kSelectorGetMemStats` | — | `AMDGpuMemStatsOut` (72 B) | Safe VRAM arena, GART aperture, active BO & PTE counts |
| `7` | `kSelectorWaitFence` | `AMDGpuWaitFenceIn` (16 B) | `AMDGpuWaitFenceOut` (24 B) | Polls WB 64-bit fence slot up to `timeoutMs` (capped at 5000 ms) |
| `8` | `kSelectorGetRingStats` | — | `AMDGpuRingStatsOut` (80 B) | Ring mode, GPU/phys addresses, `wptr`/`rptr`, submitted/completed fences |

---

## Roadmap

- [x] **M0:** Safe PCI/BAR probe, `RCC_CONFIG_MEMSIZE`, IP Discovery magic, IORegistry telemetry, `kSelectorGetGpuInfo`, CI pipeline.
- [x] **M1A:** `MM_INDEX`/`MM_DATA` indirect VRAM fallback, full IP Discovery v2/v3/v4 parser, paginated `kSelectorGetIpBlocks`, `amdgpu-probe --diff`, and `metal2vulkan` + `spirv-val` AIR-to-SPIR-V CI harness.
- [x] **M1B:** Read-only NBIF SMN reader (`PCIE_INDEX2`/`PCIE_DATA2`), MP0 (PSP) & MP1 (SMU) firmware status probe, `kSelectorGetFwStatus`.
- [x] **M2:** Safe VRAM carveout & coalescing range allocator, 128 MiB GART + 256 KiB shadow PTE table, `AllocBo`/`FreeBo`/`GetMemStats`, `IOConnectMapMemory64` mapping, per-client leak cleanup, and `--bo-test`.
- [x] **M3:** GART-backed 64 KiB GFX0 PM4 ring + 4 KiB WB fence page, PM4 Type-3 builders (`NOP`, `IB`, `WRITE_DATA`, `RELEASE_MEM`), opt-in BAR2 64-bit doorbell, `SubmitCs`/`WaitFence`/`GetRingStats`, and `--cs-test`.
- [x] **M4A:** Separate `AMDMacGPUFB.kext` (`IOFramebuffer`) decoupled from OpenCore Boot KC, UEFI GOP inheritance, opt-in read-only DCN 2.x–4.0 OTG0/HUBP0 probe, and `install_fb_kext.sh`.
- [x] **M4B:** Passive IORegistry EDID loader, DCN DisplayPort I2C-over-AUX 128/256-byte EDID reader, native `hasDDCConnect`/`getDDCBlock`, and deduplicated 16-mode table anchored by Mode 1 (GOP).
- [x] **M5A:** Darwin `libdrm_amdgpu` winsys transport shim (`amdgpu_darwin_drm.h`, `drm_shim.rs`) with live IOKit + Navi 32 mock backend and C11 integration test.
- [x] **M5B:** `xf86drm.h` & `libdrm/*` compatibility headers, `libdrm.pc` + `libdrm_amdgpu.pc` (`2.4.133`), Mesa 26.2.x Darwin patches, `x86_64` Meson cross-file, and `build_radv_darwin.sh` + ICD manifest generation.
- [x] **M5C:** Self-contained `/Library/GPUBundles/AMDMacGPUMetal.bundle` (`AMDMacGPUMTLDevice`, `Buffer`, `CommandQueue`, `CommandBuffer`, `Library`), opt-in `libAMDMacGPUMetalHook.dylib` interposer, `install_metal_bundle.sh`, and dynamic `NSBundle` Objective-C test.
- [x] **M5D:** `MTLFunction`, `MTLComputePipelineState`, `MTLComputeCommandEncoder`, `metal2vulkan` AIR-to-SPIR-V compute pipeline compilation, PM4 compute IB staging, and zero-crate dynamic Vulkan 1.3 compute dispatcher (`vk_dispatch.rs`).
- [ ] **M4C:** Live DCN CRTC/DCCG mode-setting, page flips, and hardware cursor plane programming.
- [ ] **M5E:** `MTLTexture`, `MTLRenderPipelineState`, `MTLRenderCommandEncoder`, IOSurface scanout bridging, and `WindowServer` compositing.

---

## Third-Party Software & Firmware Notice

- **AMD GPU Firmware:** Proprietary AMD microcode binaries are **not** committed to this repository. Use `tools/fetch_amd_fw.sh` to fetch required firmware locally from `linux-firmware` under `LICENSE.amdgpu`.
- **`metal2vulkan` / `metal2vulkan-runtime`:** Licensed under **LGPL-3.0**. Kept strictly behind optional Cargo features (`air-translate`, `vulkan-runtime`) so the default `amdgpu-probe` binary, `libdrm_amdgpu` shim, and default `AMDMacGPUMetal.bundle` build remain MIT-only.
- **Mesa RADV:** Cloned and built locally via `tools/build_radv_darwin.sh` under Mesa's MIT license terms; only the minimal AMDMacGPU Darwin patch set is stored in `patches/mesa-radv-darwin/`.
- **MacKernelSDK:** Used at build time under its respective BSD/MIT license terms.

---

## License

Copyright © 2026 **Shahin Sharkar**.
Released under the [MIT License](LICENSE).