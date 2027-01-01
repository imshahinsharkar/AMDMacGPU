# Changelog

## addrlib overlay: addrExtDef.h (macOS only)
- Mesa's `src/amd/addrlib/inc/addrtypes.h` includes `addrExtDef.h` when `__APPLE__` is defined and `HAVE_TSERVER` is not. That header is in neither the git tree nor the mesa-25.2.0 / mesa-26.2.4 release tarballs.
- `tools/mesa-overlay/src/amd/addrlib/inc/addrExtDef.h` supplies the types that the Apple branch takes from it: the fundamental typedefs VOID, FLOAT, DOUBLE, CHAR, INT, and the integer typedefs (BOOL_32, INT_8..64, UINT_8..64, NULL, TRUE, FALSE). Meanings match addrtypes.h's non-Apple branch. It defines no tiling constants. On macOS, addrtypes.h takes the fundamental typedefs from this header rather than its own fallbacks, so all of them are needed.
- The builder copies the overlay into the Mesa tree after applying patches.
- Verified: addrtypes.h compiles with -Wall -Werror under -D__APPLE__ and without it, on Linux. Not yet verified with Apple clang; the Mac build is the real test.

## Mesa patch 0003: duplicate fail_fd hunk removed
- 0002 already changes `close(fd)` to `os_drm_close(fd)` in `fail_fd`. 0003's copy of that hunk expected the old text, so it failed once 0002 applied. Removed from 0003; 0003 keeps only the major/minor macro guard.

## Mesa patch 0003: fail_fd hunk corrected
- The hunk expected a bare `close(fd);`, but upstream has `if (fd != -1)` then an indented `close(fd);`. Rebuilt from upstream lines 2855-2875 and verified with `git apply --check`. Now closes via `os_drm_close` on Apple.
- Patch 0004 removed. Its context (`#include <xf86drm.h>` at line 24) does not exist in `radv_amdgpu_cs.c`. Its macros were redundant: the vendored UAPI `drm.h` already defines `DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL`/`WAIT_FOR_SUBMIT`, and RADV only uses `DRM_SYNCOBJ_CREATE_SIGNALED`, never bare `DRM_SYNCOBJ_CREATE`.

## Builder applies the whole patch series
- `build_radv_darwin.sh` applied only 0001 and 0002. It now applies every `patches/mesa-radv-darwin/*.patch` in order, and the structure check covers all of them. 0003 and 0004 have not yet been confirmed against `mesa-26.2.4`.
- Patch 0005: `radv_amdgpu_cs.c` includes `<libsync.h>`, which is not on the include path. Changed to `"util/libsync.h"`; verified against the upstream lines.

## libdrm shim: real headers, single struct source
- `xf86drm.h`, `xf86drmMode.h`, `libdrm/amdgpu.h` are the real libdrm 2.4.133 headers. The hand-written shim declarations (including the `static inline` syncobj stubs) are removed; they conflicted with the real `extern` prototypes.
- `drm.h`, `drm_mode.h`, `libdrm/amdgpu_drm.h` forward to Mesa's `drm-uapi/` copies. `amdgpu_darwin_drm.h` is removed, so `drm_amdgpu_*` structs have a single definition (fixes the redefinition errors).
- Darwin-only declarations (`drmDarwinOpenRenderNode`, `drmDarwinCloseRenderNode`, `AMDGPU_DARWIN_*`) are kept in a marked block at the end of `xf86drm.h`.
- Verified on Linux: real headers + UAPI compile together with `-Werror`; the syncobj call shapes type-check against the real prototypes.
- Rust shim now exports the 25 declared-but-missing symbols (`drmGetCap`, 15 `drmSyncobj*` incl. `Query`/`Eventfd`, device enumeration, `amdgpu_device_get_fd`, `amdgpu_query_heap_info`, `amdgpu_bo_export`/`import`). `ENOTSUP` and `dev_t` are platform-specific to match macOS errno and ABI. Verified: crate builds (Rust 1.75 on Linux) and a C program linked against the real headers gets the expected results. Unit tests need Rust 1.77+.

## libdrm shim: syncobj and capability stubs
- `xf86drm.h` declares `drmGetCap`, `DRM_CAP_SYNCOBJ(_TIMELINE)` (0x13/0x14, verified against upstream `drm.h`), and the `drmSyncobj*` family with libdrm signatures. They are `static inline` and return `-ENOTSUP`, because Darwin has no DRM syncobj support. `drmGetCap` reports 0.
- Fixes the `u_sync_provider.c` compile failure in Mesa's ninja build. Call shapes were type-checked against the header with `-Werror`.

## Builder preflight
- `build_radv_darwin.sh` checks for `meson`, `ninja`, and the Python modules `mako`, `pyyaml`, `pycparser` before cloning Mesa, and prints the install command if any are missing. `--check-only` is unaffected.

## Bring-up compile fixes (IOKit)
- `AMDGPUBringup.hpp` now declares every method `AMDGPUBringup.cpp` defines (16 were missing).
- Declared `AMDGPUBringupUserClient`, which the `.cpp` implements but never declared.
- `vramSizeMB` renamed to the ABI field `vramSizeMb`; BAR2 geometry moved to private members so the 72-byte `AMDGpuInfoOut` ABI is unchanged.
- Added missing constants: IP discovery TMR offset (64 KiB), GART aperture (base 0 = after VRAM, size 128 MiB), probe flags (bits 5-8), and the MP C2PMSG offsets (verified against upstream `mp_11_0_offset.h` and `mp_12_0_0_offset.h`).
- `AMDGpuFwStatusOut`: `reserved` became `mp1C2pMsg82` (same size); pinned at 96 bytes with `static_assert`.
- Corrected README sizes: `AMDGpuFwStatusOut` is 96 B and `AMDGpuMemStatsOut` is 80 B.
- `AMDGPUBringup.cpp` compiles with zero errors against IOKit stand-ins; not yet built against MacKernelSDK.

## Kernel build fixes (macOS SDK)
- Kext headers now include `<stdint.h>` / `<stddef.h>` instead of `<cstdint>` / `<cstddef>`, which the kernel SDK (`-nostdinc`) does not provide. This was the fatal error in `AMDGPUBringup.cpp`.
- 16-bit byte-assembly expressions cast the whole combined value, removing `-Wimplicit-int-conversion` warnings in `AMDGPUIPDiscovery.hpp` and `AMDGPUDcnProbe.hpp`.
- `-fapple-kext` moved from the shared C/C++ flags to the C++ flags only, removing the `kmod_info.c` warning.

## Review pass (2026-12-31)

### Fixed: builds and tests
- **Duplicate IP-discovery structs.** `AMDGPUSmnStatus.hpp` redefined `AMDGpuIpBlockOut` and `AMDGpuIpDiscoveryResult` with a different layout. Any translation unit including both headers failed to compile. The duplicates are removed; the header now uses the definitions in `AMDGPUIPDiscovery.hpp` / `AMDGPUDeviceTable.hpp`.
- **Undefined names.** `kGpuPageSize` was used but never defined (now in `AMDGPUAllocator.hpp`). `kFamilyGfx9Apu`, `kFamilyRdna2/3/4` were used where the real enumerators are `kAmddgpuFamily*` (`AMDGPUPm4Ring.hpp`, `AMDGPUAllocator.hpp`, tests).
- **Family type mismatch.** SMN layout code compared the driver's `AMDGpuFamily` enum against kernel family IDs (142/145/146), so the Navi 3 / Navi 4 paths could never match. All family checks now use `AMDGpuFamily`.
- **Test expectations.** `hw_init_test` used an address whose `>>8` / `>>40` fields did not produce the asserted values; corrected to `0x0000010202000000`.
- **PSP bootloader-ready bit.** The decoder checked bit 0 of `C2PMSG_33`. Upstream amdgpu (`psp_v13_0_wait_for_bootloader`) uses bit 31 of `C2PMSG_35`; decoder updated to match.
- **C test.** `drm_shim_c_test.c` now sees POSIX `setenv` under `-std=c11`.

### Fixed: device support
- **Device table.** There were two tables (`kAmddgpuDeviceTable` with 2 entries, `kKnownDevices` with 8). Consolidated into `kAmddgpuDeviceTable` with every ID listed in the README, including Barcelo `0x15E7` (the device reported by `system_profiler` on the reference machine).
- **Cezanne vs Lucienne.** `0x164C` was labelled Cezanne; it is Lucienne. Cezanne is `0x1638`.
- **Rembrandt GC version** corrected to 10.3.x.
- **PCI match lists.** `IOPCIMatch` in both kext plists matched only `0x1636` and `0x747e`; now matches every ID in the table, including `0x15e7`.
- **HW IDs.** Verified against upstream `soc15_hw_ip.h`: MP1=1, NBIF=108, MP0=255, GC=11, SDMA0=42, DMU=271. The previous NBIF=3, MP0=108, GC=8 and DCN=12 values were wrong.

### Fixed: packaging and config
- **Bundle identifiers.** Plists used `com.amdmacgpu.driver.*`; `kmod_info.c`, the README and `install_fb_kext.sh` use `org.amdmacgpu.*`. Plists now use `org.amdmacgpu.Bringup` and `org.amdmacgpu.Framebuffer`.
- **kmod versions** aligned with `CFBundleVersion` (0.6.0 / 0.4.0).
- **Makefile dependencies** now include `AMDGPUUserClientAbi.hpp` and `AMDGPUDeviceTable.hpp`.
- **`tools/fetch_amd_fw.sh`** shebang moved to line 1 (was ignored after comments).
- **README** test loop listed 6 of 8 C++ tests and contained a malformed `git clone` line; both fixed. Patch tree lists all four patches. Device-ID note no longer refers to a removed table.
- **CI and `local_verify_hackintosh.sh`** now run every C++ host test (previously 2 in CI, 2 locally).

### Fixed: Mesa patches
- Hunk headers in all four patches did not match their bodies, so `git apply` rejected them. Headers recomputed from the bodies; all four now parse.
- Subject numbering changed from `1/2, 2/2, 3/4, 4/4` to `n/4`.

## Known open items (not verified)
- **Mesa patch context.** The pinned Mesa tag (`mesa-26.2.4`) could not be fetched from the review environment, so the context lines in patches 0001-0004 have not been checked against real Mesa source. Run `git apply --check` against the tag before relying on them.
- **Kext compilation.** The kexts need the macOS SDK / MacKernelSDK and were not compiled. The combined-header check excludes `AMDGPUBringup.hpp` because it needs IOKit headers.
- **Rust and ObjC.** `userspace/metal-bundle` (Rust) and `tests/metal_bundle_objc_test.m` were not built; they need macOS and Cargo.
- **Device IDs not on hand.** `0x164C`, `0x164D`, `0x15BF`, `0x7550` come from the README and public amdgpu IDs; confirm each against a live `ioreg` capture before relying on it.
