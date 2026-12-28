# AMDMacGPU

Open-source macOS graphics bring-up kext and Metal-on-Vulkan runtime scaffold for unsupported AMD Radeon GPUs and APUs on x86_64 Hackintosh systems.

> **Project Status: Milestone 0 (Experimental Bring-Up)**
> This repository currently implements safe, staged PCI/BAR/MMIO/IP-Discovery hardware bring-up, IORegistry telemetry, a kernel-to-userspace `IOUserClient` ABI, and a Rust userspace bridge for `metal2vulkan`. It does **not** yet provide full desktop Metal acceleration on its own—see the [Roadmap](#roadmap) for active milestones.

---

## Architecture

Because macOS contains no shader compiler backend or native drivers for AMD architectures released after RDNA 2 (and lacks clean support for many mobile APUs), **AMDMacGPU** follows a split kernel/userspace translation stack:

```text
macOS Apps & WindowServer (Metal API + AIR Bitcode)
        │
        ▼
userspace/metal-bundle  ──► metal2vulkan (AIR → SPIR-V)
        │
        ▼
Darwin Port of Mesa RADV + ACO (SPIR-V → Native AMD ISA + PM4)
        │  IOKit UserClient (AMDGPUBringupUserClient)
        ▼
kext/Bringup (AMDGPUBringup.kext)    +    kext/Framebuffer (separate Aux/Sys KC)
  • PCI / BAR / MMIO / IP Discovery         • IOFramebuffer & DCN display pipes
  • PSP / SMU / GMC / GFX / SDMA rings      • Decoupled from OpenCore Boot KC
        │
        ▼
AMD Radeon GPU / APU Silicon
```

### Why the Kext Split Matters
`IOGraphicsFamily` resides in the macOS System Kernel Collection. Keeping `AMDGPUBringup.kext` free of `IOGraphicsFamily` dependencies allows safe OpenCore Boot-KC injection, while future display scanout (`IOFramebuffer`) remains isolated in a separate bundle.

---

## Target Hardware Table

PCI IDs currently registered in `kext/Bringup/AMDGPUDeviceTable.hpp` for staged bring-up and testing:

| PCI Device ID | Family | Codename / Example Hardware | Type |
|---|---|---|---|
| `0x15E7` | GFX9 | Barcelo / Vega iGPU | APU |
| `0x1638` | GFX9 | Cezanne / Vega iGPU | APU |
| `0x1636` | GFX9 | Renoir / Vega iGPU | APU |
| `0x1681` | RDNA 2 | Rembrandt / Radeon 680M | APU |
| `0x164D` | RDNA 2 | Rembrandt-R / Radeon 680M | APU |
| `0x15BF` | RDNA 3 | Phoenix / Radeon 780M | APU |
| `0x747E` | RDNA 3 | Navi 32 / RX 7800 XT | dGPU |
| `0x744C` | RDNA 3 | Navi 31 / RX 7900 XTX | dGPU |
| `0x7550` | RDNA 4 | Navi 48 / RX 9070 XT | dGPU |

Other AMD Display Controllers (`Vendor 0x1002`, PCI Class `0x03`) will still attach for diagnostic telemetry and report as `Unknown AMD GPU` until added to the table.

---

## Repository Layout

```text
AMDMacGPU/
├── .github/workflows/build.yml   # macOS CI build (MacKernelSDK + Cargo check)
├── kext/Bringup/                 # Boot-KC-safe probe kext & IOUserClient
├── userspace/metal-bundle/       # Rust IOKit FFI + metal2vulkan runtime bridge
├── tools/
│   ├── linux_capture.py          # Read-only Linux amdgpu BAR/IP-Discovery capture
│   └── fetch_amd_fw.sh           # Local firmware fetcher (respects LICENSE.amdgpu)
├── LICENSE                       # MIT License
└── README.md
```

---

## Building

### Prerequisites
- macOS with Xcode Command Line Tools (`xcrun clang++`)
- [`acidanthera/MacKernelSDK`](https://github.com/acidanthera/MacKernelSDK)
- Rust toolchain (`cargo`) for the userspace bridge

### Build Locally

```bash
git clone [https://github.com/acidanthera/MacKernelSDK.git](https://github.com/acidanthera/MacKernelSDK.git)

# Build AMDGPUBringup.kext and run unresolved-symbol audit
make -C kext/Bringup SDK="$PWD/MacKernelSDK" BUILD_DIR="$PWD/build"

# Check the Rust userspace bridge
cargo check --manifest-path userspace/metal-bundle/Cargo.toml
```

### GitHub Actions CI
Every push and pull request runs `.github/workflows/build.yml` on `macos-15`, compiling `AMDGPUBringup.kext`, auditing unresolved symbols with `nm -u`, checking the Rust crate, and uploading `AMDGPUBringup.kext` as a build artifact.

---

## Safe Testing Workflow

All hardware-touching code is **disabled by default** unless explicitly enabled via boot-args.

### 1. Capture Ground Truth on Linux
Boot a Linux environment on the target machine and run:

```bash
python3 tools/linux_capture.py
```

This writes `amdgpu_linux_capture.json` containing PCI BAR ranges, VRAM totals, IP Discovery tables, and the exact firmware files loaded by Linux `amdgpu`.

### 2. Prepare a Recovery EFI
- Keep a clean, working OpenCore recovery USB stick without `AMDGPUBringup.kext`.
- Enable SSH (`Remote Login`) on macOS before testing MMIO or VRAM stages.
- Disable conflicting AMD graphics patching kexts on your test OpenCore entry.

### 3. Boot in Staged Progression
Add `AMDGPUBringup.kext` to `config.plist` (`Kernel -> Add`) and test one stage at a time:

| Stage | Boot-Args | Behavior |
|---|---|---|
| **Disabled** | *(default)* | Kext remains dormant and declines `probe()`. |
| **Stage 0** | `-v keepsyms=1 debug=0x100 amdgpu_enable=1 amdgpu_stage=0` | 100% read-only PCI config and BAR0/BAR2/BAR5 geometry inspection. |
| **Stage 1** | `... amdgpu_enable=1 amdgpu_stage=1` | Maps BAR5 MMIO and reads `RCC_CONFIG_MEMSIZE` (`0x0DE3`) to report VRAM size. |
| **Stage 2** | `... amdgpu_enable=1 amdgpu_stage=2` | Maps the top 64 KiB of VRAM (when covered by BAR0) and checks the IP Discovery signature (`0x28211407`). |

### 4. Inspect Telemetry

```bash
kextstat | grep amdmacgpu
ioreg -rn AMDGPUBringup -l
```

Compare `PCIDeviceID`, `BAR0Phys`, `BAR0Size`, `BAR5Phys`, `VRAMSizeMB`, and `IPDiscoveryMatched` against `amdgpu_linux_capture.json`.

---

## Roadmap

- [x] **M0:** Safe PCI/BAR probe, `RCC_CONFIG_MEMSIZE`, IP Discovery magic probe, IORegistry telemetry, `IOUserClient` (`GetGpuInfo`), CI pipeline.
- [ ] **M1:** Full IP Discovery binary table parser, `MM_INDEX`/`MM_DATA` fallback for non-ReBAR systems, and PSP/SMU mailbox bring-up.
- [ ] **M2:** VRAM buddy allocator, GART page-table management, and `AllocBo` UserClient implementation.
- [ ] **M3:** GFX / SDMA / KIQ / MES ring submission, doorbell aperture writes, fence interrupts, and `SubmitCs`.
- [ ] **M4:** Separate `AMDMacGPUFB.kext` (`IOFramebuffer`) implementing DCN display mode-setting and EDID negotiation.
- [ ] **M5:** Darwin `libdrm` winsys shim for Mesa RADV + `/Library/GPUBundles` Metal-on-Vulkan bundle via `metal2vulkan`.

---

## Third-Party Software & Firmware Notice

- **AMD GPU Firmware:** Proprietary AMD microcode binaries are **not** committed to this repository. Use `tools/fetch_amd_fw.sh` to download required firmware locally from `linux-firmware` under `LICENSE.amdgpu`.
- **`metal2vulkan` / `metal2vulkan-runtime`:** Licensed under **LGPL-3.0**. Kept as an optional/dynamically linked dependency in `userspace/metal-bundle`.
- **MacKernelSDK:** Used at build time under its respective BSD/MIT license terms.

---

## License

Copyright © 2026 **Shahin Sharkar**.
Released under the [MIT License](LICENSE).
