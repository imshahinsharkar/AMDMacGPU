# AMDMacGPU

Open-source x86_64 macOS graphics bring-up stack, decoupled `IOFramebuffer` kext, and Metal-on-Vulkan bridge for unsupported AMD Radeon GPUs and APUs on Hackintosh systems.

> **Project Status: Milestones M0 – M4B Complete (Experimental Bring-Up)**
> The repository currently implements staged PCI/BAR/MMIO/IP-Discovery bring-up, read-only SMN/PSP/SMU firmware telemetry, a safe VRAM & GART BO allocator with `IOConnectMapMemory64` userspace mapping, a GART-backed GFX0 PM4 command ring & 64-bit fence tracker, a decoupled `AMDMacGPUFB.kext` (`IOFramebuffer`) with DCN OTG0/HUBP0 & DP AUX EDID probing + multi-mode reporting, an `amdgpu-probe` CLI, and an offline `metal2vulkan` + `spirv-val` shader translation CI harness. Full desktop Metal acceleration requires completing live DCN mode-setting (M4C) and wiring Darwin Mesa RADV + `metal2vulkan-runtime` (M5).

---

## Architecture

Because macOS ships no shader compiler backend or kernel driver for AMD GPUs released after RDNA 2 (and lacks clean support for many mobile APUs), **AMDMacGPU** follows a split kernel/userspace translation blueprint:

```text
macOS Apps & WindowServer (Metal API + AIR Bitcode)
        │
        ▼
userspace/metal-bundle  ──► metal2vulkan (AIR → Vulkan 1.3 SPIR-V)
        │
        ▼
Darwin Port of Mesa RADV + ACO (SPIR-V → Native AMD ISA + PM4)
        │  IOKit UserClient (AMDGPUBringupUserClient, Selectors 0–8 + MapMemory64)
        ▼
kext/Bringup (AMDGPUBringup.kext)         kext/Framebuffer (AMDMacGPUFB.kext)
  • OpenCore Boot-KC injectable             • Installed in /Library/Extensions (Aux/Sys KC)
  • Staged PCI/BAR/MMIO/IP-Discovery        • Links IOGraphicsFamily (IOFramebuffer)
  • Read-only SMN / PSP / SMU probe         • Matches AMDGPUBringup via IORegistry only
  • Safe VRAM + Shadow GART BO allocator    • UEFI GOP inheritance + DCN OTG0/HUBP0 probe
  • GFX0 PM4 Ring + WB Fence + BAR2 DB      • DP I2C-over-AUX EDID + 16-mode table + DDC
        │                                             │
        └──────────────────────┬──────────────────────┘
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
├── .github/workflows/build.yml        # CI: 6 C++ tests, both kexts, x86_64 CLI, AIR→SPIR-V harness
├── kext/
│   ├── Bringup/                       # OpenCore Boot-KC kext (org.amdmacgpu.Bringup)
│   │   ├── AMDGPUDeviceTable.hpp      # PCI IDs, register offsets, UserClient ABI (selectors 0–8)
│   │   ├── AMDGPUIPDiscovery.hpp      # Zero-alloc IP Discovery v2/v3/v4 binary parser
│   │   ├── AMDGPUSmnStatus.hpp        # NBIF SMN & MP0/MP1 firmware status layout/decoder
│   │   ├── AMDGPUAllocator.hpp        # Safe VRAM carveout, range allocator, 64-bit GART PTEs
│   │   ├── AMDGPUPm4Ring.hpp          # PM4 Type-3 circular ring & 64-bit WB fence tracker
│   │   ├── AMDGPUBringup.{hpp,cpp}    # IOService + AMDGPUBringupUserClient implementation
│   │   ├── Info.plist                 # Boot-KC-safe OSBundleLibraries & PCI matching
│   │   ├── kmod_info.c                # Mach-O MH_KEXT_BUNDLE entry stub
│   │   └── Makefile                   # clang++ kext build + unresolved-symbol audit
│   └── Framebuffer/                   # Decoupled System/Aux KC kext (org.amdmacgpu.Framebuffer)
│       ├── AMDGPUDcnProbe.hpp         # DMU parser, DCN 2.x–4.0 OTG0/HUBP0 & EDID/multi-mode table
│       ├── AMDGPUDcnAux.hpp           # DisplayPort I2C-over-AUX 128/256-byte EDID reader
│       ├── AMDMacGPUFB.{hpp,cpp}      # IOFramebuffer subclass (GOP inheritance, DDC, multi-mode)
│       ├── Info.plist                 # IOGraphicsFamily dependency & AMDGPUBringup matching
│       ├── kmod_info.c                # Mach-O MH_KEXT_BUNDLE entry stub
│       └── Makefile                   # clang++ kext build + IOFramebuffer symbol audit
├── userspace/
│   └── metal-bundle/                  # Rust IOKit FFI crate, amdgpu-probe CLI & shader harness
│       ├── Cargo.toml                 # Default MIT-only build + optional `air-translate` feature
│       ├── src/lib.rs                 # GpuSession, MappedBo (IOConnectMapMemory64) & ABI tests
│       ├── src/bin/amdgpu-probe.rs    # Live telemetry, Linux diff, --bo-test & --cs-test CLI
│       └── tests/
│           ├── air_to_spirv.rs        # Metal → AIR → SPIR-V → spirv-val integration tests
│           └── fixtures/              # smoke_shaders.metal & radv_vulkan13_profile.json
├── tests/                             # Host-side C++17 unit tests (run in CI without booting)
│   ├── ip_discovery_test.cpp
│   ├── smn_status_test.cpp
│   ├── allocator_test.cpp
│   ├── pm4_ring_test.cpp
│   ├── dcn_probe_test.cpp
│   └── dcn_aux_test.cpp
├── tools/
│   ├── linux_capture.py               # Read-only Linux amdgpu BAR/IP-Discovery/dmesg capture
│   ├── fetch_amd_fw.sh                # Local AMD microcode helper (respects LICENSE.amdgpu)
│   └── install_fb_kext.sh             # Installs/uninstalls AMDMacGPUFB.kext in /Library/Extensions
├── LICENSE                            # MIT License (Copyright 2026 Shahin Sharkar)
└── README.md
```

---

## Building & Running Tests

### Prerequisites
- macOS with Xcode Command Line Tools (`xcrun clang++`, `xcrun -sdk macosx metal`)
- [`acidanthera/MacKernelSDK`](https://github.com/acidanthera/MacKernelSDK)
- Rust toolchain (`cargo`; **Rust 1.98+** required only if enabling `--features air-translate`)
- Optional for shader validation: `brew install spirv-tools` (`spirv-val`)

### Local Build Commands

```bash
# 1. Clone MacKernelSDK
git clone [https://github.com/acidanthera/MacKernelSDK.git](https://github.com/acidanthera/MacKernelSDK.git)

# 2. Run all 6 host-side C++17 unit tests
for t in ip_discovery_test smn_status_test allocator_test pm4_ring_test dcn_probe_test dcn_aux_test; do
  clang++ -std=c++17 -Wall -Wextra -Werror "tests/${t}.cpp" -o "/tmp/${t}"
  "/tmp/${t}"
done

# 3. Build both kexts (x86_64) with symbol audits
make -C kext/Bringup SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"
make -C kext/Framebuffer SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"

# 4. Run Rust ABI layout & parser tests + build x86_64 amdgpu-probe CLI
cd userspace/metal-bundle
cargo test
rustup target add x86_64-apple-darwin
cargo build --release --target x86_64-apple-darwin --bin amdgpu-probe
```

### Offline Metal AIR → Vulkan SPIR-V Shader Harness

```bash
brew install spirv-tools
AMDMACGPU_REQUIRE_SPIRV_VAL=1 cargo test \
  --manifest-path userspace/metal-bundle/Cargo.toml \
  --features air-translate \
  --test air_to_spirv -- --nocapture
```

### GitHub Actions CI
Every push and pull request runs `.github/workflows/build.yml` on `macos-15`:
- **`build` job:** Executes all 6 C++ unit tests, compiles `AMDGPUBringup.kext` and `AMDMacGPUFB.kext`, runs Rust ABI tests, cross-compiles `amdgpu-probe` for `x86_64-apple-darwin`, and uploads all three artifacts.
- **`shader-harness` job:** Updates stable Rust, installs `spirv-tools`, compiles `smoke_shaders.metal` into `.metallib`, translates it through `steelbrain/metal2vulkan` (pinned at `2026-12-21.be3f840`), verifies deterministic output, and validates the SPIR-V with `spirv-val --target-env vulkan1.3`.

---

## Full Boot-Arg Matrix

Both kexts are **100% dormant by default** and never touch hardware registers unless explicitly opted in via NVRAM boot-args.

### `AMDGPUBringup.kext` (OpenCore Boot KC)

| Boot-Arg | Default | Effect |
|---|---|---|
| `amdgpu_enable=1` | `0` (disabled) | Required for `AMDGPUBringup` to attach to AMD PCI display devices (`0x1002`, Class `0x03`). |
| `amdgpu_stage=0` | `0` | Read-only PCI config & BAR0/BAR2/BAR5 geometry inspection. |
| `amdgpu_stage=1` | — | Maps BAR5 MMIO and reads `RCC_CONFIG_MEMSIZE` (`0x0DE3`) to determine VRAM size. |
| `amdgpu_stage=2` | — | Reads top 64 KiB VRAM TMR (BAR0 direct or automatic `MM_INDEX`/`MM_DATA` fallback) and parses IP Discovery v2/v3/v4 tables. |
| `amdgpu_stage=3` | — | Read-only MP0 (PSP) & MP1 (SMU) MMIO + NBIF SMN (`PCIE_INDEX2`/`DATA2`) firmware status probe. |
| `amdgpu_stage=4` | — | Initializes safe middle-VRAM carveout (reserves bottom 64 MiB GOP & top 32 MiB TMR) and 128 MiB shadow GART BO allocator (`IOBufferMemoryDescriptor` + 256 KiB contiguous PTE table). Zero GPU register writes. |
| `amdgpu_stage=5` | — | Allocates GART-backed 64 KiB GFX0 PM4 ring + 4 KiB WB/fence page and enables `kSelectorSubmitCs` / `kSelectorWaitFence` in safe **dry-run/staging mode**. |
| `amdgpu_force_indirect=1` | `0` | Forces `MM_INDEX`/`MM_INDEX_HI`/`MM_DATA` indirect VRAM reading during Stage 2 even when BAR0 covers all of VRAM. |
| `amdgpu_allow_apu_smn=1` | `0` | Opts into BAR5 SMN reads on integrated APUs during Stage 3 (skipped by default on APUs). |
| `amdgpu_ring_hw_doorbell=1` | `0` | Opts into mapping BAR2 and ringing the 64-bit GFX0 hardware doorbell (`WDOORBELL64`) during Stage 5 submissions instead of dry-run completion. Use only once CP/GFX registers and `VM_CONTEXT0` are initialized. |

### `AMDMacGPUFB.kext` (`/Library/Extensions` — System/Aux KC)

| Boot-Arg | Default | Effect |
|---|---|---|
| `amdgpu_fb_enable=1` | `0` (disabled) | Required for `AMDMacGPUFB` (`IOFramebuffer`) to attach to `AMDGPUBringup`. Inherits active UEFI GOP `PE_Video` geometry safely. |
| `amdgpu_fb_dcn_probe=1` | `0` | Enables strictly read-only BAR5 DCN OTG0/HUBP0 timing and primary scanout surface address probing (DCN 2.x, 3.0, 3.1, 3.2, 4.0). |
| `amdgpu_fb_edid_probe=1` | `0` | Enables DCN DisplayPort I2C-over-AUX 128/256-byte EDID probing (only if no passive `AAPL,EDID`/`EDID` property is injected in IORegistry). |
| `amdgpu_fb_aux_idx=N` | *(scan all)* | Restricts AUX EDID probing to a single `DP_AUXn` channel index (`0` to `auxCount - 1`). |
| `amdgpu_fb_aux_base=0xHEX` | `0x0` | Overrides the DMU segment 2 base dword offset used when locating `DP_AUXn` registers. |
| `amdgpu_fb_allow_soft_modeset=1` | `0` | Allows `setDisplayMode()` to switch mode IDs for EDID modes `<=` GOP width/height without CRTC reprogramming; otherwise locks `setDisplayMode()` to Mode 1 (safe GOP). |

---

## Safe Testing & Installation Workflow

### 1. Capture Ground Truth on Linux
Boot Linux on the target machine and dump PCI BARs, IP Discovery tables, and `amdgpu` firmware logs:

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
**Do NOT add `AMDMacGPUFB.kext` to OpenCore `Kernel -> Add`.** Install it into `/Library/Extensions` using the helper script:

```bash
chmod +x tools/install_fb_kext.sh

# Install into /Library/Extensions with root:wheel permissions
./tools/install_fb_kext.sh build/AMDMacGPUFB.kext

# Dynamically test-load without rebuilding Auxiliary KC (requires SIP disabled)
sudo kmutil load -p /Library/Extensions/AMDMacGPUFB.kext

# Inspect framebuffer, DCN probe, EDID, and multi-mode telemetry
ioreg -rn AMDMacGPUFB -l
```

Recommended boot-arg progression for `AMDMacGPUFB.kext`:
- **Stage 4A (GOP inheritance only, zero DCN MMIO reads):**
  ```text
  -v keepsyms=1 debug=0x100 amdgpu_enable=1 amdgpu_stage=5 amdgpu_fb_enable=1
  ```
- **Stage 4B (DCN OTG0/HUBP0 probe + DP AUX EDID + multi-mode table):**
  ```text
  -v keepsyms=1 debug=0x100 amdgpu_enable=1 amdgpu_stage=5 amdgpu_fb_enable=1 amdgpu_fb_dcn_probe=1 amdgpu_fb_edid_probe=1
  ```

To roll back cleanly at any time:
```bash
./tools/install_fb_kext.sh --uninstall
```

---

## `amdgpu-probe` CLI Reference

`amdgpu-probe` communicates directly with `AMDGPUBringupUserClient` over IOKit (zero hardware register writes unless invoking smoke tests).

| Flag | Description |
|---|---|
| *(no flags)* | Queries and prints live PCI/BAR telemetry, IP Discovery table, PSP/SMU firmware status, Stage 4 VRAM/GART allocator stats, and Stage 5 PM4 ring stats. |
| `--diff <FILE>` | Diffs live macOS PCI IDs, BAR sizes/bases, VRAM size, and parsed IP Discovery blocks against `amdgpu_linux_capture.json`, plus prints Linux `dmesg` PSP/SMU reference lines. |
| `--gpu-index <N>` | Selects a specific GPU index in `amdgpu_linux_capture.json` (default: auto-matches PCI Device ID). |
| `--bo-test` | Runs live Stage 4 smoke test: allocates a 64 KiB zero-initialized GART BO, maps it via `IOConnectMapMemory64`, verifies read/write patterns across all 16 pages, verifies shadow GART PTE accounting, tests safe-arena VRAM BO allocation, and confirms zero leaks on free. |
| `--cs-test` | Runs live Stage 5 smoke test: submits a NOP + `PACKET3_WRITE_DATA` fence, allocates a 4 KiB GART IB BO with PM4 NOPs, submits via `PACKET3_INDIRECT_BUFFER` + `PACKET3_RELEASE_MEM`, waits via `kSelectorWaitFence`, verifies 8-dword ring alignment, and confirms zero leaks. |
| `--json` | Serializes the full `ProbeSnapshot` (`gpu_info`, `ip_discovery`, `fw_status`, `mem_stats`, `ring_stats`) as pretty JSON to stdout. |
| `--from-json <FILE>` | Loads a previously saved macOS JSON snapshot for offline `--diff` debugging without a live kext. |
| `-h`, `--help` | Prints usage and exits. |

### Example Usage

```bash
# Full live telemetry + Linux capture verification
./amdgpu-probe --diff amdgpu_linux_capture.json

# Run Milestone 2 BO allocator & Milestone 3 PM4 ring smoke tests
./amdgpu-probe --bo-test --cs-test

# Save a complete snapshot for GitHub issues or offline diffing
./amdgpu-probe --json > macos_probe.json
./amdgpu-probe --from-json macos_probe.json --diff amdgpu_linux_capture.json
```

---

## `AMDGPUBringupUserClient` Selector ABI

All structures are compile-time ABI-locked via `static_assert` in `AMDGPUDeviceTable.hpp` and offset/size unit tests in `userspace/metal-bundle/src/lib.rs`.

| Selector | Name | Input Struct | Output Struct | Notes |
|---|---|---|---|---|
| `0` | `kSelectorGetGpuInfo` | — | `AMDGpuInfoOut` (72 B) | PCI IDs, BAR0/2/5 geometry, VRAM MB, IP Discovery magic |
| `1` | `kSelectorAllocBo` | `AMDGpuAllocBoIn` (16 B) | `AMDGpuAllocBoOut` (40 B) | Client-owned GART or safe-VRAM BO; handle usable in `IOConnectMapMemory64` |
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
- [ ] **M4C:** Live DCN CRTC/DCCG mode-setting, page flips, and hardware cursor plane programming.
- [ ] **M5:** Darwin `libdrm`-compatible winsys shim for Mesa RADV + `/Library/GPUBundles` Metal-on-Vulkan runtime bundle (`metal2vulkan-runtime`).

---

## Third-Party Software & Firmware Notice

- **AMD GPU Firmware:** Proprietary AMD microcode binaries are **not** committed to this repository. Use `tools/fetch_amd_fw.sh` to fetch required firmware locally from `linux-firmware` under `LICENSE.amdgpu`.
- **`metal2vulkan` / `metal2vulkan-runtime`:** Licensed under **LGPL-3.0**. Kept strictly behind optional Cargo features (`air-translate`, `vulkan-runtime`) so the default `amdgpu-probe` binary remains MIT-only.
- **MacKernelSDK:** Used at build time under its respective BSD/MIT license terms.

---

## License

Copyright © 2026 **Shahin Sharkar**.
Released under the [MIT License](LICENSE).