// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

//! Darwin `libdrm` + `libdrm_amdgpu`-compatible winsys transport shim for Mesa RADV.
//! Translates standard `drm*` and `amdgpu_*` C ABI calls into `AMDGPUBringupUserClient`
//! IOKit requests (or an in-memory mock transport for host/CI tests).

use crate::{
    AMDGpuAllocBoOut, AMDGpuInfoOut, AMDGpuIpBlockOut, AMDGpuIpDiscoverySummary,
    AMDGpuMemStatsOut, AMDGpuRingStatsOut, AMDGpuSubmitCsOut, AMDGpuWaitFenceOut,
    BO_DOMAIN_GART, BO_DOMAIN_VRAM, BO_FLAG_CPU_ACCESS, BO_FLAG_MAPPABLE, BO_FLAG_ZERO_INIT,
    CS_FLAG_DRY_RUN_ONLY, CS_FLAG_USE_RELEASE_MEM, CS_OUT_FLAG_DRY_RUN_COMPLETED,
    CS_OUT_FLAG_USED_RELEASE_MEM, IP_DISCOVERY_SIGNATURE, RING_FLAG_DRY_RUN_MODE,
    RING_FLAG_READY, RING_ID_GFX0,
};
#[cfg(target_os = "macos")]
use crate::GpuSession;
use std::collections::HashMap;
use std::ffi::{c_char, c_int, c_uint, c_ulong, c_void, CStr, CString};
use std::sync::{Arc, Mutex, OnceLock};

// ============================================================================
// Constants matching include/amdgpu_darwin_drm.h, xf86drm.h & platform <errno.h>
// ============================================================================

pub const AMDGPU_DARWIN_MOCK_FD: c_int = -42;
pub const AMDGPU_DARWIN_LIVE_FD: c_int = 1024;
const AMDGPU_DARWIN_RENDER_NODE: &str = "/dev/dri/renderD128";

const DRM_NODE_RENDER: usize = 2;
const DRM_NODE_MAX: usize = 3;
const DRM_BUS_PCI: c_int = 0;

const ENOENT: c_int = 2;
const EIO: c_int = 5;
const ENOMEM: c_int = 12;
const ENODEV: c_int = 19;
const EINVAL: c_int = 22;
const ENOSPC: c_int = 28;
#[cfg(target_os = "macos")]
const ENOSYS: c_int = 78;
#[cfg(not(target_os = "macos"))]
const ENOSYS: c_int = 38;

const AMDGPU_DRM_MAJOR: u32 = 3;
const AMDGPU_DRM_MINOR: u32 = 57;

const AMDGPU_FAMILY_UNKNOWN: u32 = 0;
const AMDGPU_FAMILY_RV: u32 = 142;
const AMDGPU_FAMILY_NV: u32 = 143;
const AMDGPU_FAMILY_GC_11_0_0: u32 = 145;
const AMDGPU_FAMILY_GC_12_0_0: u32 = 152;

const AMDGPU_IDS_FLAGS_FUSION: u64 = 0x1;

const AMDGPU_GEM_DOMAIN_GTT: u32 = 0x2;
const AMDGPU_GEM_DOMAIN_VRAM: u32 = 0x4;

const AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED: u64 = 1 << 0;
const AMDGPU_GEM_CREATE_NO_CPU_ACCESS: u64 = 1 << 1;
const AMDGPU_GEM_CREATE_VRAM_CLEARED: u64 = 1 << 3;

const AMDGPU_HW_IP_GFX: u32 = 0;
const AMDGPU_HW_IP_COMPUTE: u32 = 1;
const AMDGPU_HW_IP_DMA: u32 = 2;
const AMDGPU_HW_IP_VCN_DEC: u32 = 6;
const AMDGPU_HW_IP_VCN_ENC: u32 = 7;

const AMDGPU_INFO_ACCEL_WORKING: u32 = 0x00;
const AMDGPU_INFO_MEMORY: u32 = 0x19;

const AMDGPU_VA_OP_MAP: u32 = 1;
const AMDGPU_VA_OP_UNMAP: u32 = 2;
const AMDGPU_VA_OP_CLEAR: u32 = 3;
const AMDGPU_VA_OP_REPLACE: u32 = 4;

const AMDGPU_CS_FLAG_USE_RELEASE_MEM: u64 = 1 << 0;
const AMDGPU_CS_FLAG_DRY_RUN_ONLY: u64 = 1 << 1;
const AMDGPU_TIMEOUT_INFINITE: u64 = u64::MAX;

const GPU_PAGE_SIZE: u64 = 4096;
const MAX_SINGLE_BO_BYTES: u64 = 64 * 1024 * 1024;
const VA_POOL_START: u64 = 0x0000_0002_0000_0000;

// ============================================================================
// C ABI Structs (exact layout match with xf86drm.h & amdgpu_darwin_drm.h)
// ============================================================================

#[repr(C)]
pub struct DrmVersion {
    pub version_major: c_int,
    pub version_minor: c_int,
    pub version_patchlevel: c_int,
    pub name_len: c_int,
    pub name: *mut c_char,
    pub date_len: c_int,
    pub date: *mut c_char,
    pub desc_len: c_int,
    pub desc: *mut c_char,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct DrmPciBusInfo {
    pub domain: u16,
    pub bus: u8,
    pub dev: u8,
    pub func: u8,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct DrmPciDeviceInfo {
    pub vendor_id: u16,
    pub device_id: u16,
    pub subvendor_id: u16,
    pub subdevice_id: u16,
    pub revision_id: u8,
}

#[repr(C)]
pub struct DrmDevice {
    pub nodes: *mut *mut c_char,
    pub available_nodes: c_int,
    pub bustype: c_int,
    pub businfo_pci: *mut DrmPciBusInfo,
    pub deviceinfo_pci: *mut DrmPciDeviceInfo,
}

struct OwnedDrmVersion {
    _name: CString,
    _date: CString,
    _desc: CString,
    _raw: Box<DrmVersion>,
}

unsafe impl Send for OwnedDrmVersion {}

struct OwnedDrmDevice {
    _render_path: CString,
    _nodes: Box<[*mut c_char; DRM_NODE_MAX]>,
    _bus_info: Box<DrmPciBusInfo>,
    _dev_info: Box<DrmPciDeviceInfo>,
    _raw: Box<DrmDevice>,
}

unsafe impl Send for OwnedDrmDevice {}

fn version_allocs() -> &'static Mutex<HashMap<usize, OwnedDrmVersion>> {
    static MAP: OnceLock<Mutex<HashMap<usize, OwnedDrmVersion>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(HashMap::new()))
}

fn device_allocs() -> &'static Mutex<HashMap<usize, OwnedDrmDevice>> {
    static MAP: OnceLock<Mutex<HashMap<usize, OwnedDrmDevice>>> = OnceLock::new();
    MAP.get_or_init(|| Mutex::new(HashMap::new()))
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct AmdgpuGpuInfo {
    pub asic_id: u32,
    pub chip_rev: u32,
    pub chip_external_rev: u32,
    pub family_id: u32,
    pub ids_flags: u64,
    pub max_engine_clk: u64,
    pub max_memory_clk: u64,
    pub num_shader_engines: u32,
    pub num_shader_arrays_per_engine: u32,
    pub avail_quad_shader_pipes: u32,
    pub max_quad_shader_pipes: u32,
    pub cache_entries_per_quad_pipe: u32,
    pub num_hw_gfx_contexts: u32,
    pub rb_pipes: u32,
    pub enabled_rb_pipes_mask: u32,
    pub gpu_counter_freq: u32,
    pub backend_disable: [u32; 4],
    pub mc_arb_ramcfg: u32,
    pub gb_addr_cfg: u32,
    pub gb_tile_mode: [u32; 32],
    pub gb_macro_tile_mode: [u32; 16],
    pub pa_sc_raster_cfg: [u32; 4],
    pub pa_sc_raster_cfg1: [u32; 4],
    pub cu_active_number: u32,
    pub cu_ao_mask: u32,
    pub cu_bitmap: [[u32; 4]; 4],
    pub vram_type: u32,
    pub vram_bit_width: u32,
    pub ce_ram_size: u32,
    pub vce_harvest_config: u32,
    pub pci_rev_id: u32,
}

impl Default for AmdgpuGpuInfo {
    fn default() -> Self {
        unsafe { std::mem::zeroed() }
    }
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct DrmAmdgpuHeapInfo {
    pub total_heap_size: u64,
    pub usable_heap_size: u64,
    pub heap_usage: u64,
    pub max_allocation: u64,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct DrmAmdgpuMemoryInfo {
    pub vram: DrmAmdgpuHeapInfo,
    pub cpu_accessible_vram: DrmAmdgpuHeapInfo,
    pub gtt: DrmAmdgpuHeapInfo,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct DrmAmdgpuInfoHwIp {
    pub hw_ip_version_major: u32,
    pub hw_ip_version_minor: u32,
    pub capabilities_flags: u64,
    pub ib_start_alignment: u32,
    pub ib_size_alignment: u32,
    pub available_rings: u32,
    pub ip_discovery_version: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct AmdgpuBoAllocRequest {
    pub alloc_size: u64,
    pub phys_alignment: u64,
    pub preferred_heap: u32,
    pub flags: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct AmdgpuBoMetadata {
    pub flags: u64,
    pub tiling_info: u64,
    pub size_metadata: u32,
    pub umd_metadata: [u32; 64],
}

impl Default for AmdgpuBoMetadata {
    fn default() -> Self {
        Self {
            flags: 0,
            tiling_info: 0,
            size_metadata: 0,
            umd_metadata: [0; 64],
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct AmdgpuBoInfo {
    pub alloc_size: u64,
    pub phys_alignment: u64,
    pub preferred_heap: u32,
    pub alloc_flags: u64,
    pub metadata: AmdgpuBoMetadata,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct AmdgpuCsIbInfo {
    pub flags: u32,
    pub ib_mc_address: u64,
    pub size: u32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct AmdgpuCsFence {
    pub context: *mut AmdgpuContext,
    pub ip_type: u32,
    pub ip_instance: u32,
    pub ring: u32,
    pub fence: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct AmdgpuCsFenceInfo {
    pub handle: *mut AmdgpuBo,
    pub offset: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct AmdgpuCsRequest {
    pub flags: u64,
    pub ip_type: u32,
    pub ip_instance: u32,
    pub ring: u32,
    pub resources: *mut AmdgpuBoList,
    pub number_of_dependencies: u32,
    pub dependencies: *mut AmdgpuCsFence,
    pub number_of_ibs: u32,
    pub ibs: *mut AmdgpuCsIbInfo,
    pub seq_no: u64,
    pub fence_info: AmdgpuCsFenceInfo,
}

// ============================================================================
// Transport Backend Trait: Live IOKit UserClient + In-Memory Mock Backend
// ============================================================================

trait WinsysTransport: Send {
    fn get_gpu_info(&mut self) -> Result<AMDGpuInfoOut, c_int>;
    fn get_ip_blocks(&mut self) -> Result<AMDGpuIpDiscoverySummary, c_int>;
    fn get_mem_stats(&mut self) -> Result<AMDGpuMemStatsOut, c_int>;
    fn get_ring_stats(&mut self) -> Result<AMDGpuRingStatsOut, c_int>;
    fn alloc_bo(&mut self, size_bytes: u64, domain: u32, flags: u32) -> Result<AMDGpuAllocBoOut, c_int>;
    fn free_bo(&mut self, handle: u32) -> Result<(), c_int>;
    fn map_bo_raw(&mut self, handle: u32) -> Result<(u64, usize), c_int>;
    fn unmap_bo_raw(&mut self, handle: u32, addr: u64) -> Result<(), c_int>;
    fn submit_cs(
        &mut self,
        ring_id: u32,
        ib_bo_handle: u32,
        ib_byte_offset: u32,
        ib_dword_count: u32,
        flags: u32,
    ) -> Result<AMDGpuSubmitCsOut, c_int>;
    fn wait_fence(
        &mut self,
        ring_id: u32,
        fence_seq: u64,
        timeout_ms: u32,
    ) -> Result<AMDGpuWaitFenceOut, c_int>;
}

#[cfg(target_os = "macos")]
fn kern_return_to_errno(kr: i32) -> c_int {
    match kr as u32 {
        0 => 0,
        0xe000_02bd => -ENOMEM,
        0xe000_02c2 => -EINVAL,
        0xe000_02c7 => -ENOSYS,
        0xe000_02c0 => -ENODEV,
        0xe000_02d8 => -ENODEV,
        0xe000_02f0 => -ENOENT,
        0xe000_02bf => -ENOSPC,
        _ => -EIO,
    }
}

#[cfg(target_os = "macos")]
struct LiveIokitBackend {
    session: GpuSession,
}

#[cfg(target_os = "macos")]
impl LiveIokitBackend {
    fn open() -> Result<Self, c_int> {
        GpuSession::open()
            .map(|session| Self { session })
            .map_err(kern_return_to_errno)
    }
}

#[cfg(target_os = "macos")]
impl WinsysTransport for LiveIokitBackend {
    fn get_gpu_info(&mut self) -> Result<AMDGpuInfoOut, c_int> {
        self.session.get_gpu_info().map_err(kern_return_to_errno)
    }
    fn get_ip_blocks(&mut self) -> Result<AMDGpuIpDiscoverySummary, c_int> {
        self.session.get_ip_blocks().map_err(kern_return_to_errno)
    }
    fn get_mem_stats(&mut self) -> Result<AMDGpuMemStatsOut, c_int> {
        self.session.get_mem_stats().map_err(kern_return_to_errno)
    }
    fn get_ring_stats(&mut self) -> Result<AMDGpuRingStatsOut, c_int> {
        self.session.get_ring_stats().map_err(kern_return_to_errno)
    }
    fn alloc_bo(&mut self, size_bytes: u64, domain: u32, flags: u32) -> Result<AMDGpuAllocBoOut, c_int> {
        self.session.alloc_bo(size_bytes, domain, flags).map_err(kern_return_to_errno)
    }
    fn free_bo(&mut self, handle: u32) -> Result<(), c_int> {
        self.session.free_bo(handle).map_err(kern_return_to_errno)
    }
    fn map_bo_raw(&mut self, handle: u32) -> Result<(u64, usize), c_int> {
        self.session.map_bo_raw(handle).map_err(kern_return_to_errno)
    }
    fn unmap_bo_raw(&mut self, handle: u32, addr: u64) -> Result<(), c_int> {
        self.session.unmap_bo_raw(handle, addr).map_err(kern_return_to_errno)
    }
    fn submit_cs(
        &mut self,
        ring_id: u32,
        ib_bo_handle: u32,
        ib_byte_offset: u32,
        ib_dword_count: u32,
        flags: u32,
    ) -> Result<AMDGpuSubmitCsOut, c_int> {
        self.session
            .submit_cs(ring_id, ib_bo_handle, ib_byte_offset, ib_dword_count, flags)
            .map_err(kern_return_to_errno)
    }
    fn wait_fence(
        &mut self,
        ring_id: u32,
        fence_seq: u64,
        timeout_ms: u32,
    ) -> Result<AMDGpuWaitFenceOut, c_int> {
        self.session
            .wait_fence(ring_id, fence_seq, timeout_ms)
            .map_err(kern_return_to_errno)
    }
}

struct MockBo {
    domain: u32,
    aligned_size: u64,
    #[allow(dead_code)]
    gpu_addr: u64,
    backing: Option<Box<[u8]>>,
}

struct MockBackend {
    info: AMDGpuInfoOut,
    ip_summary: AMDGpuIpDiscoverySummary,
    next_handle: u32,
    next_gart_va: u64,
    next_vram_off: u64,
    vram_arena_start: u64,
    vram_arena_size: u64,
    vram_used: u64,
    gart_base: u64,
    gart_size: u64,
    gart_used: u64,
    active_ptes: u32,
    wptr_dwords: u64,
    last_fence: u64,
    bos: HashMap<u32, MockBo>,
}

impl MockBackend {
    fn new_navi32() -> Self {
        let info = AMDGpuInfoOut {
            vendor_id: 0x1002,
            device_id: 0x747E,
            revision_id: 0xC8,
            is_apu: 0,
            active_stage: 5,
            family: 3,
            vram_size_mb: 16384,
            bar0_phys: 0x0000_00F0_0000_0000,
            bar0_size: 16 * 1024 * 1024 * 1024,
            bar2_phys: 0x0000_00F4_0000_0000,
            bar2_size: 10 * 1024 * 1024,
            bar5_phys: 0x0000_0000_FCE0_0000,
            bar5_size: 1024 * 1024,
            ip_discovery_magic: IP_DISCOVERY_SIGNATURE,
            reserved: 0,
        };

        let mut gc = AMDGpuIpBlockOut::default();
        gc.hw_id = 11;
        gc.major = 11;
        gc.minor = 0;
        gc.revision = 1;
        gc.num_base_address = 1;
        gc.base_addresses[0] = 0x1260;

        let mut sdma = AMDGpuIpBlockOut::default();
        sdma.hw_id = 42;
        sdma.major = 6;
        sdma.minor = 0;
        sdma.revision = 1;
        sdma.num_base_address = 1;
        sdma.base_addresses[0] = 0x4980;

        let mut vcn = AMDGpuIpBlockOut::default();
        vcn.hw_id = 12;
        vcn.major = 4;
        vcn.minor = 0;
        vcn.revision = 2;
        vcn.num_base_address = 1;
        vcn.base_addresses[0] = 0x7800;

        let ip_summary = AMDGpuIpDiscoverySummary {
            table_version: 3,
            num_dies: 1,
            read_method: 1,
            binary_checksum_ok: true,
            table_checksum_ok: true,
            base_addr_64_bit: false,
            binary_size: 4096,
            blocks: vec![gc, sdma, vcn],
        };

        let vram_arena_start = 64 * 1024 * 1024;
        let vram_arena_size = (16384 - 96) * 1024 * 1024;
        let gart_base = 0x0000_0004_0000_0000;
        let gart_size = 128 * 1024 * 1024;

        Self {
            info,
            ip_summary,
            next_handle: 1,
            next_gart_va: gart_base + 0x20000,
            next_vram_off: vram_arena_start,
            vram_arena_start,
            vram_arena_size,
            vram_used: 0,
            gart_base,
            gart_size,
            gart_used: 0x11000,
            active_ptes: 17,
            wptr_dwords: 0,
            last_fence: 0,
            bos: HashMap::new(),
        }
    }
}

impl WinsysTransport for MockBackend {
    fn get_gpu_info(&mut self) -> Result<AMDGpuInfoOut, c_int> {
        Ok(self.info)
    }

    fn get_ip_blocks(&mut self) -> Result<AMDGpuIpDiscoverySummary, c_int> {
        Ok(self.ip_summary.clone())
    }

    fn get_mem_stats(&mut self) -> Result<AMDGpuMemStatsOut, c_int> {
        Ok(AMDGpuMemStatsOut {
            allocator_ready: 1,
            active_bo_count: self.bos.len() as u32,
            vram_arena_start: self.vram_arena_start,
            vram_arena_size: self.vram_arena_size,
            vram_used_bytes: self.vram_used,
            gart_aperture_base: self.gart_base,
            gart_aperture_size: self.gart_size,
            gart_used_bytes: self.gart_used,
            gart_table_phys_addr: 0x0000_0001_2000_0000,
            gart_pte_count: (self.gart_size / GPU_PAGE_SIZE) as u32,
            active_gart_ptes: self.active_ptes,
        })
    }

    fn get_ring_stats(&mut self) -> Result<AMDGpuRingStatsOut, c_int> {
        Ok(AMDGpuRingStatsOut {
            ring_ready: 1,
            ring_flags: RING_FLAG_READY | RING_FLAG_DRY_RUN_MODE,
            ring_size_dwords: 16384,
            doorbell_dword_offset: 0x0060,
            ring_gpu_addr: self.gart_base,
            ring_phys_addr: 0x0000_0001_2010_0000,
            wb_gpu_addr: self.gart_base + 0x10000,
            wb_phys_addr: 0x0000_0001_2011_0000,
            wptr_dwords: self.wptr_dwords,
            rptr_dwords: self.wptr_dwords,
            last_submitted_fence: self.last_fence,
            last_completed_fence: self.last_fence,
        })
    }

    fn alloc_bo(&mut self, size_bytes: u64, domain: u32, flags: u32) -> Result<AMDGpuAllocBoOut, c_int> {
        if size_bytes == 0 || size_bytes > MAX_SINGLE_BO_BYTES {
            return Err(-EINVAL);
        }
        let aligned = align_up(size_bytes, GPU_PAGE_SIZE).ok_or(-EINVAL)?;
        let pages = (aligned / GPU_PAGE_SIZE) as u32;
        let handle = self.next_handle;
        self.next_handle = self.next_handle.wrapping_add(1).max(1);

        let (gpu_addr, first_phys, bo_flags, backing) = match domain {
            BO_DOMAIN_GART => {
                if self.next_gart_va + aligned > self.gart_base + self.gart_size {
                    return Err(-ENOMEM);
                }
                let addr = self.next_gart_va;
                self.next_gart_va += aligned;
                self.gart_used += aligned;
                self.active_ptes += pages;
                let buf = vec![0u8; aligned as usize].into_boxed_slice();
                let phys = buf.as_ptr() as u64;
                (addr, phys, flags | BO_FLAG_MAPPABLE, Some(buf))
            }
            BO_DOMAIN_VRAM => {
                if self.next_vram_off + aligned > self.vram_arena_start + self.vram_arena_size {
                    return Err(-ENOMEM);
                }
                let addr = self.next_vram_off;
                self.next_vram_off += aligned;
                self.vram_used += aligned;
                let buf = vec![0u8; aligned as usize].into_boxed_slice();
                let phys = self.info.bar0_phys + addr;
                (addr, phys, flags | BO_FLAG_MAPPABLE, Some(buf))
            }
            _ => return Err(-EINVAL),
        };

        self.bos.insert(
            handle,
            MockBo {
                domain,
                aligned_size: aligned,
                gpu_addr,
                backing,
            },
        );

        Ok(AMDGpuAllocBoOut {
            handle,
            domain,
            aligned_size: aligned,
            gpu_addr,
            first_phys_addr: first_phys,
            page_count: pages,
            bo_flags,
        })
    }

    fn free_bo(&mut self, handle: u32) -> Result<(), c_int> {
        let bo = self.bos.remove(&handle).ok_or(-ENOENT)?;
        let pages = (bo.aligned_size / GPU_PAGE_SIZE) as u32;
        if bo.domain == BO_DOMAIN_GART {
            self.gart_used = self.gart_used.saturating_sub(bo.aligned_size);
            self.active_ptes = self.active_ptes.saturating_sub(pages);
        } else {
            self.vram_used = self.vram_used.saturating_sub(bo.aligned_size);
        }
        Ok(())
    }

    fn map_bo_raw(&mut self, handle: u32) -> Result<(u64, usize), c_int> {
        let bo = self.bos.get_mut(&handle).ok_or(-ENOENT)?;
        let slice = bo.backing.as_mut().ok_or(-ENOSYS)?;
        Ok((slice.as_mut_ptr() as u64, slice.len()))
    }

    fn unmap_bo_raw(&mut self, handle: u32, _addr: u64) -> Result<(), c_int> {
        if !self.bos.contains_key(&handle) {
            return Err(-ENOENT);
        }
        Ok(())
    }

    fn submit_cs(
        &mut self,
        ring_id: u32,
        ib_bo_handle: u32,
        ib_byte_offset: u32,
        ib_dword_count: u32,
        flags: u32,
    ) -> Result<AMDGpuSubmitCsOut, c_int> {
        if ring_id != RING_ID_GFX0 {
            return Err(-ENOSYS);
        }
        if ib_bo_handle != 0 {
            let bo = self.bos.get(&ib_bo_handle).ok_or(-ENOENT)?;
            if ib_dword_count == 0 || (ib_byte_offset & 3) != 0 {
                return Err(-EINVAL);
            }
            let end = u64::from(ib_byte_offset) + u64::from(ib_dword_count) * 4;
            if end > bo.aligned_size {
                return Err(-EINVAL);
            }
        } else if ib_dword_count != 0 || ib_byte_offset != 0 {
            return Err(-EINVAL);
        }

        let before = self.wptr_dwords;
        let use_rel = (flags & CS_FLAG_USE_RELEASE_MEM) != 0;
        let raw_dw = if ib_bo_handle != 0 { 4u64 } else { 1u64 } + if use_rel { 8u64 } else { 6u64 };
        let aligned_dw = align_up(raw_dw, 8).unwrap_or(16);
        self.wptr_dwords += aligned_dw;
        self.last_fence += 1;

        let mut out_flags = CS_OUT_FLAG_DRY_RUN_COMPLETED;
        if use_rel {
            out_flags |= CS_OUT_FLAG_USED_RELEASE_MEM;
        }

        Ok(AMDGpuSubmitCsOut {
            fence_seq: self.last_fence,
            ring_wptr_before: before,
            ring_wptr_after: self.wptr_dwords,
            dwords_emitted: aligned_dw as u32,
            submit_flags: out_flags,
        })
    }

    fn wait_fence(
        &mut self,
        ring_id: u32,
        fence_seq: u64,
        _timeout_ms: u32,
    ) -> Result<AMDGpuWaitFenceOut, c_int> {
        if ring_id != RING_ID_GFX0 {
            return Err(-ENOSYS);
        }
        let signaled = if fence_seq == 0 || self.last_fence >= fence_seq { 1 } else { 0 };
        Ok(AMDGpuWaitFenceOut {
            completed_seq: self.last_fence,
            signaled,
            elapsed_us: 0,
            status_flags: RING_FLAG_READY | RING_FLAG_DRY_RUN_MODE,
            reserved: 0,
        })
    }
}

// ============================================================================
// Opaque Handle Backing Objects
// ============================================================================

#[derive(Debug, Clone, Copy)]
struct RegisteredBo {
    kernel_handle: u32,
    gpu_addr: u64,
    aligned_size: u64,
}

#[derive(Debug, Clone, Copy)]
struct VaAlias {
    va_start: u64,
    size: u64,
    bo_handle: u32,
    bo_offset: u64,
}

struct DeviceInner {
    backend: Box<dyn WinsysTransport>,
    gpu_info: AMDGpuInfoOut,
    ip_summary: AMDGpuIpDiscoverySummary,
    bo_registry: HashMap<u32, RegisteredBo>,
    va_aliases: Vec<VaAlias>,
    next_va_cursor: u64,
}

pub struct AmdgpuDevice {
    inner: Mutex<DeviceInner>,
}

struct CpuMapState {
    map_count: u32,
    mapped_addr: u64,
}

pub struct AmdgpuBo {
    dev: Arc<AmdgpuDevice>,
    kernel_handle: u32,
    preferred_heap: u32,
    alloc_flags: u64,
    phys_alignment: u64,
    aligned_size: u64,
    gpu_addr: u64,
    cpu_map: Mutex<CpuMapState>,
    metadata: Mutex<AmdgpuBoMetadata>,
}

pub struct AmdgpuContext {
    dev: Arc<AmdgpuDevice>,
}

pub struct AmdgpuBoList {
    _dev: Arc<AmdgpuDevice>,
    _bo_handles: Vec<u32>,
}

pub struct AmdgpuVaRange {
    _dev: Arc<AmdgpuDevice>,
    _va_start: u64,
    _size: u64,
}

// ============================================================================
// Helpers
// ============================================================================

fn align_up(value: u64, align: u64) -> Option<u64> {
    if align <= 1 {
        return Some(value);
    }
    let rem = value % align;
    if rem == 0 {
        return Some(value);
    }
    value.checked_add(align - rem)
}

fn map_family_id(family: u32) -> u32 {
    match family {
        1 => AMDGPU_FAMILY_RV,
        2 => AMDGPU_FAMILY_NV,
        3 => AMDGPU_FAMILY_GC_11_0_0,
        4 => AMDGPU_FAMILY_GC_12_0_0,
        _ => AMDGPU_FAMILY_UNKNOWN,
    }
}

fn hw_ids_for_drm_ip(ip_type: u32) -> &'static [u16] {
    match ip_type {
        AMDGPU_HW_IP_GFX | AMDGPU_HW_IP_COMPUTE => &[11],
        AMDGPU_HW_IP_DMA => &[42, 43],
        AMDGPU_HW_IP_VCN_DEC | AMDGPU_HW_IP_VCN_ENC => &[12],
        _ => &[],
    }
}

fn mock_mode_env_enabled() -> bool {
    std::env::var("AMDMACGPU_DARWIN_MOCK")
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false)
}

fn probe_active_gpu_info_for_enum() -> Option<AMDGpuInfoOut> {
    if mock_mode_env_enabled() {
        return Some(MockBackend::new_navi32().info);
    }
    #[cfg(target_os = "macos")]
    {
        if let Ok(info) = crate::query_gpu_info() {
            return Some(info);
        }
    }
    None
}

fn resolve_ib_address(inner: &DeviceInner, ib_mc_address: u64, ib_dwords: u32) -> Result<(u32, u32), c_int> {
    if ib_mc_address == 0 && ib_dwords == 0 {
        return Ok((0, 0));
    }
    if ib_dwords == 0 || (ib_mc_address & 3) != 0 {
        return Err(-EINVAL);
    }
    let byte_len = u64::from(ib_dwords).checked_mul(4).ok_or(-EINVAL)?;
    let ib_end = ib_mc_address.checked_add(byte_len).ok_or(-EINVAL)?;

    for alias in &inner.va_aliases {
        let alias_end = alias.va_start.saturating_add(alias.size);
        if ib_mc_address >= alias.va_start && ib_end <= alias_end {
            let offset_in_bo = alias
                .bo_offset
                .checked_add(ib_mc_address - alias.va_start)
                .ok_or(-EINVAL)?;
            let offset_u32 = u32::try_from(offset_in_bo).map_err(|_| -EINVAL)?;
            return Ok((alias.bo_handle, offset_u32));
        }
    }

    for bo in inner.bo_registry.values() {
        let bo_end = bo.gpu_addr.saturating_add(bo.aligned_size);
        if ib_mc_address >= bo.gpu_addr && ib_end <= bo_end {
            let offset_u32 = u32::try_from(ib_mc_address - bo.gpu_addr).map_err(|_| -EINVAL)?;
            return Ok((bo.kernel_handle, offset_u32));
        }
    }

    Err(-ENOENT)
}

fn timeout_ns_to_ms(timeout_ns: u64) -> u32 {
    if timeout_ns == 0 {
        return 0;
    }
    if timeout_ns == AMDGPU_TIMEOUT_INFINITE {
        return 5000;
    }
    let ms = timeout_ns.div_ceil(1_000_000);
    ms.min(5000) as u32
}

fn init_device_with_backend(
    mut backend: Box<dyn WinsysTransport>,
    major_version: *mut u32,
    minor_version: *mut u32,
    device_handle: *mut *mut AmdgpuDevice,
) -> c_int {
    if device_handle.is_null() {
        return -EINVAL;
    }

    let gpu_info = match backend.get_gpu_info() {
        Ok(i) => i,
        Err(e) => return e,
    };
    let ip_summary = backend.get_ip_blocks().unwrap_or_default();

    let dev = Arc::new(AmdgpuDevice {
        inner: Mutex::new(DeviceInner {
            backend,
            gpu_info,
            ip_summary,
            bo_registry: HashMap::new(),
            va_aliases: Vec::new(),
            next_va_cursor: VA_POOL_START,
        }),
    });

    unsafe {
        if !major_version.is_null() {
            *major_version = AMDGPU_DRM_MAJOR;
        }
        if !minor_version.is_null() {
            *minor_version = AMDGPU_DRM_MINOR;
        }
        *device_handle = Arc::into_raw(dev) as *mut AmdgpuDevice;
    }
    0
}

unsafe fn borrow_device(dev: *mut AmdgpuDevice) -> Option<Arc<AmdgpuDevice>> {
    if dev.is_null() {
        return None;
    }
    Arc::increment_strong_count(dev);
    Some(Arc::from_raw(dev))
}

// ============================================================================
// Exported xf86drm.h Compatibility Entry Points (for Mesa RADV enumeration)
// ============================================================================

#[no_mangle]
pub extern "C" fn drmDarwinOpenRenderNode(path: *const c_char) -> c_int {
    if path.is_null() {
        return -EINVAL;
    }
    let Ok(s) = (unsafe { CStr::from_ptr(path) }).to_str() else {
        return -EINVAL;
    };
    if s != AMDGPU_DARWIN_RENDER_NODE {
        return -ENOENT;
    }
    if mock_mode_env_enabled() {
        return AMDGPU_DARWIN_MOCK_FD;
    }
    #[cfg(target_os = "macos")]
    {
        if crate::query_gpu_info().is_ok() {
            return AMDGPU_DARWIN_LIVE_FD;
        }
    }
    -ENODEV
}

#[no_mangle]
pub extern "C" fn drmDarwinCloseRenderNode(fd: c_int) -> c_int {
    if fd == AMDGPU_DARWIN_LIVE_FD || fd == AMDGPU_DARWIN_MOCK_FD {
        0
    } else {
        -EINVAL
    }
}

#[no_mangle]
pub extern "C" fn drmGetVersion(fd: c_int) -> *mut DrmVersion {
    if fd != AMDGPU_DARWIN_LIVE_FD && fd != AMDGPU_DARWIN_MOCK_FD && fd < 0 {
        return std::ptr::null_mut();
    }

    let name = CString::new("amdgpu").unwrap();
    let date = CString::new("20261228").unwrap();
    let desc = CString::new("AMDMacGPU Darwin IOKit Winsys").unwrap();

    let mut raw = Box::new(DrmVersion {
        version_major: AMDGPU_DRM_MAJOR as c_int,
        version_minor: AMDGPU_DRM_MINOR as c_int,
        version_patchlevel: 0,
        name_len: name.as_bytes().len() as c_int,
        name: name.as_ptr() as *mut c_char,
        date_len: date.as_bytes().len() as c_int,
        date: date.as_ptr() as *mut c_char,
        desc_len: desc.as_bytes().len() as c_int,
        desc: desc.as_ptr() as *mut c_char,
    });
    let ptr: *mut DrmVersion = &mut *raw;

    let owned = OwnedDrmVersion {
        _name: name,
        _date: date,
        _desc: desc,
        _raw: raw,
    };
    if let Ok(mut map) = version_allocs().lock() {
        map.insert(ptr as usize, owned);
    }
    ptr
}

#[no_mangle]
pub extern "C" fn drmFreeVersion(v: *mut DrmVersion) {
    if v.is_null() {
        return;
    }
    if let Ok(mut map) = version_allocs().lock() {
        let _ = map.remove(&(v as usize));
    }
}

#[no_mangle]
pub extern "C" fn drmGetDevices2(
    _flags: u32,
    devices: *mut *mut DrmDevice,
    max_devices: c_int,
) -> c_int {
    let Some(info) = probe_active_gpu_info_for_enum() else {
        return 0;
    };

    if devices.is_null() || max_devices <= 0 {
        return 1;
    }

    let render_path = CString::new(AMDGPU_DARWIN_RENDER_NODE).unwrap();
    let mut nodes = Box::new([std::ptr::null_mut(); DRM_NODE_MAX]);
    nodes[DRM_NODE_RENDER] = render_path.as_ptr() as *mut c_char;

    let mut bus_info = Box::new(DrmPciBusInfo {
        domain: 0,
        bus: 3,
        dev: 0,
        func: 0,
    });
    let mut dev_info = Box::new(DrmPciDeviceInfo {
        vendor_id: info.vendor_id,
        device_id: info.device_id,
        subvendor_id: info.vendor_id,
        subdevice_id: info.device_id,
        revision_id: info.revision_id,
    });

    let mut raw = Box::new(DrmDevice {
        nodes: nodes.as_mut_ptr(),
        available_nodes: 1 << DRM_NODE_RENDER,
        bustype: DRM_BUS_PCI,
        businfo_pci: &mut *bus_info,
        deviceinfo_pci: &mut *dev_info,
    });
    let ptr: *mut DrmDevice = &mut *raw;

    let owned = OwnedDrmDevice {
        _render_path: render_path,
        _nodes: nodes,
        _bus_info: bus_info,
        _dev_info: dev_info,
        _raw: raw,
    };
    if let Ok(mut map) = device_allocs().lock() {
        map.insert(ptr as usize, owned);
    }

    unsafe {
        *devices = ptr;
    }
    1
}

#[no_mangle]
pub extern "C" fn drmFreeDevices(devices: *mut *mut DrmDevice, count: c_int) {
    if devices.is_null() || count <= 0 {
        return;
    }
    if let Ok(mut map) = device_allocs().lock() {
        for idx in 0..(count as usize) {
            let ptr = unsafe { *devices.add(idx) };
            if !ptr.is_null() {
                let _ = map.remove(&(ptr as usize));
            }
        }
    }
}

#[no_mangle]
pub extern "C" fn drmIoctl(_fd: c_int, _request: c_ulong, _arg: *mut c_void) -> c_int {
    -ENOSYS
}

// ============================================================================
// Exported libdrm_amdgpu C ABI Entry Points
// ============================================================================

#[no_mangle]
pub extern "C" fn amdgpu_darwin_device_initialize_mock(
    major_version: *mut u32,
    minor_version: *mut u32,
    device_handle: *mut *mut AmdgpuDevice,
) -> c_int {
    let backend: Box<dyn WinsysTransport> = Box::new(MockBackend::new_navi32());
    init_device_with_backend(backend, major_version, minor_version, device_handle)
}

#[no_mangle]
pub extern "C" fn amdgpu_device_initialize(
    fd: c_int,
    major_version: *mut u32,
    minor_version: *mut u32,
    device_handle: *mut *mut AmdgpuDevice,
) -> c_int {
    if fd == AMDGPU_DARWIN_MOCK_FD || mock_mode_env_enabled() {
        return amdgpu_darwin_device_initialize_mock(major_version, minor_version, device_handle);
    }

    #[cfg(target_os = "macos")]
    {
        match LiveIokitBackend::open() {
            Ok(b) => init_device_with_backend(Box::new(b), major_version, minor_version, device_handle),
            Err(e) => e,
        }
    }
    #[cfg(not(target_os = "macos"))]
    {
        let _ = (major_version, minor_version, device_handle);
        -ENODEV
    }
}

#[no_mangle]
pub extern "C" fn amdgpu_device_deinitialize(device_handle: *mut AmdgpuDevice) -> c_int {
    if device_handle.is_null() {
        return -EINVAL;
    }
    unsafe {
        drop(Arc::from_raw(device_handle));
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_query_gpu_info(
    dev: *mut AmdgpuDevice,
    info: *mut AmdgpuGpuInfo,
) -> c_int {
    if dev.is_null() || info.is_null() {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };
    let Ok(inner) = dev_arc.inner.lock() else {
        return -EIO;
    };

    let mut out = AmdgpuGpuInfo::default();
    out.asic_id = u32::from(inner.gpu_info.device_id);
    out.chip_rev = u32::from(inner.gpu_info.revision_id);
    out.pci_rev_id = u32::from(inner.gpu_info.revision_id);
    out.family_id = map_family_id(inner.gpu_info.family);
    if inner.gpu_info.is_apu != 0 {
        out.ids_flags |= AMDGPU_IDS_FLAGS_FUSION;
    }
    out.num_hw_gfx_contexts = 8;
    out.gpu_counter_freq = 100_000;

    unsafe {
        *info = out;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_query_info(
    dev: *mut AmdgpuDevice,
    info_id: c_uint,
    size: c_uint,
    value: *mut c_void,
) -> c_int {
    if dev.is_null() || value.is_null() {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };
    let Ok(mut inner) = dev_arc.inner.lock() else {
        return -EIO;
    };

    match info_id {
        AMDGPU_INFO_ACCEL_WORKING => {
            if (size as usize) < std::mem::size_of::<u32>() {
                return -EINVAL;
            }
            let working: u32 = inner
                .backend
                .get_ring_stats()
                .map(|r| u32::from(r.ring_ready != 0))
                .unwrap_or(0);
            unsafe {
                *(value as *mut u32) = working;
            }
            0
        }
        AMDGPU_INFO_MEMORY => {
            if (size as usize) < std::mem::size_of::<DrmAmdgpuMemoryInfo>() {
                return -EINVAL;
            }
            let stats = match inner.backend.get_mem_stats() {
                Ok(s) => s,
                Err(e) => return e,
            };

            let vram_total = u64::from(inner.gpu_info.vram_size_mb) * 1024 * 1024;
            let cpu_vis_total = inner.gpu_info.bar0_size.min(vram_total);
            let cpu_vis_usable = stats.vram_arena_size.min(cpu_vis_total);

            let mem = DrmAmdgpuMemoryInfo {
                vram: DrmAmdgpuHeapInfo {
                    total_heap_size: vram_total,
                    usable_heap_size: stats.vram_arena_size,
                    heap_usage: stats.vram_used_bytes,
                    max_allocation: MAX_SINGLE_BO_BYTES.min(stats.vram_arena_size),
                },
                cpu_accessible_vram: DrmAmdgpuHeapInfo {
                    total_heap_size: cpu_vis_total,
                    usable_heap_size: cpu_vis_usable,
                    heap_usage: stats.vram_used_bytes.min(cpu_vis_usable),
                    max_allocation: MAX_SINGLE_BO_BYTES.min(cpu_vis_usable),
                },
                gtt: DrmAmdgpuHeapInfo {
                    total_heap_size: stats.gart_aperture_size,
                    usable_heap_size: stats.gart_aperture_size,
                    heap_usage: stats.gart_used_bytes,
                    max_allocation: MAX_SINGLE_BO_BYTES.min(stats.gart_aperture_size),
                },
            };
            unsafe {
                *(value as *mut DrmAmdgpuMemoryInfo) = mem;
            }
            0
        }
        _ => -ENOSYS,
    }
}

#[no_mangle]
pub extern "C" fn amdgpu_query_hw_ip_count(
    dev: *mut AmdgpuDevice,
    ip_type: c_uint,
    count: *mut u32,
) -> c_int {
    if dev.is_null() || count.is_null() {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };
    let Ok(inner) = dev_arc.inner.lock() else {
        return -EIO;
    };

    let hw_ids = hw_ids_for_drm_ip(ip_type);
    let matches = inner
        .ip_summary
        .blocks
        .iter()
        .filter(|b| hw_ids.contains(&b.hw_id))
        .count() as u32;

    unsafe {
        *count = matches;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_query_hw_ip_info(
    dev: *mut AmdgpuDevice,
    ip_type: c_uint,
    ip_instance: c_uint,
    info: *mut DrmAmdgpuInfoHwIp,
) -> c_int {
    if dev.is_null() || info.is_null() {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };
    let Ok(mut inner) = dev_arc.inner.lock() else {
        return -EIO;
    };

    let hw_ids = hw_ids_for_drm_ip(ip_type);
    let found = inner
        .ip_summary
        .blocks
        .iter()
        .filter(|b| hw_ids.contains(&b.hw_id))
        .nth(ip_instance as usize)
        .copied();

    let Some(block) = found else {
        return -ENOENT;
    };

    let gfx_ring_ready = inner
        .backend
        .get_ring_stats()
        .map(|r| r.ring_ready != 0)
        .unwrap_or(false);

    let available_rings = match ip_type {
        AMDGPU_HW_IP_GFX | AMDGPU_HW_IP_COMPUTE if gfx_ring_ready => 0x1,
        _ => 0,
    };

    let ip_ver = ((u32::from(block.major) & 0xFF) << 16)
        | ((u32::from(block.minor) & 0xFF) << 8)
        | (u32::from(block.revision) & 0xFF);

    let out = DrmAmdgpuInfoHwIp {
        hw_ip_version_major: u32::from(block.major),
        hw_ip_version_minor: u32::from(block.minor),
        capabilities_flags: 0,
        ib_start_alignment: 32,
        ib_size_alignment: 4,
        available_rings,
        ip_discovery_version: ip_ver,
    };

    unsafe {
        *info = out;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_alloc(
    dev: *mut AmdgpuDevice,
    alloc_buffer: *mut AmdgpuBoAllocRequest,
    buf_handle: *mut *mut AmdgpuBo,
) -> c_int {
    if dev.is_null() || alloc_buffer.is_null() || buf_handle.is_null() {
        return -EINVAL;
    }
    let req = unsafe { *alloc_buffer };
    if req.alloc_size == 0 {
        return -EINVAL;
    }

    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };

    let kernel_domain = if (req.preferred_heap & AMDGPU_GEM_DOMAIN_GTT) != 0 {
        BO_DOMAIN_GART
    } else if (req.preferred_heap & AMDGPU_GEM_DOMAIN_VRAM) != 0 {
        BO_DOMAIN_VRAM
    } else {
        BO_DOMAIN_GART
    };

    let mut kernel_flags: u32 = 0;
    if (req.flags & AMDGPU_GEM_CREATE_NO_CPU_ACCESS) == 0 {
        kernel_flags |= BO_FLAG_CPU_ACCESS;
    }
    if (req.flags & AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED) != 0 {
        kernel_flags |= BO_FLAG_CPU_ACCESS;
    }
    if (req.flags & AMDGPU_GEM_CREATE_VRAM_CLEARED) != 0 || kernel_domain == BO_DOMAIN_GART {
        kernel_flags |= BO_FLAG_ZERO_INIT;
    }

    let allocated = {
        let Ok(mut inner) = dev_arc.inner.lock() else {
            return -EIO;
        };
        let out = match inner.backend.alloc_bo(req.alloc_size, kernel_domain, kernel_flags) {
            Ok(o) => o,
            Err(e) => return e,
        };
        inner.bo_registry.insert(
            out.handle,
            RegisteredBo {
                kernel_handle: out.handle,
                gpu_addr: out.gpu_addr,
                aligned_size: out.aligned_size,
            },
        );
        out
    };

    let bo = Box::new(AmdgpuBo {
        dev: dev_arc,
        kernel_handle: allocated.handle,
        preferred_heap: req.preferred_heap,
        alloc_flags: req.flags,
        phys_alignment: req.phys_alignment.max(GPU_PAGE_SIZE),
        aligned_size: allocated.aligned_size,
        gpu_addr: allocated.gpu_addr,
        cpu_map: Mutex::new(CpuMapState {
            map_count: 0,
            mapped_addr: 0,
        }),
        metadata: Mutex::new(AmdgpuBoMetadata::default()),
    });

    unsafe {
        *buf_handle = Box::into_raw(bo);
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_free(buf_handle: *mut AmdgpuBo) -> c_int {
    if buf_handle.is_null() {
        return 0;
    }

    let bo = unsafe { Box::from_raw(buf_handle) };
    let Ok(mut inner) = bo.dev.inner.lock() else {
        return -EIO;
    };

    if let Ok(mut map) = bo.cpu_map.lock() {
        if map.map_count > 0 && map.mapped_addr != 0 {
            let _ = inner.backend.unmap_bo_raw(bo.kernel_handle, map.mapped_addr);
            map.map_count = 0;
            map.mapped_addr = 0;
        }
    }

    inner.va_aliases.retain(|a| a.bo_handle != bo.kernel_handle);
    inner.bo_registry.remove(&bo.kernel_handle);

    match inner.backend.free_bo(bo.kernel_handle) {
        Ok(()) => 0,
        Err(e) => e,
    }
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_cpu_map(buf_handle: *mut AmdgpuBo, cpu: *mut *mut c_void) -> c_int {
    if buf_handle.is_null() || cpu.is_null() {
        return -EINVAL;
    }
    let bo = unsafe { &*buf_handle };
    let Ok(mut map) = bo.cpu_map.lock() else {
        return -EIO;
    };

    if map.map_count > 0 && map.mapped_addr != 0 {
        map.map_count = map.map_count.saturating_add(1);
        unsafe {
            *cpu = map.mapped_addr as *mut c_void;
        }
        return 0;
    }

    let Ok(mut inner) = bo.dev.inner.lock() else {
        return -EIO;
    };
    let (addr, _len) = match inner.backend.map_bo_raw(bo.kernel_handle) {
        Ok(m) => m,
        Err(e) => return e,
    };

    map.mapped_addr = addr;
    map.map_count = 1;
    unsafe {
        *cpu = addr as *mut c_void;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_cpu_unmap(buf_handle: *mut AmdgpuBo) -> c_int {
    if buf_handle.is_null() {
        return -EINVAL;
    }
    let bo = unsafe { &*buf_handle };
    let Ok(mut map) = bo.cpu_map.lock() else {
        return -EIO;
    };

    if map.map_count == 0 {
        return -EINVAL;
    }
    map.map_count -= 1;
    if map.map_count > 0 {
        return 0;
    }

    let addr = map.mapped_addr;
    map.mapped_addr = 0;

    let Ok(mut inner) = bo.dev.inner.lock() else {
        return -EIO;
    };
    match inner.backend.unmap_bo_raw(bo.kernel_handle, addr) {
        Ok(()) => 0,
        Err(e) => e,
    }
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_query_info(
    buf_handle: *mut AmdgpuBo,
    info: *mut AmdgpuBoInfo,
) -> c_int {
    if buf_handle.is_null() || info.is_null() {
        return -EINVAL;
    }
    let bo = unsafe { &*buf_handle };
    let metadata = bo.metadata.lock().map(|m| *m).unwrap_or_default();

    unsafe {
        *info = AmdgpuBoInfo {
            alloc_size: bo.aligned_size,
            phys_alignment: bo.phys_alignment,
            preferred_heap: bo.preferred_heap,
            alloc_flags: bo.alloc_flags,
            metadata,
        };
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_set_metadata(
    buf_handle: *mut AmdgpuBo,
    info: *mut AmdgpuBoMetadata,
) -> c_int {
    if buf_handle.is_null() || info.is_null() {
        return -EINVAL;
    }
    let bo = unsafe { &*buf_handle };
    let Ok(mut meta) = bo.metadata.lock() else {
        return -EIO;
    };
    *meta = unsafe { *info };
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_darwin_bo_get_gpu_addr(
    buf_handle: *mut AmdgpuBo,
    gpu_addr_out: *mut u64,
) -> c_int {
    if buf_handle.is_null() || gpu_addr_out.is_null() {
        return -EINVAL;
    }
    let bo = unsafe { &*buf_handle };
    unsafe {
        *gpu_addr_out = bo.gpu_addr;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_va_range_alloc(
    dev: *mut AmdgpuDevice,
    _va_range_type: c_uint,
    size: u64,
    va_base_alignment: u64,
    va_base_required: u64,
    va_base_allocated: *mut u64,
    va_range_handle: *mut *mut AmdgpuVaRange,
    _flags: u64,
) -> c_int {
    if dev.is_null() || va_base_allocated.is_null() || va_range_handle.is_null() || size == 0 {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };
    let Some(aligned_size) = align_up(size, GPU_PAGE_SIZE) else {
        return -EINVAL;
    };
    let align = va_base_alignment.max(GPU_PAGE_SIZE);

    let allocated = {
        let Ok(mut inner) = dev_arc.inner.lock() else {
            return -EIO;
        };
        if va_base_required != 0 {
            va_base_required
        } else {
            let Some(addr) = align_up(inner.next_va_cursor, align) else {
                return -ENOMEM;
            };
            let Some(next) = addr.checked_add(aligned_size) else {
                return -ENOMEM;
            };
            inner.next_va_cursor = next;
            addr
        }
    };

    let range = Box::new(AmdgpuVaRange {
        _dev: dev_arc,
        _va_start: allocated,
        _size: aligned_size,
    });

    unsafe {
        *va_base_allocated = allocated;
        *va_range_handle = Box::into_raw(range);
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_va_range_free(va_range_handle: *mut AmdgpuVaRange) -> c_int {
    if va_range_handle.is_null() {
        return 0;
    }
    unsafe {
        drop(Box::from_raw(va_range_handle));
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_va_op(
    bo: *mut AmdgpuBo,
    offset: u64,
    size: u64,
    addr: u64,
    _flags: u64,
    ops: u32,
) -> c_int {
    if bo.is_null() || size == 0 || addr == 0 {
        return -EINVAL;
    }
    let bo_ref = unsafe { &*bo };
    let Ok(mut inner) = bo_ref.dev.inner.lock() else {
        return -EIO;
    };

    match ops {
        AMDGPU_VA_OP_MAP | AMDGPU_VA_OP_REPLACE => {
            let end_in_bo = match offset.checked_add(size) {
                Some(e) => e,
                None => return -EINVAL,
            };
            if end_in_bo > bo_ref.aligned_size {
                return -EINVAL;
            }
            inner.va_aliases.retain(|a| a.va_start != addr);
            inner.va_aliases.push(VaAlias {
                va_start: addr,
                size,
                bo_handle: bo_ref.kernel_handle,
                bo_offset: offset,
            });
            0
        }
        AMDGPU_VA_OP_UNMAP | AMDGPU_VA_OP_CLEAR => {
            inner
                .va_aliases
                .retain(|a| !(a.va_start == addr && a.bo_handle == bo_ref.kernel_handle));
            0
        }
        _ => -EINVAL,
    }
}

#[no_mangle]
pub extern "C" fn amdgpu_cs_ctx_create(
    dev: *mut AmdgpuDevice,
    context: *mut *mut AmdgpuContext,
) -> c_int {
    if dev.is_null() || context.is_null() {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };
    let ctx = Box::new(AmdgpuContext { dev: dev_arc });
    unsafe {
        *context = Box::into_raw(ctx);
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_cs_ctx_free(context: *mut AmdgpuContext) -> c_int {
    if context.is_null() {
        return 0;
    }
    unsafe {
        drop(Box::from_raw(context));
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_list_create(
    dev: *mut AmdgpuDevice,
    number_of_resources: u32,
    resources: *mut *mut AmdgpuBo,
    _resource_prios: *mut u8,
    result: *mut *mut AmdgpuBoList,
) -> c_int {
    if dev.is_null() || result.is_null() {
        return -EINVAL;
    }
    if number_of_resources > 0 && resources.is_null() {
        return -EINVAL;
    }
    let Some(dev_arc) = (unsafe { borrow_device(dev) }) else {
        return -EINVAL;
    };

    let mut handles = Vec::with_capacity(number_of_resources as usize);
    for idx in 0..(number_of_resources as usize) {
        let bo_ptr = unsafe { *resources.add(idx) };
        if bo_ptr.is_null() {
            return -EINVAL;
        }
        handles.push(unsafe { (*bo_ptr).kernel_handle });
    }

    let list = Box::new(AmdgpuBoList {
        _dev: dev_arc,
        _bo_handles: handles,
    });
    unsafe {
        *result = Box::into_raw(list);
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_list_destroy(handle: *mut AmdgpuBoList) -> c_int {
    if handle.is_null() {
        return 0;
    }
    unsafe {
        drop(Box::from_raw(handle));
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_cs_submit(
    context: *mut AmdgpuContext,
    flags: u64,
    ibs_request: *mut AmdgpuCsRequest,
    number_of_requests: u32,
) -> c_int {
    if context.is_null() || ibs_request.is_null() || number_of_requests == 0 {
        return -EINVAL;
    }
    let ctx = unsafe { &*context };
    let Ok(mut inner) = ctx.dev.inner.lock() else {
        return -EIO;
    };

    for req_idx in 0..(number_of_requests as usize) {
        let req = unsafe { &mut *ibs_request.add(req_idx) };
        let ring_id = match req.ip_type {
            AMDGPU_HW_IP_GFX | AMDGPU_HW_IP_COMPUTE => RING_ID_GFX0,
            _ => return -ENOSYS,
        };

        let merged_flags = flags | req.flags;
        let mut kernel_cs_flags: u32 = 0;
        if (merged_flags & AMDGPU_CS_FLAG_USE_RELEASE_MEM) != 0 {
            kernel_cs_flags |= CS_FLAG_USE_RELEASE_MEM;
        }
        if (merged_flags & AMDGPU_CS_FLAG_DRY_RUN_ONLY) != 0 {
            kernel_cs_flags |= CS_FLAG_DRY_RUN_ONLY;
        }

        let mut last_seq: u64 = 0;

        if req.number_of_ibs == 0 {
            let out = match inner.backend.submit_cs(ring_id, 0, 0, 0, kernel_cs_flags) {
                Ok(o) => o,
                Err(e) => return e,
            };
            last_seq = out.fence_seq;
        } else {
            if req.ibs.is_null() {
                return -EINVAL;
            }
            for ib_idx in 0..(req.number_of_ibs as usize) {
                let ib = unsafe { *req.ibs.add(ib_idx) };
                let (bo_handle, byte_offset) = match resolve_ib_address(&inner, ib.ib_mc_address, ib.size) {
                    Ok(resolved) => resolved,
                    Err(e) => return e,
                };
                let out = match inner
                    .backend
                    .submit_cs(ring_id, bo_handle, byte_offset, ib.size, kernel_cs_flags)
                {
                    Ok(o) => o,
                    Err(e) => return e,
                };
                last_seq = out.fence_seq;
            }
        }

        req.seq_no = last_seq;
    }

    0
}

#[no_mangle]
pub extern "C" fn amdgpu_cs_query_fence_status(
    fence: *mut AmdgpuCsFence,
    timeout_ns: u64,
    _flags: u32,
    expired: *mut u32,
) -> c_int {
    if fence.is_null() || expired.is_null() {
        return -EINVAL;
    }
    let f = unsafe { *fence };
    if f.context.is_null() {
        return -EINVAL;
    }
    let ring_id = match f.ip_type {
        AMDGPU_HW_IP_GFX | AMDGPU_HW_IP_COMPUTE => RING_ID_GFX0,
        _ => return -ENOSYS,
    };

    let ctx = unsafe { &*f.context };
    let Ok(mut inner) = ctx.dev.inner.lock() else {
        return -EIO;
    };

    let timeout_ms = timeout_ns_to_ms(timeout_ns);
    let out = match inner.backend.wait_fence(ring_id, f.fence, timeout_ms) {
        Ok(o) => o,
        Err(e) => return e,
    };

    unsafe {
        *expired = u32::from(out.signaled != 0);
    }
    0
}

#[no_mangle]
pub extern "C" fn amdgpu_cs_wait_fences(
    fences: *mut AmdgpuCsFence,
    fence_count: u32,
    wait_all: bool,
    timeout_ns: u64,
    status: *mut u32,
    first: *mut u32,
) -> c_int {
    if fences.is_null() || fence_count == 0 || status.is_null() {
        return -EINVAL;
    }

    let mut all_signaled = true;
    let mut first_signaled: Option<u32> = None;

    for idx in 0..fence_count {
        let mut expired: u32 = 0;
        let rc = amdgpu_cs_query_fence_status(
            unsafe { fences.add(idx as usize) },
            timeout_ns,
            0,
            &mut expired,
        );
        if rc != 0 {
            return rc;
        }
        if expired != 0 {
            if first_signaled.is_none() {
                first_signaled = Some(idx);
            }
            if !wait_all {
                unsafe {
                    *status = 1;
                    if !first.is_null() {
                        *first = idx;
                    }
                }
                return 0;
            }
        } else {
            all_signaled = false;
        }
    }

    unsafe {
        *status = u32::from(if wait_all { all_signaled } else { first_signaled.is_some() });
        if !first.is_null() {
            *first = first_signaled.unwrap_or(0);
        }
    }
    0
}

// ============================================================================
// Rust Unit Tests (ABI Layout + End-to-End Mock Winsys & xf86drm Flow)
// ============================================================================

// ---------------------------------------------------------------------------
// libdrm / libdrm_amdgpu surface required by Mesa (declared by the real
// xf86drm.h, xf86drmMode-independent, and libdrm/amdgpu.h).
// Darwin has no DRM syncobjs and no device-node enumeration. These report that
// explicitly (-ENOTSUP / -ENODEV / NULL) so Mesa takes its documented
// "unsupported" paths instead of crashing on an unresolved symbol.
// ---------------------------------------------------------------------------

// errno values differ by platform (ENOSYS is 78 on macOS, 38 on Linux).
const ENOTSUP_ERR: c_int = if cfg!(target_os = "macos") { 45 } else { 95 };

// dev_t is a 32-bit int on Darwin and 64-bit on Linux glibc.
#[cfg(target_os = "macos")]
type DevT = i32;
#[cfg(not(target_os = "macos"))]
type DevT = u64;

// libdrm's struct amdgpu_heap_info (three fields; distinct from the kernel struct).
#[repr(C)]
pub struct AmdgpuHeapInfoOut {
    pub heap_size: u64,
    pub heap_usage: u64,
    pub max_allocation: u64,
}

#[no_mangle]
pub extern "C" fn drmGetCap(_fd: c_int, _capability: u64, value: *mut u64) -> c_int {
    if !value.is_null() {
        unsafe { *value = 0 };
    }
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjCreate(_fd: c_int, _flags: u32, _handle: *mut u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjDestroy(_fd: c_int, _handle: u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjHandleToFD(_fd: c_int, _handle: u32, _obj_fd: *mut c_int) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjFDToHandle(_fd: c_int, _obj_fd: c_int, _handle: *mut u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjImportSyncFile(_fd: c_int, _handle: u32, _sync_file_fd: c_int) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjExportSyncFile(_fd: c_int, _handle: u32, _sync_file_fd: *mut c_int) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjWait(
    _fd: c_int,
    _handles: *mut u32,
    _num_handles: c_uint,
    _timeout_nsec: i64,
    _flags: c_uint,
    _first_signaled: *mut u32,
) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjReset(_fd: c_int, _handles: *const u32, _handle_count: u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjSignal(_fd: c_int, _handles: *const u32, _handle_count: u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjTimelineSignal(
    _fd: c_int,
    _handles: *const u32,
    _points: *mut u64,
    _handle_count: u32,
) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjTimelineWait(
    _fd: c_int,
    _handles: *mut u32,
    _points: *mut u64,
    _num_handles: c_uint,
    _timeout_nsec: i64,
    _flags: c_uint,
    _first_signaled: *mut u32,
) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjQuery(_fd: c_int, _handles: *mut u32, _points: *mut u64, _handle_count: u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjQuery2(
    _fd: c_int,
    _handles: *mut u32,
    _points: *mut u64,
    _handle_count: u32,
    _flags: u32,
) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjTransfer(
    _fd: c_int,
    _dst_handle: u32,
    _dst_point: u64,
    _src_handle: u32,
    _src_point: u64,
    _flags: u32,
) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn drmSyncobjEventfd(_fd: c_int, _handle: u32, _point: u64, _ev_fd: c_int, _flags: u32) -> c_int {
    -ENOTSUP_ERR
}

// Device-node enumeration: Darwin exposes no DRM device nodes to this shim.
#[no_mangle]
pub extern "C" fn drmGetDevice2(_fd: c_int, _flags: u32, device: *mut *mut DrmDevice) -> c_int {
    if !device.is_null() {
        unsafe { *device = std::ptr::null_mut() };
    }
    -ENODEV
}

#[no_mangle]
pub extern "C" fn drmGetDeviceFromDevId(_dev_id: DevT, _flags: u32, device: *mut *mut DrmDevice) -> c_int {
    if !device.is_null() {
        unsafe { *device = std::ptr::null_mut() };
    }
    -ENODEV
}

#[no_mangle]
pub extern "C" fn drmFreeDevice(device: *mut *mut DrmDevice) {
    if !device.is_null() {
        unsafe { *device = std::ptr::null_mut() };
    }
}

#[no_mangle]
pub extern "C" fn drmDevicesEqual(a: *mut DrmDevice, b: *mut DrmDevice) -> c_int {
    (!a.is_null() && a == b) as c_int
}

#[no_mangle]
pub extern "C" fn drmGetFormatModifierName(_modifier: u64) -> *mut c_char {
    std::ptr::null_mut()
}

// libdrm_amdgpu: the shim has no DRM fd for an IOKit-backed device.
#[no_mangle]
pub extern "C" fn amdgpu_device_get_fd(_dev: *mut AmdgpuDevice) -> c_int {
    -1
}

// Reuses the same memory accounting as AMDGPU_INFO_MEMORY, so RADV's heap
// selection sees the same numbers through either query.
#[no_mangle]
pub extern "C" fn amdgpu_query_heap_info(
    dev: *mut AmdgpuDevice,
    heap: u32,
    flags: u32,
    info: *mut AmdgpuHeapInfoOut,
) -> c_int {
    if dev.is_null() || info.is_null() {
        return -EINVAL;
    }
    let dev = unsafe { &*dev };
    let mut inner = match dev.inner.lock() {
        Ok(guard) => guard,
        Err(_) => return -EINVAL,
    };
    let stats = match inner.backend.get_mem_stats() {
        Ok(s) => s,
        Err(e) => return e,
    };
    let vram_total = u64::from(inner.gpu_info.vram_size_mb) * 1024 * 1024;
    let cpu_vis_total = inner.gpu_info.bar0_size.min(vram_total);
    let cpu_vis_usable = stats.vram_arena_size.min(cpu_vis_total);

    let (heap_size, heap_usage, usable) = if heap == AMDGPU_GEM_DOMAIN_VRAM {
        if u64::from(flags) & AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED != 0 {
            (cpu_vis_total, stats.vram_used_bytes.min(cpu_vis_usable), cpu_vis_usable)
        } else {
            (vram_total, stats.vram_used_bytes, stats.vram_arena_size)
        }
    } else if heap == AMDGPU_GEM_DOMAIN_GTT {
        (stats.gart_aperture_size, stats.gart_used_bytes, stats.gart_aperture_size)
    } else {
        return -EINVAL;
    };

    let out = AmdgpuHeapInfoOut {
        heap_size,
        heap_usage,
        max_allocation: MAX_SINGLE_BO_BYTES.min(usable),
    };
    unsafe { *info = out };
    0
}

// Shared BO export/import needs a DRM fd and dma-buf; Darwin has neither.
#[no_mangle]
pub extern "C" fn amdgpu_bo_export(_bo: *mut AmdgpuBo, _ty: c_int, _shared_handle: *mut u32) -> c_int {
    -ENOTSUP_ERR
}

#[no_mangle]
pub extern "C" fn amdgpu_bo_import(
    _dev: *mut AmdgpuDevice,
    _ty: c_int,
    _shared_handle: u32,
    _output: *mut c_void,
) -> c_int {
    -ENOTSUP_ERR
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::PM4_NOP_PACKET;
    use std::mem::{offset_of, size_of};

    #[test]
    fn libdrm_structs_match_c_header_abi() {
        assert_eq!(size_of::<AmdgpuGpuInfo>(), 416);
        assert_eq!(offset_of!(AmdgpuGpuInfo, ids_flags), 16);
        assert_eq!(offset_of!(AmdgpuGpuInfo, pci_rev_id), 412);

        assert_eq!(size_of::<DrmAmdgpuHeapInfo>(), 32);
        assert_eq!(size_of::<DrmAmdgpuMemoryInfo>(), 96);
        assert_eq!(size_of::<DrmAmdgpuInfoHwIp>(), 32);

        assert_eq!(size_of::<AmdgpuBoAllocRequest>(), 32);
        assert_eq!(offset_of!(AmdgpuBoAllocRequest, flags), 24);

        assert_eq!(size_of::<AmdgpuBoMetadata>(), 280);
        assert_eq!(size_of::<AmdgpuBoInfo>(), 312);

        assert_eq!(size_of::<AmdgpuCsIbInfo>(), 24);
        assert_eq!(offset_of!(AmdgpuCsIbInfo, ib_mc_address), 8);

        assert_eq!(size_of::<AmdgpuCsFence>(), 32);
        assert_eq!(offset_of!(AmdgpuCsFence, fence), 24);

        assert_eq!(size_of::<AmdgpuCsRequest>(), 88);
        assert_eq!(offset_of!(AmdgpuCsRequest, seq_no), 64);

        assert_eq!(size_of::<DrmPciBusInfo>(), 6);
        assert_eq!(size_of::<DrmPciDeviceInfo>(), 10);
        assert_eq!(size_of::<DrmDevice>(), 32);
    }

    #[test]
    fn xf86drm_version_and_ioctl_behave_cleanly() {
        let ver = drmGetVersion(AMDGPU_DARWIN_MOCK_FD);
        assert!(!ver.is_null());
        unsafe {
            assert_eq!((*ver).version_major, AMDGPU_DRM_MAJOR as c_int);
            let name = CStr::from_ptr((*ver).name).to_str().unwrap();
            assert_eq!(name, "amdgpu");
        }
        drmFreeVersion(ver);

        assert_eq!(drmIoctl(AMDGPU_DARWIN_MOCK_FD, 0, std::ptr::null_mut()), -ENOSYS);
    }

    #[test]
    fn mock_winsys_end_to_end_bo_va_cs_fence() {
        let mut major = 0u32;
        let mut minor = 0u32;
        let mut dev: *mut AmdgpuDevice = std::ptr::null_mut();
        assert_eq!(
            amdgpu_device_initialize(AMDGPU_DARWIN_MOCK_FD, &mut major, &mut minor, &mut dev),
            0
        );
        assert_eq!(major, AMDGPU_DRM_MAJOR);
        assert!(!dev.is_null());

        let mut gpu_info = AmdgpuGpuInfo::default();
        assert_eq!(amdgpu_query_gpu_info(dev, &mut gpu_info), 0);
        assert_eq!(gpu_info.asic_id, 0x747E);
        assert_eq!(gpu_info.family_id, AMDGPU_FAMILY_GC_11_0_0);

        let mut gfx_count = 0u32;
        assert_eq!(amdgpu_query_hw_ip_count(dev, AMDGPU_HW_IP_GFX, &mut gfx_count), 0);
        assert_eq!(gfx_count, 1);

        let mut gfx_ip = DrmAmdgpuInfoHwIp::default();
        assert_eq!(amdgpu_query_hw_ip_info(dev, AMDGPU_HW_IP_GFX, 0, &mut gfx_ip), 0);
        assert_eq!(gfx_ip.hw_ip_version_major, 11);
        assert_eq!(gfx_ip.available_rings, 1);

        let mut req = AmdgpuBoAllocRequest {
            alloc_size: 4096,
            phys_alignment: 4096,
            preferred_heap: AMDGPU_GEM_DOMAIN_GTT,
            flags: AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED,
        };
        let mut bo: *mut AmdgpuBo = std::ptr::null_mut();
        assert_eq!(amdgpu_bo_alloc(dev, &mut req, &mut bo), 0);

        let mut cpu1: *mut c_void = std::ptr::null_mut();
        let mut cpu2: *mut c_void = std::ptr::null_mut();
        assert_eq!(amdgpu_bo_cpu_map(bo, &mut cpu1), 0);
        assert_eq!(amdgpu_bo_cpu_map(bo, &mut cpu2), 0);
        assert_eq!(cpu1, cpu2);

        unsafe {
            let words = std::slice::from_raw_parts_mut(cpu1 as *mut u32, 4);
            words.fill(PM4_NOP_PACKET);
        }
        assert_eq!(amdgpu_bo_cpu_unmap(bo), 0);
        assert_eq!(amdgpu_bo_cpu_unmap(bo), 0);

        let mut va_addr = 0u64;
        let mut va_handle: *mut AmdgpuVaRange = std::ptr::null_mut();
        assert_eq!(
            amdgpu_va_range_alloc(dev, 0, 4096, 4096, 0, &mut va_addr, &mut va_handle, 0),
            0
        );
        assert_eq!(amdgpu_bo_va_op(bo, 0, 4096, va_addr, 0, AMDGPU_VA_OP_MAP), 0);

        let mut ctx: *mut AmdgpuContext = std::ptr::null_mut();
        assert_eq!(amdgpu_cs_ctx_create(dev, &mut ctx), 0);

        let mut ib = AmdgpuCsIbInfo {
            flags: 0,
            ib_mc_address: va_addr,
            size: 4,
        };
        let mut cs_req = AmdgpuCsRequest {
            flags: AMDGPU_CS_FLAG_USE_RELEASE_MEM,
            ip_type: AMDGPU_HW_IP_GFX,
            ip_instance: 0,
            ring: 0,
            number_of_ibs: 1,
            ibs: &mut ib,
            resources: std::ptr::null_mut(),
            number_of_dependencies: 0,
            dependencies: std::ptr::null_mut(),
            seq_no: 0,
            fence_info: AmdgpuCsFenceInfo {
                handle: std::ptr::null_mut(),
                offset: 0,
            },
        };
        assert_eq!(amdgpu_cs_submit(ctx, 0, &mut cs_req, 1), 0);
        assert_eq!(cs_req.seq_no, 1);

        let mut fence = AmdgpuCsFence {
            context: ctx,
            ip_type: AMDGPU_HW_IP_GFX,
            ip_instance: 0,
            ring: 0,
            fence: cs_req.seq_no,
        };
        let mut expired = 0u32;
        assert_eq!(amdgpu_cs_query_fence_status(&mut fence, AMDGPU_TIMEOUT_INFINITE, 0, &mut expired), 0);
        assert_eq!(expired, 1);

        assert_eq!(amdgpu_cs_ctx_free(ctx), 0);
        assert_eq!(amdgpu_bo_va_op(bo, 0, 4096, va_addr, 0, AMDGPU_VA_OP_UNMAP), 0);
        assert_eq!(amdgpu_va_range_free(va_handle), 0);
        assert_eq!(amdgpu_bo_free(bo), 0);
        assert_eq!(amdgpu_device_deinitialize(dev), 0);
    }
}
// ---------------------------------------------------------------------------
// libdrm_amdgpu entry points referenced by libamd_common / radv_amdgpu_bo.c
// that the shim did not previously export. Behavior is chosen from the call
// sites in src/amd/common/ac_gpu_info.c and src/amd/vulkan/winsys/amdgpu:
//   * query_sw_info(address32_hi) is fatal on failure, and Barcelo on bare
//     metal reports 0, so it is implemented and returns 0.
//   * query_sw_info(prt_wa_control_bit) only runs when
//     has_smem_with_null_prt_bug is set, which is false for GFX9 (Barcelo),
//     so it returns -ENOSYS.
//   * get_marketing_name returns NULL; the caller substitutes "AMD Unknown".
//   * va_range_query and create_bo_from_user_mem have no call sites that
//     bring-up needs; they fail cleanly with -ENOSYS.
// ---------------------------------------------------------------------------

/// amdgpu_sw_info_address32_hi is enum value 0 in libdrm/amdgpu.h.
const AMDGPU_SW_INFO_ADDRESS32_HI: c_int = 0;

#[no_mangle]
pub extern "C" fn amdgpu_query_sw_info(
    _dev: *mut AmdgpuDevice,
    info: c_int,
    value: *mut c_void,
) -> c_int {
    if value.is_null() {
        return -EINVAL;
    }
    if info == AMDGPU_SW_INFO_ADDRESS32_HI {
        // Bare-metal KMS reports no high address window; RADV asserts that
        // shader and ring VAs satisfy (va >> 32) == address32_hi.
        unsafe { *(value as *mut u32) = 0 };
        return 0;
    }
    -ENOSYS
}

#[no_mangle]
pub extern "C" fn amdgpu_get_marketing_name(_dev: *mut AmdgpuDevice) -> *const c_char {
    std::ptr::null()
}

#[no_mangle]
pub extern "C" fn amdgpu_va_range_query(
    _dev: *mut AmdgpuDevice,
    _ty: c_int,
    _start: *mut u64,
    _end: *mut u64,
) -> c_int {
    -ENOSYS
}

#[no_mangle]
pub extern "C" fn amdgpu_create_bo_from_user_mem(
    _dev: *mut AmdgpuDevice,
    _cpu: *mut c_void,
    _size: u64,
    _buf_handle: *mut *mut AmdgpuBo,
) -> c_int {
    -ENOSYS
}
