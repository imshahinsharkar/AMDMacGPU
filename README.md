<div align="center">

<picture>
  <img alt="AMDMacGPU — Open-Source macOS Graphics Stack for AMD Radeon GPUs" src="docs/assets/banner.png" width="100%" />
</picture>

<br />
<br />

**Open-source `x86_64` macOS graphics bring-up stack, decoupled `IOFramebuffer` kext, Darwin `libdrm_amdgpu` winsys shim, Mesa RADV Darwin build system, and `/Library/GPUBundles` Metal-on-Vulkan runtime for unsupported AMD Radeon GPUs & APUs.**

<p>
  <img src="https://img.shields.io/badge/Platform-macOS%20x86__64-0D1117?style=for-the-badge&logo=apple&logoColor=white" alt="Platform: macOS x86_64" />
  <img src="https://img.shields.io/badge/Target-GFX9%20%7C%20RDNA%202%E2%80%934-ED1C24?style=for-the-badge&logo=amd&logoColor=white" alt="Target: GFX9 and RDNA 2-4" />
  <img src="https://img.shields.io/badge/Milestones-M0%E2%80%93M4B%20%26%20M5A%20%26%20M5C%E2%80%93M5D-2EA043?style=for-the-badge" alt="Milestones M0-M4B, M5A, and M5C-M5D" />
  <img src="https://img.shields.io/badge/Stack-C%2B%2B17%20%E2%80%A2%20Rust%20%E2%80%A2%20Obj--C-1F6FEB?style=for-the-badge" alt="C++17, Rust, Objective-C" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-blue?style=for-the-badge" alt="License: MIT" /></a>
</p>

<p>
  <a href="#-architecture">Architecture</a> •
  <a href="#-target-hardware">Hardware</a> •
  <a href="#-quick-start--build">Build &amp; Tests</a> •
  <a href="#-boot-arg--environment-matrix">Boot-Args</a> •
  <a href="#-installation--safe-testing">Installation</a> •
  <a href="#-amdgpu-probe-cli">CLI</a> •
  <a href="#-roadmap">Roadmap</a>
</p>

</div>

---

> [!NOTE]
> **Experimental Bring-Up Stack (Milestones M0–M4B, M5A, M5C–M5D Complete; M5B In Progress)**
> Every kext, hardware probe, and userspace interposer is **100% dormant by default** until explicitly opted in via boot-args or environment variables. Full desktop rendering requires completing live DCN CRTC mode-setting/flips (**M4C**) and Metal render pipelines (**M5E**).

## ✨ What's Inside

| Layer | Component | Highlights |
|---|---|---|
| **Boot-KC Kext** | `AMDGPUBringup.kext` | Staged PCI/BAR/MMIO probe (`0–5`), `MM_INDEX` indirect VRAM fallback, IP Discovery v2–v4 parser, read-only SMN/PSP/SMU status, safe VRAM/GART BO allocator (`IOConnectMapMemory64`), and GFX0 PM4 ring + 64-bit WB fences. |
| **Display Kext** | `AMDMacGPUFB.kext` | Decoupled `IOFramebuffer` linking `IOGraphicsFamily` outside OpenCore Boot KC; inherits UEFI GOP safely, probes DCN 2.x–4.0 `OTG0`/`HUBP0`, reads 128/256-byte EDID over DP AUX, and exposes a deduplicated 16-mode table + DDC. |
| **Vulkan Winsys** | `libdrm` + Mesa RADV | Drop-in `xf86drm.h` & `libdrm_amdgpu` (`2.4.133`) Darwin shim backed by `AMDGPUBringupUserClient` (plus a Navi 32 CI mock), Mesa 26.2.x Darwin patches, `x86_64` Meson cross-file, and automated `libvulkan_radeon.dylib` + ICD builder. |
| **Metal Bundle** | `AMDMacGPUMetal.bundle` | Self-contained `/Library/GPUBundles` Objective-C + Rust Metal stack (`MTLDevice` through `MTLComputeCommandEncoder`), `metal2vulkan` AIR→SPIR-V compilation, dynamic Vulkan 1.3 compute dispatch, and per-app `DYLD_INSERT_LIBRARIES` hook. |

---

## 🏗 Architecture

Because macOS ships no shader compiler backend or kernel driver for AMD GPUs released after RDNA 2 (and lacks clean support for many mobile APUs), **AMDMacGPU** splits kernel hardware ownership from userspace shader translation:

```mermaid
flowchart TB
    App["macOS Apps & WindowServer<br/>(Metal API + .metallib / AIR Bitcode)"]
    Bundle["AMDMacGPUMetal.bundle (Obj-C)<br/>/Library/GPUBundles or DYLD Hook"]
    Runtime["Rust metal_runtime + metal2vulkan<br/>(AIR → Vulkan 1.3 SPIR-V)"]
    RADV["Darwin Mesa RADV + ACO<br/>(libvulkan_radeon.dylib)"]
    Shim["libdrm / libdrm_amdgpu Darwin Shim<br/>(xf86drm.h · amdgpu_darwin_drm.h · Selectors 0–8)"]
    Bringup["AMDGPUBringup.kext (OpenCore Boot KC)<br/>PCI/BAR · IP Discovery · SMN · VRAM/GART BO · PM4 Ring"]
    FB["AMDMacGPUFB.kext (/Library/Extensions)<br/>IOFramebuffer · GOP · DCN OTG0/HUBP0 · DP AUX EDID"]
    GPU(["AMD Radeon GPU / APU Silicon"])

    App --> Bundle --> Runtime
    Runtime -- "PM4 IB + 64-bit Fences" --> Shim
    Runtime -- "Dynamic Vulkan 1.3 Compute" --> RADV --> Shim
    Shim --> Bringup
    Bringup -. "IORegistry Properties Only<br/>(Zero Symbol Coupling)" .-> FB
    Bringup --> GPU
    FB --> GPU

    style GPU fill:#ED1C24,stroke:#ff6b6b,color:#ffffff
    style Bringup fill:#161B22,stroke:#ED1C24,color:#ffffff
    style FB fill:#161B22,stroke:#58A6FF,color:#ffffff
    style Bundle fill:#161B22,stroke:#A371F7,color:#ffffff
    style Runtime fill:#161B22,stroke:#DEA584,color:#ffffff
    style RADV fill:#161B22,stroke:#F0883E,color:#ffffff
    style Shim fill:#161B22,stroke:#3FB950,color:#ffffff
```

> [!TIP]
> **Why Two Separate Kexts?**
> `IOGraphicsFamily` lives in the macOS System Kernel Collection, so OpenCore rejects boot-injected kexts that link against it. Keeping `AMDGPUBringup.kext` free of `IOGraphicsFamily` guarantees clean OpenCore Boot-KC injection, while `AMDMacGPUFB.kext` loads from `/Library/Extensions` and discovers `BAR0`/`BAR5`/`VRAMSizeMB`/`IP_DMU_0_0` dynamically via IORegistry—with zero cross-kext symbol coupling.

---

## 🎯 Target Hardware

PCI IDs registered in [`kext/Bringup/AMDGPUDeviceTable.hpp`](kext/Bringup/AMDGPUDeviceTable.hpp):

| PCI Device ID | Architecture | Codename / Hardware | Form Factor |
| :---: | :---: | :--- | :---: |
| `0x15E7` | **GFX9** | Barcelo / Vega iGPU | APU |
| `0x1638` | **GFX9** | Cezanne / Vega iGPU | APU |
| `0x1636` | **GFX9** | Renoir / Vega iGPU | APU |
| `0x1681` | **RDNA 2** | Rembrandt / Radeon 680M | APU |
| `0x164D` | **RDNA 2** | Rembrandt-R / Radeon 680M | APU |
| `0x15BF` | **RDNA 3** | Phoenix / Radeon 780M | APU |
| `0x747E` | **RDNA 3** | Navi 32 / RX 7800 XT | dGPU |
| `0x744C` | **RDNA 3** | Navi 31 / RX 7900 XTX | dGPU |
| `0x7550` | **RDNA 4** | Navi 48 / RX 9070 XT | dGPU |
| `0x164C` | **GFX9** | Lucienne / Vega iGPU | APU |
| `0x73DF` | **RDNA 2** | Navi 22 / RX 6700 XT | dGPU |
| `0x7480` | **RDNA 3** | Navi 33 / RX 7600 | dGPU |

<sub>Only the device IDs above are matched by the kext personalities (<code>IOPCIMatch</code> in each <code>Info.plist</code>). To support another AMD GPU, add its ID to <code>kAmddgpuDeviceTable</code> in <code>AMDGPUDeviceTable.hpp</code> and to both <code>IOPCIMatch</code> lists.</sub>

---

## 📂 Repository Layout

<details>
<summary><strong>Click to expand full directory tree</strong></summary>

```text
AMDMacGPU/
├── .github/workflows/build.yml                 # CI: 8 C++ tests, consistency check, kexts, C11/ObjC/Rust tests, shader harness, RADV job
├── docs/assets/banner.png                      # Repository hero banner
├── kext/
│   ├── Bringup/                                # OpenCore Boot-KC kext (org.amdmacgpu.Bringup)
│   │   ├── AMDGPUDeviceTable.hpp               # PCI IDs, register offsets, UserClient ABI (selectors 0–8)
│   │   ├── AMDGPUIPDiscovery.hpp               # Zero-alloc IP Discovery v2/v3/v4 binary parser
│   │   ├── AMDGPUSmnStatus.hpp                 # NBIF SMN & MP0/MP1 firmware status layout/decoder
│   │   ├── AMDGPUAllocator.hpp                 # Safe VRAM carveout, range allocator, 64-bit GART PTEs
│   │   ├── AMDGPUPm4Ring.hpp                   # PM4 Type-3 circular ring & 64-bit WB fence tracker
│   │   ├── AMDGPUBringup.{hpp,cpp}             # IOService + AMDGPUBringupUserClient implementation
│   │   └── Info.plist / kmod_info.c / Makefile
│   └── Framebuffer/                            # Decoupled System/Aux KC kext (org.amdmacgpu.Framebuffer)
│       ├── AMDGPUDcnProbe.hpp                  # DMU parser, DCN 2.x–4.0 OTG0/HUBP0 & EDID/16-mode builder
│       ├── AMDGPUDcnAux.hpp                    # DisplayPort I2C-over-AUX 128/256-byte EDID reader
│       ├── AMDMacGPUFB.{hpp,cpp}               # IOFramebuffer subclass (GOP inheritance, DDC, multi-mode)
│       └── Info.plist / kmod_info.c / Makefile
├── patches/mesa-radv-darwin/                   # Minimal Mesa 26.2.x Darwin RADV patch set (M5B)
│   ├── 0001-meson-enable-radv-on-darwin.patch
│   ├── 0002-radv-darwin-winsys-shim.patch
│   ├── 0003-radv-darwin-fd-cleanup-and-devid.patch
│   └── 0004-radv-darwin-syncobj-and-wsi-stubs.patch
├── userspace/metal-bundle/                     # Rust IOKit/DRM/Metal runtime, CLI, ObjC bundle & shader harness
│   ├── Cargo.toml                              # cdylib + staticlib + rlib + amdgpu-probe + optional air-translate
│   ├── libdrm_darwin.pc.in                     # pkg-config template for libdrm (2.4.133)
│   ├── libdrm_amdgpu_darwin.pc.in              # pkg-config template for libdrm_amdgpu (2.4.133)
│   ├── include/
│   │   ├── amdgpu_darwin_drm.h                 # libdrm_amdgpu C ABI header (M5A)
│   │   ├── xf86drm.h                           # xf86drm compatibility facade (M5B)
│   │   ├── libdrm/{amdgpu,amdgpu_drm}.h        # Forwarding headers for Mesa RADV (M5B)
│   │   └── amdmacgpu_metal_bridge.h            # Objective-C <-> Rust Metal runtime C ABI (M5C/M5D)
│   ├── src/
│   │   ├── lib.rs                              # GpuSession, MappedBo (IOConnectMapMemory64) & ABI tests
│   │   ├── drm_shim.rs                         # libdrm + libdrm_amdgpu shim (live IOKit + Navi 32 mock)
│   │   ├── metal_runtime.rs                    # Device, Buffer, Queue, CmdBuf, Library, Function, PSO, Encoder
│   │   ├── vk_dispatch.rs                      # SPIR-V OpEntryPoint parser & dynamic Vulkan 1.3 compute dispatch
│   │   └── bin/amdgpu-probe.rs                 # Live telemetry, Linux diff, --bo-test & --cs-test CLI
│   ├── bundle/                                 # /Library/GPUBundles Objective-C Metal bundle & DYLD hook
│   │   ├── Info.plist
│   │   ├── AMDMacGPUMTLDevice.{h,m}            # MTLDevice..MTLComputeCommandEncoder Objective-C classes
│   │   ├── AMDMacGPUMetalHook.m                # Opt-in DYLD_INSERT_LIBRARIES MTLCreateSystemDefaultDevice hook
│   │   └── Makefile
│   └── tests/
│       ├── air_to_spirv.rs                     # Metal → AIR → SPIR-V → spirv-val integration tests
│       └── fixtures/                           # smoke_shaders.metal & radv_vulkan13_profile.json
├── tests/                                      # Host-side C++17, C11, and Objective-C unit/integration tests
│   ├── ip_discovery_test.cpp
│   ├── smn_status_test.cpp
│   ├── allocator_test.cpp
│   ├── pm4_ring_test.cpp
│   ├── dcn_probe_test.cpp
│   ├── dcn_aux_test.cpp
│   ├── drm_shim_c_test.c
│   └── metal_bundle_objc_test.m
└── tools/
    ├── linux_capture.py                        # Read-only Linux amdgpu BAR/IP-Discovery/dmesg capture
    ├── fetch_amd_fw.sh                         # Local AMD microcode helper (respects LICENSE.amdgpu)
    ├── install_fb_kext.sh                      # Installs/uninstalls AMDMacGPUFB.kext in /Library/Extensions
    ├── gen_libdrm_pc.sh                        # Generates libdrm.pc and libdrm_amdgpu.pc
    ├── build_radv_darwin.sh                    # Builds Mesa RADV (libvulkan_radeon.dylib + ACO) & Vulkan ICD
    ├── check_consistency.py                    # Read-only repo checks: device IDs, plists, bundle IDs, versions, patch hunks
    ├── install_metal_bundle.sh                 # Installs/uninstalls AMDMacGPUMetal.bundle in /Library/GPUBundles
    └── meson/x86_64-apple-darwin.ini           # Meson cross-file for arm64 -> x86_64 Mesa RADV builds
```

</details>

---

## 🚀 Quick Start & Build

### Prerequisites
- macOS with Xcode Command Line Tools (`xcrun clang++`, `xcrun -sdk macosx metal`)
- [`acidanthera/MacKernelSDK`](https://github.com/acidanthera/MacKernelSDK)
- Rust toolchain (`cargo`; **Rust 1.98+** required for `--features air-translate`)
- *Optional:* `brew install spirv-tools` (for `spirv-val`) · `brew install meson ninja pkg-config bison flex && python3 -m pip install mako pyyaml` (for Mesa RADV)

<details open>
<summary><strong>1. Build Both Kexts, Run All Host Suites & Cross-Build x86_64 Deliverables</strong></summary>

```bash
# Clone MacKernelSDK
git clone https://github.com/acidanthera/MacKernelSDK.git

# Run all 8 host-side C++17 kernel unit tests
for t in ip_discovery_test smn_status_test allocator_test pm4_ring_test hw_init_test dcn_probe_test dcn_aux_test dcn_flip_test; do
  clang++ -std=c++17 -Wall -Wextra -Werror "tests/${t}.cpp" -o "/tmp/${t}"
  "/tmp/${t}"
done

# Build both x86_64 kexts with unresolved-symbol audits
make -C kext/Bringup SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"
make -C kext/Framebuffer SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"

# Run Rust tests + C11 xf86drm/libdrm_amdgpu integration test
cd userspace/metal-bundle
cargo test
cargo build --release --lib
clang -std=c11 -Wall -Wextra -Werror -Iinclude \
  ../../tests/drm_shim_c_test.c \
  target/release/libamdmacgpu_metal_bridge.a \
  -framework IOKit -framework CoreFoundation -o /tmp/drm_shim_c_test
/tmp/drm_shim_c_test
cd ../..

# Build & dynamically test AMDMacGPUMetal.bundle (native arch)
make -C userspace/metal-bundle/bundle \
  ARCH="$(uname -m)" \
  RUST_LIB="$PWD/userspace/metal-bundle/target/release/libamdmacgpu_metal_bridge.a" \
  BUILD_DIR="$PWD/build/metal-bundle-native"
clang -fobjc-arc -Wall -Wextra -Werror tests/metal_bundle_objc_test.m \
  -framework Foundation -framework Metal -o /tmp/metal_bundle_objc_test
/tmp/metal_bundle_objc_test "$PWD/build/metal-bundle-native/AMDMacGPUMetal.bundle"

# Cross-build x86_64 Hackintosh CLI, libdrm shim, Metal bundle & DYLD hook
cd userspace/metal-bundle
rustup target add x86_64-apple-darwin
cargo build --release --target x86_64-apple-darwin --lib --bin amdgpu-probe
cd ../..
make -C userspace/metal-bundle/bundle \
  ARCH=x86_64 \
  RUST_LIB="$PWD/userspace/metal-bundle/target/x86_64-apple-darwin/release/libamdmacgpu_metal_bridge.a" \
  BUILD_DIR="$PWD/build/metal-bundle-x86_64"
```

</details>

<details>
<summary><strong>2. Run Offline Metal AIR → Vulkan SPIR-V & Compute Pipeline Tests</strong></summary>

```bash
brew install spirv-tools

AMDMACGPU_REQUIRE_SPIRV_VAL=1 cargo test \
  --manifest-path userspace/metal-bundle/Cargo.toml \
  --features air-translate --test air_to_spirv -- --nocapture

cargo test \
  --manifest-path userspace/metal-bundle/Cargo.toml \
  --features air-translate --lib metal_runtime::tests -- --nocapture
```

</details>

<details>
<summary><strong>3. Build Mesa RADV (libvulkan_radeon.dylib + ACO) for x86_64 macOS</strong></summary>

```bash
# Read-only repo checks (no SDK, no hardware)
python3 tools/check_consistency.py

# Verify shim, pkg-config files, patch structure & Meson cross-file, then stop (no clone)
bash tools/build_radv_darwin.sh --check-only

# Full Mesa 26.2.4 RADV + ACO build (no LLVM, OpenGL, X11, or Wayland)
bash tools/build_radv_darwin.sh
```

> **Current status:** `--check-only` passes. Patch 0002's three hunks were rewritten against the upstream `mesa-26.2.4` text and checked, but the full build has not been re-run since. The builder prints git's exact reason if a hunk fails. The builder now applies every patch in `patches/mesa-radv-darwin/` (previously only 0001 and 0002 were applied, so 0003 and 0004 were silently skipped). Patch 0005 fixes the `libsync.h` include path. On macOS, `addrlib` needs `addrExtDef.h`, which Mesa does not ship; `tools/mesa-overlay/` supplies the integer typedefs it uses (see CHANGELOG). Step 5 applied the first two patches to `mesa-26.2.4`, and step 6 (Meson configure) passes. The ninja build then reached `u_sync_provider.c`, which needs libdrm syncobj and capability calls the shim did not declare; the shim header now provides them as `-ENOTSUP` stubs. Further missing libdrm symbols may still appear in other Mesa files. The shim's libdrm headers are now the real libdrm 2.4.133 headers (`xf86drm.h`, `xf86drmMode.h`, `libdrm/amdgpu.h`), with `drm.h` / `drm_mode.h` / `amdgpu_drm.h` forwarding to Mesa's `drm-uapi`. The Rust shim exports all 25 functions these declare (syncobj and capability stubs return -ENOTSUP; device enumeration returns -ENODEV; `amdgpu_query_heap_info` reuses the AMDGPU_INFO_MEMORY accounting). Verified by a C ABI check on Linux; the Rust unit tests need Rust 1.77+ and have not been run. The build also needs `meson`, `ninja`, and the Python modules `mako`, `pyyaml`, `pycparser`; the builder checks for them before cloning and prints the install command if any are missing: `brew install meson ninja && pip3 install --user mako pyyaml pycparser`. The patch also assumes `radv_physical_device.c` includes `util/os_drm.h`, which the compile step will confirm.

When it succeeds, it outputs `build/mesa-radv/install-x86_64/lib/libvulkan_radeon.dylib` and `radeon_icd.x86_64.json`. You can also trigger this in GitHub Actions via **Actions → Build AMDMacGPU → Run workflow → `build_mesa_radv: true`**.

</details>

---

## 🎛 Boot-Arg & Environment Matrix

<details open>
<summary><strong>AMDGPUBringup.kext Boot-Args (OpenCore Boot KC)</strong></summary>

| Boot-Arg | Default | Description |
| :--- | :---: | :--- |
| `amdgpu_enable=1` | `0` | Required for `AMDGPUBringup` to attach to AMD PCI display devices (`0x1002`, Class `0x03`). |
| `amdgpu_stage=0` | `0` | Read-only PCI config & BAR0/BAR2/BAR5 geometry inspection. |
| `amdgpu_stage=1` | — | Maps BAR5 MMIO and reads `RCC_CONFIG_MEMSIZE` (`0x0DE3`) for VRAM size. |
| `amdgpu_stage=2` | — | Reads top 64 KiB VRAM TMR (BAR0 direct or automatic `MM_INDEX`/`MM_DATA` fallback) and parses IP Discovery v2–v4. |
| `amdgpu_stage=3` | — | Read-only MP0 (PSP) & MP1 (SMU) MMIO + NBIF SMN (`PCIE_INDEX2`/`DATA2`) firmware probe. |
| `amdgpu_stage=4` | — | Initializes safe middle-VRAM carveout (protects bottom 64 MiB GOP & top 32 MiB TMR) and 128 MiB shadow GART BO allocator. Zero GPU writes. |
| `amdgpu_stage=5` | — | Allocates GART-backed 64 KiB GFX0 PM4 ring + 4 KiB WB fence page and enables `SubmitCs`/`WaitFence` in safe **dry-run mode**. |
| `amdgpu_force_indirect=1` | `0` | Forces `MM_INDEX`/`MM_INDEX_HI`/`MM_DATA` indirect VRAM reads during Stage 2 even on ReBAR systems. |
| `amdgpu_allow_apu_smn=1` | `0` | Opts into BAR5 SMN reads on integrated APUs during Stage 3 (skipped by default on APUs). |
| `amdgpu_ring_hw_doorbell=1` | `0` | Opts into BAR2 64-bit doorbell writes (`WDOORBELL64`) in Stage 5. Enable only after CP/GFX registers and `VM_CONTEXT0` are initialized. |

</details>

<details>
<summary><strong>AMDMacGPUFB.kext Boot-Args (/Library/Extensions — System/Aux KC)</strong></summary>

| Boot-Arg | Default | Description |
| :--- | :---: | :--- |
| `amdgpu_fb_enable=1` | `0` | Required for `AMDMacGPUFB` (`IOFramebuffer`) to attach to `AMDGPUBringup`. Inherits active UEFI GOP `PE_Video` geometry safely. |
| `amdgpu_fb_dcn_probe=1` | `0` | Read-only BAR5 DCN `OTG0`/`HUBP0` timing and primary scanout surface probe (DCN 2.x, 3.0, 3.1, 3.2, 4.0). |
| `amdgpu_fb_edid_probe=1` | `0` | DCN DisplayPort I2C-over-AUX 128/256-byte EDID reader (used only if no passive `AAPL,EDID`/`EDID` property is injected). |
| `amdgpu_fb_aux_idx=N` | *scan all* | Pins AUX EDID probing to a single `DP_AUXn` channel (`0` to `auxCount - 1`). |
| `amdgpu_fb_aux_base=0xHEX` | `0x0` | Overrides the DMU segment 2 base dword offset when locating `DP_AUXn` registers. |
| `amdgpu_fb_allow_soft_modeset=1` | `0` | Permits switching mode IDs for EDID modes `<=` GOP dimensions without CRTC reprogramming; otherwise locks `setDisplayMode` to Mode 1. |

</details>

<details>
<summary><strong>Userspace Runtime Environment Variables (Milestones 5A–5D)</strong></summary>

| Variable | Default | Description |
| :--- | :---: | :--- |
| `AMDMACGPU_DARWIN_MOCK=1` | `0` | Routes `drm_shim`, `xf86drm`, and `AMDMacGPUMetal.bundle` through the in-memory Navi 32 mock backend (no kext required). |
| `AMDMACGPU_MTL_INTERPOSE=1` | `0` | Enables `MTLCreateSystemDefaultDevice` / `MTLCopyAllDevices` interception inside `libAMDMacGPUMetalHook.dylib`. |
| `AMDMACGPU_VK_DISPATCH=1` | `0` | Activates dynamic Vulkan 1.3 compute execution inside `AMDMacGPUMTLCommandBuffer.commit` when pipelines carry compiled SPIR-V. |
| `AMDMACGPU_VK_DRIVER_PATH` | *auto* | Explicit path to `libvulkan.1.dylib` or `libvulkan_radeon.dylib` for `vk_dispatch.rs` `dlopen()`. |
| `AMDMACGPU_VK_PROFILE` | *bundled* | Overrides the Khronos Vulkan 1.3 profile JSON used by `metal2vulkan` during pipeline compilation. |
| `VK_ICD_FILENAMES` | *unset* | Standard Vulkan Loader ICD manifest path pointing to `radeon_icd.x86_64.json`. |
| `AMDMACGPU_REQUIRE_SPIRV_VAL=1` | `0` | Fails `air_to_spirv` tests if `spirv-val` is missing instead of skipping validation. |

</details>

---

## 🛠 Installation & Safe Testing

> [!WARNING]
> Always keep a **clean recovery OpenCore USB stick** without `AMDGPUBringup.kext` and enable **SSH (Remote Login)** before testing kext stages. **Never** add `AMDMacGPUFB.kext` to OpenCore `Kernel -> Add`—it must reside outside Boot KC in `/Library/Extensions`.

1. **Capture Ground Truth on Linux**
   ```bash
   python3 tools/linux_capture.py   # generates amdgpu_linux_capture.json
   ```
2. **Load `AMDGPUBringup.kext` via OpenCore (Boot KC)**
   Step `amdgpu_stage` up from `0` → `5` in `boot-args`:
   ```text
   -v keepsyms=1 debug=0x100 amdgpu_enable=1 amdgpu_stage=5
   ```
   Verify with `kextstat | grep amdmacgpu` and `ioreg -rn AMDGPUBringup -l`.
3. **Install & Test `AMDMacGPUFB.kext` (Outside Boot KC)**
   ```bash
   chmod +x tools/install_fb_kext.sh
   ./tools/install_fb_kext.sh build/AMDMacGPUFB.kext
   sudo kmutil load -p /Library/Extensions/AMDMacGPUFB.kext
   ioreg -rn AMDMacGPUFB -l
   # Rollback anytime: ./tools/install_fb_kext.sh --uninstall
   ```
   Add `amdgpu_fb_enable=1` (Stage 4A GOP) and optionally `amdgpu_fb_dcn_probe=1 amdgpu_fb_edid_probe=1` (Stage 4B DCN + DP AUX EDID).
4. **Test `AMDMacGPUMetal.bundle` Per-App (Safe Interposer)**
   ```bash
   AMDMACGPU_MTL_INTERPOSE=1 \
   AMDMACGPU_VK_DISPATCH=1 \
   VK_ICD_FILENAMES="$PWD/build/mesa-radv/install-x86_64/share/vulkan/icd.d/radeon_icd.x86_64.json" \
   DYLD_INSERT_LIBRARIES="$PWD/build/metal-bundle-x86_64/libAMDMacGPUMetalHook.dylib" \
   /path/to/your_metal_compute_binary
   ```
   To install system-wide into `/Library/GPUBundles`:
   ```bash
   chmod +x tools/install_metal_bundle.sh
   ./tools/install_metal_bundle.sh build/metal-bundle-x86_64/AMDMacGPUMetal.bundle
   # Rollback anytime: ./tools/install_metal_bundle.sh --uninstall
   ```

---

## 🔍 `amdgpu-probe` CLI

```bash
# Live telemetry + diff against Linux ground-truth capture
./amdgpu-probe --diff amdgpu_linux_capture.json

# Run Milestone 2 BO allocator & Milestone 3 PM4 ring smoke tests
./amdgpu-probe --bo-test --cs-test

# Export full JSON snapshot for bug reports or offline diffing
./amdgpu-probe --json > macos_probe.json
```

<details>
<summary><strong>All CLI Flags & UserClient Selector ABI (Selectors 0–8)</strong></summary>

### CLI Flags

| Flag | Description |
| :--- | :--- |
| *(none)* | Prints live PCI/BAR, IP Discovery, PSP/SMU firmware, Stage 4 VRAM/GART, and Stage 5 PM4 ring telemetry. |
| `--diff <FILE>` | Diffs macOS PCI IDs, BAR geometry, VRAM size, and parsed IP Discovery blocks vs. `amdgpu_linux_capture.json` + prints Linux `dmesg` PSP/SMU reference lines. |
| `--gpu-index <N>` | Selects GPU index in Linux capture (default: auto-matches PCI Device ID). |
| `--bo-test` | Allocates a 64 KiB GART BO, maps via `IOConnectMapMemory64`, verifies 16-page R/W patterns & GART PTEs, tests safe-VRAM BO, and verifies zero leaks. |
| `--cs-test` | Submits NOP + `WRITE_DATA` and 4-dword IB + `RELEASE_MEM` on GFX0, waits via `kSelectorWaitFence`, checks 8-dword ring alignment, and verifies zero leaks. |
| `--json` | Serializes `ProbeSnapshot` (`gpu_info`, `ip_discovery`, `fw_status`, `mem_stats`, `ring_stats`) as JSON. |
| `--from-json <FILE>` | Loads a saved macOS JSON snapshot for offline `--diff` runs. |

### `AMDGPUBringupUserClient` Selector ABI

Compile-time locked via `static_assert` in [`AMDGPUDeviceTable.hpp`](kext/Bringup/AMDGPUDeviceTable.hpp) and Rust offset tests in [`lib.rs`](userspace/metal-bundle/src/lib.rs).

| Selector | Name | Input | Output | Purpose |
| :---: | :--- | :--- | :--- | :--- |
| `0` | `kSelectorGetGpuInfo` | — | `AMDGpuInfoOut` (72 B) | PCI IDs, BAR0/2/5 geometry, VRAM MB, IP Discovery magic |
| `1` | `kSelectorAllocBo` | `AMDGpuAllocBoIn` (16 B) | `AMDGpuAllocBoOut` (40 B) | Client-owned GART or safe-VRAM BO (`IOConnectMapMemory64` mappable) |
| `2` | `kSelectorSubmitCs` | `AMDGpuSubmitCsIn` (24 B) | `AMDGpuSubmitCsOut` (32 B) | Emits `INDIRECT_BUFFER`/`NOP` + `WRITE_DATA`/`RELEASE_MEM` on GFX0 |
| `3` | `kSelectorGetIpBlocks` | `AMDGpuIpBlocksIn` (8 B) | `AMDGpuIpBlocksOut` (3104 B) | Paginated IP Discovery (48 blocks/call, `< 4096 B` IOKit inline cap) |
| `4` | `kSelectorGetFwStatus` | — | `AMDGpuFwStatusOut` (96 B) | NBIF/MP0/MP1 bases, raw C2PMSG/SMN reads & decoded flags |
| `5` | `kSelectorFreeBo` | `AMDGpuFreeBoIn` (8 B) | — | Frees client-owned BO & clears shadow GART PTEs |
| `6` | `kSelectorGetMemStats` | — | `AMDGpuMemStatsOut` (80 B) | Safe VRAM arena, GART aperture, active BO & PTE counts |
| `7` | `kSelectorWaitFence` | `AMDGpuWaitFenceIn` (16 B) | `AMDGpuWaitFenceOut` (24 B) | Polls WB 64-bit fence slot up to `timeoutMs` (capped at 5000 ms) |
| `8` | `kSelectorGetRingStats` | — | `AMDGpuRingStatsOut` (80 B) | Ring mode, GPU/phys addresses, `wptr`/`rptr`, fences |

</details>

---

## 🗺 Roadmap

| Milestone | Scope | Status |
| :---: | :--- | :---: |
| **M0** | Safe PCI/BAR probe, `RCC_CONFIG_MEMSIZE`, IP Discovery magic, `kSelectorGetGpuInfo`, CI pipeline | ✅ Done |
| **M1A** | `MM_INDEX`/`MM_DATA` indirect VRAM reader, IP Discovery v2–v4 parser, `GetIpBlocks`, `--diff`, `metal2vulkan` + `spirv-val` CI | ✅ Done |
| **M1B** | Read-only NBIF SMN reader (`PCIE_INDEX2`/`DATA2`), MP0 (PSP) & MP1 (SMU) status probe, `GetFwStatus` | ✅ Done |
| **M2** | Safe VRAM carveout & range allocator, 128 MiB GART + 256 KiB shadow PTE table, `IOConnectMapMemory64`, `--bo-test` | ✅ Done |
| **M3** | 64 KiB GFX0 PM4 ring + 4 KiB WB fence page, PM4 builders, opt-in BAR2 doorbell, `SubmitCs`/`WaitFence`, `--cs-test` | ✅ Done |
| **M4A** | Decoupled `AMDMacGPUFB.kext` (`IOFramebuffer`), UEFI GOP inheritance, DCN 2.x–4.0 `OTG0`/`HUBP0` probe | ✅ Done |
| **M4B** | Passive IORegistry EDID, DCN DP I2C-over-AUX 128/256-byte EDID reader, native DDC, 16-mode table | ✅ Done |
| **M5A** | Darwin `libdrm_amdgpu` winsys shim (`amdgpu_darwin_drm.h`, `drm_shim.rs`) + Navi 32 mock & C11 test | ✅ Done |
| **M5B** | `xf86drm.h` & `libdrm/*` headers, `libdrm*.pc` (`2.4.133`), Mesa 26.2.x Darwin patches, `x86_64` cross-file & `build_radv_darwin.sh` | 🚧 In progress (patch 0002 is being corrected against upstream Mesa 26.2.4; see the build section) |
| **M5C** | Self-contained `/Library/GPUBundles/AMDMacGPUMetal.bundle`, `libAMDMacGPUMetalHook.dylib` interposer & Obj-C bundle test | ✅ Done |
| **M5D** | `MTLFunction`, `MTLComputePipelineState`, `MTLComputeCommandEncoder`, `metal2vulkan` compile & dynamic Vulkan 1.3 dispatch | ✅ Done |
| **M4C** | Live DCN CRTC/DCCG mode-setting, page flips, and hardware cursor plane programming | 🚧 Planned |
| **M5E** | `MTLTexture`, `MTLRenderPipelineState`, `MTLRenderCommandEncoder`, IOSurface scanout & `WindowServer` compositing | 🚧 Planned |

---

## ⚖️ Third-Party Software & Firmware Notice

- **AMD GPU Firmware:** Proprietary AMD microcode binaries are **never** committed to this repository. Use [`tools/fetch_amd_fw.sh`](tools/fetch_amd_fw.sh) to fetch microcode locally from `linux-firmware` under `LICENSE.amdgpu`.
- **`metal2vulkan` / `metal2vulkan-runtime`:** Licensed under **LGPL-3.0** and isolated behind optional Cargo features (`air-translate`, `vulkan-runtime`), keeping the default `amdgpu-probe`, `libdrm_amdgpu` shim, and default `AMDMacGPUMetal.bundle` MIT-only.
- **Mesa RADV & MacKernelSDK:** Fetched/built locally under their respective MIT/BSD licenses.

---

<div align="center">

Copyright © 2026 **Shahin Sharkar** · Released under the [MIT License](LICENSE).

</div>