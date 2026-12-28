// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

//! Rust Metal runtime bridge backing `/Library/GPUBundles/AMDMacGPUMetal.bundle`.
//! Implements MTLDevice, MTLBuffer, MTLCommandQueue, MTLCommandBuffer, MTLLibrary,
//! MTLFunction, MTLComputePipelineState, and MTLComputeCommandEncoder over `drm_shim`,
//! `metal2vulkan` (under `--features air-translate`), and dynamic Vulkan 1.3 dispatch.

use crate::drm_shim::{
    amdgpu_bo_alloc, amdgpu_bo_cpu_map, amdgpu_bo_cpu_unmap, amdgpu_bo_free,
    amdgpu_cs_ctx_create, amdgpu_cs_ctx_free, amdgpu_cs_query_fence_status, amdgpu_cs_submit,
    amdgpu_darwin_bo_get_gpu_addr, amdgpu_device_deinitialize, amdgpu_device_initialize,
    amdgpu_query_gpu_info, amdgpu_query_info, AmdgpuBo, AmdgpuBoAllocRequest, AmdgpuContext,
    AmdgpuCsFence, AmdgpuCsFenceInfo, AmdgpuCsIbInfo, AmdgpuCsRequest, AmdgpuDevice,
    AmdgpuGpuInfo, DrmAmdgpuMemoryInfo, AMDGPU_DARWIN_LIVE_FD, AMDGPU_DARWIN_MOCK_FD,
};
use crate::vk_dispatch::{
    execute_compute_dispatches, extract_spirv_compute_entry_point, VkComputeDispatchJob,
    VkDispatchBuffer,
};
use crate::PM4_NOP_PACKET;
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::sync::{Arc, Mutex};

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

const AMDGPU_INFO_MEMORY: u32 = 0x19;
const AMDGPU_HW_IP_GFX: u32 = 0;
const AMDGPU_CS_FLAG_USE_RELEASE_MEM: u64 = 1 << 0;

const MTL_STORAGE_MODE_PRIVATE: u32 = 2;
const MAX_BUFFER_SLOTS: usize = 32;

pub const AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND: u32 = 1 << 0;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_AIR_TRANSLATE: u32 = 1 << 1;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_VULKAN_RUNTIME: u32 = 1 << 2;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_VK_ICD_SET: u32 = 1 << 3;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_VK_DISPATCH: u32 = 1 << 4;

pub const AMDMACGPU_MTL_PSO_FLAG_SPIRV_COMPILED: u32 = 1 << 0;
pub const AMDMACGPU_MTL_PSO_FLAG_VK_READY: u32 = 1 << 1;

pub const AMDMACGPU_MTL_CMD_FLAG_PM4_SUBMITTED: u32 = 1 << 0;
pub const AMDMACGPU_MTL_CMD_FLAG_VK_DISPATCHED: u32 = 1 << 1;

#[cfg(not(feature = "air-translate"))]
const METALLIB_MAGIC: &[u8; 4] = b"MTLB";
#[cfg(not(feature = "air-translate"))]
const LLVM_BITCODE_MAGIC: &[u8; 4] = b"BC\xC0\xDE";
#[cfg(not(feature = "air-translate"))]
const LLVM_WRAPPER_MAGIC: [u8; 4] = 0x0B17_C0DEu32.to_le_bytes();

// Marker magic embedded in PM4 PACKET3_NOP payloads for Stage 5 bring-up inspection
const PM4_AMDMACGPU_DISPATCH_MAGIC: u32 = 0x414D_4443; // "AMDC"

#[cfg(feature = "air-translate")]
const DEFAULT_RADV_PROFILE_JSON: &str = include_str!("../tests/fixtures/radv_vulkan13_profile.json");

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct AmdMacGpuMtlDeviceInfo {
    pub vendor_id: u32,
    pub device_id: u32,
    pub family_id: u32,
    pub runtime_flags: u32,
    pub registry_id: u64,
    pub recommended_max_working_set_size: u64,
    pub max_buffer_length: u64,
    pub has_unified_memory: u8,
    pub is_low_power: u8,
    pub is_headless: u8,
    pub reserved: [u8; 5],
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct AmdMacGpuMtlComputePipelineInfo {
    pub max_total_threads_per_threadgroup: u32,
    pub thread_execution_width: u32,
    pub static_threadgroup_memory_length: u32,
    pub pipeline_flags: u32,
    pub spirv_word_count: u32,
    pub reserved: u32,
}

pub struct AmdMacGpuMtlDevice {
    drm_dev: *mut AmdgpuDevice,
    info: AmdMacGpuMtlDeviceInfo,
    name: CString,
}

unsafe impl Send for AmdMacGpuMtlDevice {}
unsafe impl Sync for AmdMacGpuMtlDevice {}

impl Drop for AmdMacGpuMtlDevice {
    fn drop(&mut self) {
        if !self.drm_dev.is_null() {
            let _ = amdgpu_device_deinitialize(self.drm_dev);
            self.drm_dev = std::ptr::null_mut();
        }
    }
}

pub struct AmdMacGpuMtlBuffer {
    _dev: Arc<AmdMacGpuMtlDevice>,
    bo: *mut AmdgpuBo,
    cpu_ptr: *mut c_void,
    length: u64,
    gpu_addr: u64,
}

unsafe impl Send for AmdMacGpuMtlBuffer {}
unsafe impl Sync for AmdMacGpuMtlBuffer {}

impl Drop for AmdMacGpuMtlBuffer {
    fn drop(&mut self) {
        if !self.bo.is_null() {
            if !self.cpu_ptr.is_null() {
                let _ = amdgpu_bo_cpu_unmap(self.bo);
                self.cpu_ptr = std::ptr::null_mut();
            }
            let _ = amdgpu_bo_free(self.bo);
            self.bo = std::ptr::null_mut();
        }
    }
}

pub struct AmdMacGpuMtlLibrary {
    _dev: Arc<AmdMacGpuMtlDevice>,
    raw_bytes: Vec<u8>,
    function_names: Vec<CString>,
}

pub struct AmdMacGpuMtlFunction {
    library: Arc<AmdMacGpuMtlLibrary>,
    name: CString,
}

pub struct AmdMacGpuMtlComputePipeline {
    _dev: Arc<AmdMacGpuMtlDevice>,
    _function: Arc<AmdMacGpuMtlFunction>,
    info: AmdMacGpuMtlComputePipelineInfo,
    spirv: Vec<u32>,
    entry_point: String,
    name_hash: u32,
}

#[derive(Clone)]
struct BoundBufferSlot {
    buffer: Arc<AmdMacGpuMtlBuffer>,
    offset: u64,
}

struct RecordedComputeDispatch {
    pipeline: Arc<AmdMacGpuMtlComputePipeline>,
    buffers: Vec<(u32, BoundBufferSlot)>,
    threadgroup_mem_bytes: u32,
    grid_groups: [u32; 3],
    threads_per_group: [u32; 3],
}

pub struct AmdMacGpuMtlCommandQueue {
    dev: Arc<AmdMacGpuMtlDevice>,
    ctx: *mut AmdgpuContext,
    submit_lock: Mutex<()>,
}

unsafe impl Send for AmdMacGpuMtlCommandQueue {}
unsafe impl Sync for AmdMacGpuMtlCommandQueue {}

impl Drop for AmdMacGpuMtlCommandQueue {
    fn drop(&mut self) {
        if !self.ctx.is_null() {
            let _ = amdgpu_cs_ctx_free(self.ctx);
            self.ctx = std::ptr::null_mut();
        }
    }
}

struct CmdBufState {
    ib_bo: *mut AmdgpuBo,
    dispatches: Vec<RecordedComputeDispatch>,
    active_encoder: bool,
    committed: bool,
    completed: bool,
    fence_seq: u64,
    submitted_dispatch_count: u32,
    backend_flags: u32,
}

pub struct AmdMacGpuMtlCommandBuffer {
    queue: Arc<AmdMacGpuMtlCommandQueue>,
    state: Mutex<CmdBufState>,
}

unsafe impl Send for AmdMacGpuMtlCommandBuffer {}
unsafe impl Sync for AmdMacGpuMtlCommandBuffer {}

impl Drop for AmdMacGpuMtlCommandBuffer {
    fn drop(&mut self) {
        if let Ok(mut st) = self.state.lock() {
            if !st.ib_bo.is_null() {
                let _ = amdgpu_bo_free(st.ib_bo);
                st.ib_bo = std::ptr::null_mut();
            }
            st.dispatches.clear();
        }
    }
}

struct ComputeEncoderState {
    ended: bool,
    pipeline: Option<Arc<AmdMacGpuMtlComputePipeline>>,
    buffers: [Option<BoundBufferSlot>; MAX_BUFFER_SLOTS],
    threadgroup_mem: [u32; MAX_BUFFER_SLOTS],
}

pub struct AmdMacGpuMtlComputeEncoder {
    cmd: Arc<AmdMacGpuMtlCommandBuffer>,
    state: Mutex<ComputeEncoderState>,
}

unsafe impl Send for AmdMacGpuMtlComputeEncoder {}
unsafe impl Sync for AmdMacGpuMtlComputeEncoder {}

impl Drop for AmdMacGpuMtlComputeEncoder {
    fn drop(&mut self) {
        if let Ok(mut st) = self.state.lock() {
            if !st.ended {
                st.ended = true;
                if let Ok(mut cmd_st) = self.cmd.state.lock() {
                    cmd_st.active_encoder = false;
                }
            }
        }
    }
}

// ============================================================================
// Internal Helpers
// ============================================================================

fn family_label(family_id: u32) -> &'static str {
    match family_id {
        AMDGPU_FAMILY_RV => "GFX9/Vega",
        AMDGPU_FAMILY_NV => "RDNA 2",
        AMDGPU_FAMILY_GC_11_0_0 => "RDNA 3",
        AMDGPU_FAMILY_GC_12_0_0 => "RDNA 4",
        _ => "AMD",
    }
}

fn wave_width_for_family(family_id: u32) -> u32 {
    match family_id {
        AMDGPU_FAMILY_NV | AMDGPU_FAMILY_GC_11_0_0 | AMDGPU_FAMILY_GC_12_0_0 => 32,
        _ => 64,
    }
}

fn fnv1a_32(bytes: &[u8]) -> u32 {
    let mut hash: u32 = 0x811C_9DC5;
    for &b in bytes {
        hash ^= u32::from(b);
        hash = hash.wrapping_mul(0x0100_0193);
    }
    hash
}

fn env_flag_enabled(name: &str) -> bool {
    std::env::var(name)
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false)
}

fn pm4_packet3(op: u8, count_minus_one: u32) -> u32 {
    (3u32 << 30) | ((count_minus_one & 0x3FFF) << 16) | (u32::from(op) << 8)
}

fn encode_dispatches_to_pm4_words(dispatches: &[RecordedComputeDispatch]) -> Vec<u32> {
    if dispatches.is_empty() {
        return vec![PM4_NOP_PACKET; 4];
    }

    let mut words = Vec::with_capacity(dispatches.len() * 16);
    for d in dispatches {
        // Emit a single PACKET3_NOP metadata block carrying dispatch telemetry for bring-up inspection:
        // [magic, name_hash, spirv_words, grid_x, grid_y, grid_z, tg_x, tg_y, tg_z, tg_mem, bound_count,
        //  (slot, addr_lo, addr_hi)...]
        let payload_dwords = 11u32 + (d.buffers.len() as u32) * 3u32;
        words.push(pm4_packet3(0x10, payload_dwords.saturating_sub(1)));
        words.push(PM4_AMDMACGPU_DISPATCH_MAGIC);
        words.push(d.pipeline.name_hash);
        words.push(d.pipeline.info.spirv_word_count);
        words.push(d.grid_groups[0]);
        words.push(d.grid_groups[1]);
        words.push(d.grid_groups[2]);
        words.push(d.threads_per_group[0]);
        words.push(d.threads_per_group[1]);
        words.push(d.threads_per_group[2]);
        words.push(d.threadgroup_mem_bytes);
        words.push(d.buffers.len() as u32);
        for (slot, bound) in &d.buffers {
            let addr = bound.buffer.gpu_addr.wrapping_add(bound.offset);
            words.push(*slot);
            words.push(addr as u32);
            words.push((addr >> 32) as u32);
        }
    }

    // Pad IB length to 4-dword alignment with single-dword PM4 NOPs
    while (words.len() % 4) != 0 {
        words.push(PM4_NOP_PACKET);
    }
    words
}

fn create_buffer_arc(
    dev_arc: Arc<AmdMacGpuMtlDevice>,
    length: u64,
    storage_mode: u32,
    initial_bytes: *const c_void,
) -> Option<Arc<AmdMacGpuMtlBuffer>> {
    if length == 0 {
        return None;
    }

    let want_private = storage_mode == MTL_STORAGE_MODE_PRIVATE && initial_bytes.is_null();
    let mut req = AmdgpuBoAllocRequest {
        alloc_size: length,
        phys_alignment: 4096,
        preferred_heap: if want_private {
            AMDGPU_GEM_DOMAIN_VRAM
        } else {
            AMDGPU_GEM_DOMAIN_GTT
        },
        flags: if want_private {
            AMDGPU_GEM_CREATE_NO_CPU_ACCESS | AMDGPU_GEM_CREATE_VRAM_CLEARED
        } else {
            AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED | AMDGPU_GEM_CREATE_VRAM_CLEARED
        },
    };

    let mut bo: *mut AmdgpuBo = std::ptr::null_mut();
    if amdgpu_bo_alloc(dev_arc.drm_dev, &mut req, &mut bo) != 0 || bo.is_null() {
        return None;
    }

    let mut cpu_ptr: *mut c_void = std::ptr::null_mut();
    if !want_private {
        if amdgpu_bo_cpu_map(bo, &mut cpu_ptr) != 0 || cpu_ptr.is_null() {
            let _ = amdgpu_bo_free(bo);
            return None;
        }
        if !initial_bytes.is_null() {
            unsafe {
                std::ptr::copy_nonoverlapping(
                    initial_bytes.cast::<u8>(),
                    cpu_ptr.cast::<u8>(),
                    length as usize,
                );
            }
        }
    }

    let mut gpu_addr: u64 = 0;
    let _ = amdgpu_darwin_bo_get_gpu_addr(bo, &mut gpu_addr);

    Some(Arc::new(AmdMacGpuMtlBuffer {
        _dev: dev_arc,
        bo,
        cpu_ptr,
        length,
        gpu_addr,
    }))
}

#[cfg(feature = "air-translate")]
fn compile_air_compute_to_spirv(
    air_bytes: &[u8],
    fn_name: &str,
) -> Result<(Vec<u32>, String), String> {
    use metal2vulkan::device::{Device, DeviceDescription};
    use metal2vulkan::library::Library;
    use metal2vulkan::pipeline::{ComputePipelineDescriptor, FunctionDescriptor, StageSource};
    use metal2vulkan::{Budget, CancelToken};

    let profile_json = if let Ok(path) = std::env::var("AMDMACGPU_VK_PROFILE") {
        std::fs::read_to_string(&path)
            .map_err(|e| format!("failed to read AMDMACGPU_VK_PROFILE {path}: {e}"))?
    } else {
        DEFAULT_RADV_PROFILE_JSON.to_string()
    };

    let desc = DeviceDescription::from_khronos_json(&profile_json, None)
        .map_err(|e| format!("Khronos profile parse error: {e:?}"))?;
    let device = Device::from_queries(desc)
        .map_err(|e| format!("metal2vulkan Device::from_queries error: {e:?}"))?;

    let lib = Library::parse(air_bytes).map_err(|e| format!("Library::parse error: {e:?}"))?;
    let fn_handle = lib
        .function(fn_name)
        .map_err(|e| format!("compute function '{fn_name}' not found in metallib: {e:?}"))?;

    let fn_desc = FunctionDescriptor::new(fn_handle);
    let pipe_desc = ComputePipelineDescriptor::new(StageSource::Function(fn_desc));
    let mut budget = Budget::standard();
    budget.cancel = Some(CancelToken::new());

    let compiled = device
        .compile_compute_pipeline(&pipe_desc, &budget)
        .map_err(|e| format!("compile_compute_pipeline failed: {e:?}"))?;

    let spirv = compiled.stage.spirv;
    let entry_point = extract_spirv_compute_entry_point(&spirv)
        .unwrap_or_else(|| fn_name.to_string());
    Ok((spirv.to_vec(), entry_point))
}

unsafe fn borrow_arc<T>(ptr: *mut T) -> Option<Arc<T>> {
    if ptr.is_null() {
        return None;
    }
    Arc::increment_strong_count(ptr);
    Some(Arc::from_raw(ptr))
}

// ============================================================================
// Exported C ABI: Device, Buffer, CommandQueue, CommandBuffer
// ============================================================================

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_create() -> *mut AmdMacGpuMtlDevice {
    let use_mock = env_flag_enabled("AMDMACGPU_DARWIN_MOCK");
    let fd = if use_mock {
        AMDGPU_DARWIN_MOCK_FD
    } else {
        AMDGPU_DARWIN_LIVE_FD
    };

    let mut major = 0u32;
    let mut minor = 0u32;
    let mut drm_dev: *mut AmdgpuDevice = std::ptr::null_mut();
    if amdgpu_device_initialize(fd, &mut major, &mut minor, &mut drm_dev) != 0 || drm_dev.is_null()
    {
        return std::ptr::null_mut();
    }

    let mut gpu_info = AmdgpuGpuInfo::default();
    if amdgpu_query_gpu_info(drm_dev, &mut gpu_info) != 0 {
        let _ = amdgpu_device_deinitialize(drm_dev);
        return std::ptr::null_mut();
    }

    let mut mem_info = DrmAmdgpuMemoryInfo::default();
    let mem_ok = amdgpu_query_info(
        drm_dev,
        AMDGPU_INFO_MEMORY,
        std::mem::size_of::<DrmAmdgpuMemoryInfo>() as u32,
        (&mut mem_info as *mut DrmAmdgpuMemoryInfo).cast(),
    ) == 0;

    let mut runtime_flags = 0u32;
    if use_mock {
        runtime_flags |= AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND;
    }
    if cfg!(feature = "air-translate") {
        runtime_flags |= AMDMACGPU_MTL_RUNTIME_FLAG_AIR_TRANSLATE;
    }
    if cfg!(feature = "vulkan-runtime") {
        runtime_flags |= AMDMACGPU_MTL_RUNTIME_FLAG_VULKAN_RUNTIME;
    }
    if std::env::var("VK_ICD_FILENAMES")
        .map(|s| !s.trim().is_empty())
        .unwrap_or(false)
    {
        runtime_flags |= AMDMACGPU_MTL_RUNTIME_FLAG_VK_ICD_SET;
    }
    if env_flag_enabled("AMDMACGPU_VK_DISPATCH") {
        runtime_flags |= AMDMACGPU_MTL_RUNTIME_FLAG_VK_DISPATCH;
    }

    let is_apu = (gpu_info.ids_flags & AMDGPU_IDS_FLAGS_FUSION) != 0;
    let working_set = if mem_ok && mem_info.vram.usable_heap_size > 0 {
        mem_info.vram.usable_heap_size
    } else if mem_ok && mem_info.gtt.usable_heap_size > 0 {
        mem_info.gtt.usable_heap_size
    } else {
        128 * 1024 * 1024
    };
    let max_buf = if mem_ok && mem_info.gtt.max_allocation > 0 {
        mem_info.gtt.max_allocation
    } else {
        64 * 1024 * 1024
    };

    let info = AmdMacGpuMtlDeviceInfo {
        vendor_id: 0x1002,
        device_id: gpu_info.asic_id,
        family_id: gpu_info.family_id,
        runtime_flags,
        registry_id: 0x1002_0000_0000_0000u64 | u64::from(gpu_info.asic_id),
        recommended_max_working_set_size: working_set,
        max_buffer_length: max_buf,
        has_unified_memory: u8::from(is_apu),
        is_low_power: u8::from(is_apu),
        is_headless: 0,
        reserved: [0; 5],
    };

    let name_str = format!(
        "AMDMacGPU Radeon 0x{:04x} ({} / metal2vulkan)",
        gpu_info.asic_id,
        family_label(gpu_info.family_id)
    );
    let name = CString::new(name_str).expect("device name contains no interior NUL");

    let dev = Arc::new(AmdMacGpuMtlDevice {
        drm_dev,
        info,
        name,
    });
    Arc::into_raw(dev) as *mut AmdMacGpuMtlDevice
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_destroy(dev: *mut AmdMacGpuMtlDevice) {
    if !dev.is_null() {
        unsafe {
            drop(Arc::from_raw(dev));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_get_info(
    dev: *mut AmdMacGpuMtlDevice,
    out_info: *mut AmdMacGpuMtlDeviceInfo,
) -> c_int {
    if dev.is_null() || out_info.is_null() {
        return -22;
    }
    unsafe {
        *out_info = (*dev).info;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_get_name(dev: *mut AmdMacGpuMtlDevice) -> *const c_char {
    if dev.is_null() {
        return std::ptr::null();
    }
    unsafe { (*dev).name.as_ptr() }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_create(
    dev: *mut AmdMacGpuMtlDevice,
    length: u64,
    storage_mode: u32,
    initial_bytes: *const c_void,
) -> *mut AmdMacGpuMtlBuffer {
    let Some(dev_arc) = (unsafe { borrow_arc(dev) }) else {
        return std::ptr::null_mut();
    };
    let Some(buf_arc) = create_buffer_arc(dev_arc, length, storage_mode, initial_bytes) else {
        return std::ptr::null_mut();
    };
    Arc::into_raw(buf_arc) as *mut AmdMacGpuMtlBuffer
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_destroy(buf: *mut AmdMacGpuMtlBuffer) {
    if !buf.is_null() {
        unsafe {
            drop(Arc::from_raw(buf));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_contents(buf: *mut AmdMacGpuMtlBuffer) -> *mut c_void {
    if buf.is_null() {
        return std::ptr::null_mut();
    }
    unsafe { (*buf).cpu_ptr }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_length(buf: *mut AmdMacGpuMtlBuffer) -> u64 {
    if buf.is_null() {
        return 0;
    }
    unsafe { (*buf).length }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_gpu_address(buf: *mut AmdMacGpuMtlBuffer) -> u64 {
    if buf.is_null() {
        return 0;
    }
    unsafe { (*buf).gpu_addr }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_queue_create(
    dev: *mut AmdMacGpuMtlDevice,
) -> *mut AmdMacGpuMtlCommandQueue {
    let Some(dev_arc) = (unsafe { borrow_arc(dev) }) else {
        return std::ptr::null_mut();
    };
    let mut ctx: *mut AmdgpuContext = std::ptr::null_mut();
    if amdgpu_cs_ctx_create(dev_arc.drm_dev, &mut ctx) != 0 || ctx.is_null() {
        return std::ptr::null_mut();
    }
    let queue = Arc::new(AmdMacGpuMtlCommandQueue {
        dev: dev_arc,
        ctx,
        submit_lock: Mutex::new(()),
    });
    Arc::into_raw(queue) as *mut AmdMacGpuMtlCommandQueue
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_queue_destroy(queue: *mut AmdMacGpuMtlCommandQueue) {
    if !queue.is_null() {
        unsafe {
            drop(Arc::from_raw(queue));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_create(
    queue: *mut AmdMacGpuMtlCommandQueue,
) -> *mut AmdMacGpuMtlCommandBuffer {
    let Some(queue_arc) = (unsafe { borrow_arc(queue) }) else {
        return std::ptr::null_mut();
    };
    let cmd = Arc::new(AmdMacGpuMtlCommandBuffer {
        queue: queue_arc,
        state: Mutex::new(CmdBufState {
            ib_bo: std::ptr::null_mut(),
            dispatches: Vec::new(),
            active_encoder: false,
            committed: false,
            completed: false,
            fence_seq: 0,
            submitted_dispatch_count: 0,
            backend_flags: 0,
        }),
    });
    Arc::into_raw(cmd) as *mut AmdMacGpuMtlCommandBuffer
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_destroy(cmd: *mut AmdMacGpuMtlCommandBuffer) {
    if !cmd.is_null() {
        unsafe {
            drop(Arc::from_raw(cmd));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_commit(
    cmd: *mut AmdMacGpuMtlCommandBuffer,
    fence_seq_out: *mut u64,
) -> c_int {
    if cmd.is_null() {
        return -22;
    }
    let cmd_ref = unsafe { &*cmd };
    let Ok(_qguard) = cmd_ref.queue.submit_lock.lock() else {
        return -5;
    };
    let Ok(mut st) = cmd_ref.state.lock() else {
        return -5;
    };
    if st.committed || st.active_encoder {
        return -22;
    }

    let mut backend_flags = 0u32;

    // 1. Optional live Vulkan 1.3 compute dispatch when enabled and SPIR-V is compiled
    let want_vk = env_flag_enabled("AMDMACGPU_VK_DISPATCH");
    if want_vk
        && !st.dispatches.is_empty()
        && st.dispatches.iter().all(|d| !d.pipeline.spirv.is_empty())
    {
        let mut vk_jobs: Vec<VkComputeDispatchJob<'_>> = Vec::with_capacity(st.dispatches.len());
        let mut all_mappable = true;

        for d in &st.dispatches {
            let mut vk_bufs = Vec::with_capacity(d.buffers.len());
            for (slot, bound) in &d.buffers {
                if bound.buffer.cpu_ptr.is_null() {
                    all_mappable = false;
                    break;
                }
                let slice = unsafe {
                    std::slice::from_raw_parts_mut(
                        bound.buffer.cpu_ptr.cast::<u8>(),
                        bound.buffer.length as usize,
                    )
                };
                vk_bufs.push(VkDispatchBuffer {
                    binding: *slot,
                    offset: bound.offset,
                    data: slice,
                });
            }
            if !all_mappable {
                break;
            }
            vk_jobs.push(VkComputeDispatchJob {
                spirv: &d.pipeline.spirv,
                entry_point: &d.pipeline.entry_point,
                group_count: d.grid_groups,
                buffers: vk_bufs,
            });
        }

        if all_mappable && !vk_jobs.is_empty() {
            if execute_compute_dispatches(&mut vk_jobs).is_err() {
                return -5; // -EIO on Vulkan dispatch failure
            }
            backend_flags |= AMDMACGPU_MTL_CMD_FLAG_VK_DISPATCHED;
        }
    }

    // 2. Encode PM4 IB and submit through drm_shim for uniform 64-bit fence tracking
    let ib_words = encode_dispatches_to_pm4_words(&st.dispatches);
    let ib_bytes = (ib_words.len() * 4) as u64;
    let alloc_bytes = ib_bytes.max(4096);

    let mut ib_req = AmdgpuBoAllocRequest {
        alloc_size: alloc_bytes,
        phys_alignment: 4096,
        preferred_heap: AMDGPU_GEM_DOMAIN_GTT,
        flags: AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED | AMDGPU_GEM_CREATE_VRAM_CLEARED,
    };
    let mut ib_bo: *mut AmdgpuBo = std::ptr::null_mut();
    let rc = amdgpu_bo_alloc(cmd_ref.queue.dev.drm_dev, &mut ib_req, &mut ib_bo);
    if rc != 0 || ib_bo.is_null() {
        return if rc != 0 { rc } else { -12 };
    }

    let mut cpu_ptr: *mut c_void = std::ptr::null_mut();
    let rc = amdgpu_bo_cpu_map(ib_bo, &mut cpu_ptr);
    if rc != 0 || cpu_ptr.is_null() {
        let _ = amdgpu_bo_free(ib_bo);
        return if rc != 0 { rc } else { -12 };
    }
    unsafe {
        std::ptr::copy_nonoverlapping(ib_words.as_ptr(), cpu_ptr.cast::<u32>(), ib_words.len());
    }
    let _ = amdgpu_bo_cpu_unmap(ib_bo);

    let mut ib_gpu_addr = 0u64;
    let _ = amdgpu_darwin_bo_get_gpu_addr(ib_bo, &mut ib_gpu_addr);

    let mut ib = AmdgpuCsIbInfo {
        flags: 0,
        ib_mc_address: ib_gpu_addr,
        size: ib_words.len() as u32,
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

    let rc = amdgpu_cs_submit(cmd_ref.queue.ctx, 0, &mut cs_req, 1);
    if rc != 0 {
        let _ = amdgpu_bo_free(ib_bo);
        return rc;
    }

    backend_flags |= AMDMACGPU_MTL_CMD_FLAG_PM4_SUBMITTED;
    st.ib_bo = ib_bo;
    st.committed = true;
    st.fence_seq = cs_req.seq_no;
    st.submitted_dispatch_count = st.dispatches.len() as u32;
    st.backend_flags = backend_flags;

    if !fence_seq_out.is_null() {
        unsafe {
            *fence_seq_out = cs_req.seq_no;
        }
    }
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_wait(
    cmd: *mut AmdMacGpuMtlCommandBuffer,
    timeout_ns: u64,
) -> c_int {
    if cmd.is_null() {
        return -22;
    }
    let cmd_ref = unsafe { &*cmd };
    let Ok(mut st) = cmd_ref.state.lock() else {
        return -5;
    };
    if !st.committed {
        return -22;
    }
    if st.completed {
        return 0;
    }

    let mut fence = AmdgpuCsFence {
        context: cmd_ref.queue.ctx,
        ip_type: AMDGPU_HW_IP_GFX,
        ip_instance: 0,
        ring: 0,
        fence: st.fence_seq,
    };
    let mut expired: u32 = 0;
    let rc = amdgpu_cs_query_fence_status(&mut fence, timeout_ns, 0, &mut expired);
    if rc != 0 {
        return rc;
    }
    if expired == 0 {
        return -60; // -ETIMEDOUT
    }

    st.completed = true;
    if !st.ib_bo.is_null() {
        let _ = amdgpu_bo_free(st.ib_bo);
        st.ib_bo = std::ptr::null_mut();
    }
    st.dispatches.clear();
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_dispatch_count(
    cmd: *mut AmdMacGpuMtlCommandBuffer,
) -> u32 {
    if cmd.is_null() {
        return 0;
    }
    let cmd_ref = unsafe { &*cmd };
    let Ok(st) = cmd_ref.state.lock() else {
        return 0;
    };
    if st.committed {
        st.submitted_dispatch_count
    } else {
        st.dispatches.len() as u32
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_backend_flags(
    cmd: *mut AmdMacGpuMtlCommandBuffer,
) -> u32 {
    if cmd.is_null() {
        return 0;
    }
    let cmd_ref = unsafe { &*cmd };
    cmd_ref.state.lock().map(|s| s.backend_flags).unwrap_or(0)
}

// ============================================================================
// Exported C ABI: MTLLibrary, MTLFunction, MTLComputePipelineState
// ============================================================================

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_create_from_data(
    dev: *mut AmdMacGpuMtlDevice,
    bytes: *const u8,
    len: usize,
) -> *mut AmdMacGpuMtlLibrary {
    if bytes.is_null() || len < 4 {
        return std::ptr::null_mut();
    }
    let Some(dev_arc) = (unsafe { borrow_arc(dev) }) else {
        return std::ptr::null_mut();
    };
    let slice = unsafe { std::slice::from_raw_parts(bytes, len) };

    #[cfg(feature = "air-translate")]
    let function_names = {
        let Ok(parsed) = metal2vulkan::library::Library::parse(slice) else {
            return std::ptr::null_mut();
        };
        let mut names = Vec::new();
        for f in parsed.functions() {
            if let Ok(cs) = CString::new(f.name.to_string()) {
                names.push(cs);
            }
        }
        names
    };

    #[cfg(not(feature = "air-translate"))]
    let function_names = {
        let magic_ok = slice.starts_with(METALLIB_MAGIC)
            || slice.starts_with(LLVM_BITCODE_MAGIC)
            || slice.starts_with(&LLVM_WRAPPER_MAGIC);
        if !magic_ok {
            return std::ptr::null_mut();
        }
        Vec::new()
    };

    let lib = Arc::new(AmdMacGpuMtlLibrary {
        _dev: dev_arc,
        raw_bytes: slice.to_vec(),
        function_names,
    });
    Arc::into_raw(lib) as *mut AmdMacGpuMtlLibrary
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_destroy(lib: *mut AmdMacGpuMtlLibrary) {
    if !lib.is_null() {
        unsafe {
            drop(Arc::from_raw(lib));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_function_count(lib: *mut AmdMacGpuMtlLibrary) -> u32 {
    if lib.is_null() {
        return 0;
    }
    unsafe { (*lib).function_names.len() as u32 }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_function_name(
    lib: *mut AmdMacGpuMtlLibrary,
    index: u32,
) -> *const c_char {
    if lib.is_null() {
        return std::ptr::null();
    }
    let lib_ref = unsafe { &*lib };
    lib_ref
        .function_names
        .get(index as usize)
        .map(|s| s.as_ptr())
        .unwrap_or(std::ptr::null())
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_new_function(
    lib: *mut AmdMacGpuMtlLibrary,
    function_name: *const c_char,
) -> *mut AmdMacGpuMtlFunction {
    if function_name.is_null() {
        return std::ptr::null_mut();
    }
    let Some(lib_arc) = (unsafe { borrow_arc(lib) }) else {
        return std::ptr::null_mut();
    };
    let Ok(name_str) = (unsafe { CStr::from_ptr(function_name) }).to_str() else {
        return std::ptr::null_mut();
    };
    if name_str.is_empty() {
        return std::ptr::null_mut();
    }

    // When function_names were parsed from AIR, verify the requested function exists
    if !lib_arc.function_names.is_empty()
        && !lib_arc
            .function_names
            .iter()
            .any(|n| n.to_str().ok() == Some(name_str))
    {
        return std::ptr::null_mut();
    }

    let Ok(cname) = CString::new(name_str) else {
        return std::ptr::null_mut();
    };
    let func = Arc::new(AmdMacGpuMtlFunction {
        library: lib_arc,
        name: cname,
    });
    Arc::into_raw(func) as *mut AmdMacGpuMtlFunction
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_function_destroy(func: *mut AmdMacGpuMtlFunction) {
    if !func.is_null() {
        unsafe {
            drop(Arc::from_raw(func));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_function_get_name(
    func: *mut AmdMacGpuMtlFunction,
) -> *const c_char {
    if func.is_null() {
        return std::ptr::null();
    }
    unsafe { (*func).name.as_ptr() }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_pipeline_create(
    dev: *mut AmdMacGpuMtlDevice,
    func: *mut AmdMacGpuMtlFunction,
) -> *mut AmdMacGpuMtlComputePipeline {
    let Some(dev_arc) = (unsafe { borrow_arc(dev) }) else {
        return std::ptr::null_mut();
    };
    let Some(func_arc) = (unsafe { borrow_arc(func) }) else {
        return std::ptr::null_mut();
    };
    let Ok(fn_name) = func_arc.name.to_str() else {
        return std::ptr::null_mut();
    };
    let name_hash = fnv1a_32(fn_name.as_bytes());

    #[cfg(feature = "air-translate")]
    let (spirv, entry_point, pipeline_flags) = {
        match compile_air_compute_to_spirv(&func_arc.library.raw_bytes, fn_name) {
            Ok((spv, ep)) => {
                let mut flags = AMDMACGPU_MTL_PSO_FLAG_SPIRV_COMPILED;
                if env_flag_enabled("AMDMACGPU_VK_DISPATCH") {
                    flags |= AMDMACGPU_MTL_PSO_FLAG_VK_READY;
                }
                (spv, ep, flags)
            }
            Err(_) => return std::ptr::null_mut(),
        }
    };

    #[cfg(not(feature = "air-translate"))]
    let (spirv, entry_point, pipeline_flags) = {
        let _ = &func_arc.library.raw_bytes;
        let spirv = Vec::new();
        let entry_point = fn_name.to_string();
        let _ = extract_spirv_compute_entry_point(&spirv);
        (spirv, entry_point, 0u32)
    };

    let info = AmdMacGpuMtlComputePipelineInfo {
        max_total_threads_per_threadgroup: 1024,
        thread_execution_width: wave_width_for_family(dev_arc.info.family_id),
        static_threadgroup_memory_length: 0,
        pipeline_flags,
        spirv_word_count: spirv.len() as u32,
        reserved: 0,
    };

    let pso = Arc::new(AmdMacGpuMtlComputePipeline {
        _dev: dev_arc,
        _function: func_arc,
        info,
        spirv,
        entry_point,
        name_hash,
    });
    Arc::into_raw(pso) as *mut AmdMacGpuMtlComputePipeline
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_pipeline_destroy(
    pso: *mut AmdMacGpuMtlComputePipeline,
) {
    if !pso.is_null() {
        unsafe {
            drop(Arc::from_raw(pso));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_pipeline_get_info(
    pso: *mut AmdMacGpuMtlComputePipeline,
    out_info: *mut AmdMacGpuMtlComputePipelineInfo,
) -> c_int {
    if pso.is_null() || out_info.is_null() {
        return -22;
    }
    unsafe {
        *out_info = (*pso).info;
    }
    0
}

// ============================================================================
// Exported C ABI: MTLComputeCommandEncoder
// ============================================================================

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_create(
    cmd: *mut AmdMacGpuMtlCommandBuffer,
) -> *mut AmdMacGpuMtlComputeEncoder {
    let Some(cmd_arc) = (unsafe { borrow_arc(cmd) }) else {
        return std::ptr::null_mut();
    };
    {
        let Ok(mut st) = cmd_arc.state.lock() else {
            return std::ptr::null_mut();
        };
        if st.committed || st.active_encoder {
            return std::ptr::null_mut();
        }
        st.active_encoder = true;
    }

    let enc = Box::new(AmdMacGpuMtlComputeEncoder {
        cmd: cmd_arc,
        state: Mutex::new(ComputeEncoderState {
            ended: false,
            pipeline: None,
            buffers: std::array::from_fn(|_| None),
            threadgroup_mem: [0u32; MAX_BUFFER_SLOTS],
        }),
    });
    Box::into_raw(enc)
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_destroy(enc: *mut AmdMacGpuMtlComputeEncoder) {
    if !enc.is_null() {
        unsafe {
            drop(Box::from_raw(enc));
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_set_pipeline(
    enc: *mut AmdMacGpuMtlComputeEncoder,
    pso: *mut AmdMacGpuMtlComputePipeline,
) -> c_int {
    if enc.is_null() || pso.is_null() {
        return -22;
    }
    let Some(pso_arc) = (unsafe { borrow_arc(pso) }) else {
        return -22;
    };
    let enc_ref = unsafe { &*enc };
    let Ok(mut st) = enc_ref.state.lock() else {
        return -5;
    };
    if st.ended {
        return -22;
    }
    st.pipeline = Some(pso_arc);
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_set_buffer(
    enc: *mut AmdMacGpuMtlComputeEncoder,
    buf: *mut AmdMacGpuMtlBuffer,
    offset: u64,
    index: u32,
) -> c_int {
    if enc.is_null() || (index as usize) >= MAX_BUFFER_SLOTS {
        return -22;
    }
    let enc_ref = unsafe { &*enc };
    let Ok(mut st) = enc_ref.state.lock() else {
        return -5;
    };
    if st.ended {
        return -22;
    }

    if buf.is_null() {
        st.buffers[index as usize] = None;
        return 0;
    }
    let Some(buf_arc) = (unsafe { borrow_arc(buf) }) else {
        return -22;
    };
    if offset >= buf_arc.length {
        return -22;
    }
    st.buffers[index as usize] = Some(BoundBufferSlot {
        buffer: buf_arc,
        offset,
    });
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_set_bytes(
    enc: *mut AmdMacGpuMtlComputeEncoder,
    bytes: *const c_void,
    length: u64,
    index: u32,
) -> c_int {
    if enc.is_null() || bytes.is_null() || length == 0 || (index as usize) >= MAX_BUFFER_SLOTS {
        return -22;
    }
    let enc_ref = unsafe { &*enc };
    let Ok(mut st) = enc_ref.state.lock() else {
        return -5;
    };
    if st.ended {
        return -22;
    }

    // Allocate an inline GTT buffer managed by Arc until dispatch/command buffer completion
    let Some(inline_buf) =
        create_buffer_arc(Arc::clone(&enc_ref.cmd.queue.dev), length, 0, bytes)
    else {
        return -12;
    };
    st.buffers[index as usize] = Some(BoundBufferSlot {
        buffer: inline_buf,
        offset: 0,
    });
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_set_threadgroup_memory(
    enc: *mut AmdMacGpuMtlComputeEncoder,
    length: u64,
    index: u32,
) -> c_int {
    if enc.is_null() || (index as usize) >= MAX_BUFFER_SLOTS || length > u64::from(u32::MAX) {
        return -22;
    }
    let enc_ref = unsafe { &*enc };
    let Ok(mut st) = enc_ref.state.lock() else {
        return -5;
    };
    if st.ended {
        return -22;
    }
    st.threadgroup_mem[index as usize] = length as u32;
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_dispatch_threadgroups(
    enc: *mut AmdMacGpuMtlComputeEncoder,
    grid_x: u32,
    grid_y: u32,
    grid_z: u32,
    tg_x: u32,
    tg_y: u32,
    tg_z: u32,
) -> c_int {
    if enc.is_null() || grid_x == 0 || grid_y == 0 || grid_z == 0 || tg_x == 0 || tg_y == 0 || tg_z == 0
    {
        return -22;
    }
    let enc_ref = unsafe { &*enc };
    let Ok(st) = enc_ref.state.lock() else {
        return -5;
    };
    if st.ended {
        return -22;
    }
    let Some(ref pso) = st.pipeline else {
        return -22;
    };

    let tg_total = u64::from(tg_x)
        .saturating_mul(u64::from(tg_y))
        .saturating_mul(u64::from(tg_z));
    if tg_total > u64::from(pso.info.max_total_threads_per_threadgroup) {
        return -22;
    }

    let mut bound = Vec::new();
    for (slot, maybe) in st.buffers.iter().enumerate() {
        if let Some(b) = maybe {
            bound.push((slot as u32, b.clone()));
        }
    }
    let tg_mem_total: u32 = st
        .threadgroup_mem
        .iter()
        .fold(0u32, |acc, &x| acc.saturating_add(x));

    let Ok(mut cmd_st) = enc_ref.cmd.state.lock() else {
        return -5;
    };
    if cmd_st.committed {
        return -22;
    }
    cmd_st.dispatches.push(RecordedComputeDispatch {
        pipeline: Arc::clone(pso),
        buffers: bound,
        threadgroup_mem_bytes: tg_mem_total,
        grid_groups: [grid_x, grid_y, grid_z],
        threads_per_group: [tg_x, tg_y, tg_z],
    });
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_dispatch_threads(
    enc: *mut AmdMacGpuMtlComputeEncoder,
    threads_x: u32,
    threads_y: u32,
    threads_z: u32,
    tg_x: u32,
    tg_y: u32,
    tg_z: u32,
) -> c_int {
    if threads_x == 0 || threads_y == 0 || threads_z == 0 || tg_x == 0 || tg_y == 0 || tg_z == 0 {
        return -22;
    }
    let gx = threads_x.div_ceil(tg_x);
    let gy = threads_y.div_ceil(tg_y);
    let gz = threads_z.div_ceil(tg_z);
    amdmacgpu_mtl_compute_encoder_dispatch_threadgroups(enc, gx, gy, gz, tg_x, tg_y, tg_z)
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_compute_encoder_end(enc: *mut AmdMacGpuMtlComputeEncoder) -> c_int {
    if enc.is_null() {
        return -22;
    }
    let enc_ref = unsafe { &*enc };
    let Ok(mut st) = enc_ref.state.lock() else {
        return -5;
    };
    if st.ended {
        return 0;
    }
    st.ended = true;
    if let Ok(mut cmd_st) = enc_ref.cmd.state.lock() {
        cmd_st.active_encoder = false;
    }
    0
}

// ============================================================================
// Unit Tests
// ============================================================================

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CStr;
    use std::mem::{align_of, offset_of, size_of};

    #[test]
    fn mtl_bridge_structs_match_c_abi() {
        assert_eq!(size_of::<AmdMacGpuMtlDeviceInfo>(), 48);
        assert_eq!(align_of::<AmdMacGpuMtlDeviceInfo>(), 8);
        assert_eq!(offset_of!(AmdMacGpuMtlDeviceInfo, registry_id), 16);
        assert_eq!(
            offset_of!(AmdMacGpuMtlDeviceInfo, recommended_max_working_set_size),
            24
        );
        assert_eq!(offset_of!(AmdMacGpuMtlDeviceInfo, max_buffer_length), 32);
        assert_eq!(offset_of!(AmdMacGpuMtlDeviceInfo, has_unified_memory), 40);

        assert_eq!(size_of::<AmdMacGpuMtlComputePipelineInfo>(), 24);
        assert_eq!(align_of::<AmdMacGpuMtlComputePipelineInfo>(), 4);
        assert_eq!(
            offset_of!(AmdMacGpuMtlComputePipelineInfo, thread_execution_width),
            4
        );
        assert_eq!(
            offset_of!(AmdMacGpuMtlComputePipelineInfo, pipeline_flags),
            12
        );
        assert_eq!(
            offset_of!(AmdMacGpuMtlComputePipelineInfo, spirv_word_count),
            16
        );
    }

    #[test]
    fn mock_metal_compute_encoder_lifecycle() {
        std::env::set_var("AMDMACGPU_DARWIN_MOCK", "1");

        let dev = amdmacgpu_mtl_device_create();
        assert!(!dev.is_null());

        let mut info = AmdMacGpuMtlDeviceInfo::default();
        assert_eq!(amdmacgpu_mtl_device_get_info(dev, &mut info), 0);
        assert_eq!(info.vendor_id, 0x1002);
        assert_eq!(info.device_id, 0x747E);

        let name = unsafe { CStr::from_ptr(amdmacgpu_mtl_device_get_name(dev)) }
            .to_str()
            .unwrap();
        assert!(name.contains("0x747e"));

        // Synthetic MTLB header test (skipped when air-translate enforces full AIR parse)
        #[cfg(not(feature = "air-translate"))]
        {
            let hdr: [u8; 16] = *b"MTLB\x01\x00\x02\x00\x00\x00\x00\x00\x00\x00\x00\x00";
            let lib = amdmacgpu_mtl_library_create_from_data(dev, hdr.as_ptr(), hdr.len());
            assert!(!lib.is_null());

            let fn_name = CString::new("vector_add_f32").unwrap();
            let func = amdmacgpu_mtl_library_new_function(lib, fn_name.as_ptr());
            assert!(!func.is_null());

            let pso = amdmacgpu_mtl_compute_pipeline_create(dev, func);
            assert!(!pso.is_null());

            let mut pso_info = AmdMacGpuMtlComputePipelineInfo::default();
            assert_eq!(amdmacgpu_mtl_compute_pipeline_get_info(pso, &mut pso_info), 0);
            assert_eq!(pso_info.max_total_threads_per_threadgroup, 1024);
            assert_eq!(pso_info.thread_execution_width, 32); // RDNA 3 mock

            let payload: [f32; 4] = [1.0, 2.0, 3.0, 4.0];
            let buf_a = amdmacgpu_mtl_buffer_create(dev, 16, 0, payload.as_ptr().cast());
            let buf_out = amdmacgpu_mtl_buffer_create(dev, 16, 0, std::ptr::null());
            assert!(!buf_a.is_null() && !buf_out.is_null());

            let queue = amdmacgpu_mtl_command_queue_create(dev);
            let cmd = amdmacgpu_mtl_command_buffer_create(queue);
            let enc = amdmacgpu_mtl_compute_encoder_create(cmd);
            assert!(!enc.is_null());

            // Commit must fail while encoder is still active
            assert_ne!(amdmacgpu_mtl_command_buffer_commit(cmd, std::ptr::null_mut()), 0);

            assert_eq!(amdmacgpu_mtl_compute_encoder_set_pipeline(enc, pso), 0);
            assert_eq!(amdmacgpu_mtl_compute_encoder_set_buffer(enc, buf_a, 0, 0), 0);
            assert_eq!(amdmacgpu_mtl_compute_encoder_set_buffer(enc, buf_out, 0, 1), 0);
            let params: [u32; 2] = [4, 0x3F80_0000];
            assert_eq!(
                amdmacgpu_mtl_compute_encoder_set_bytes(enc, params.as_ptr().cast(), 8, 2),
                0
            );
            assert_eq!(amdmacgpu_mtl_compute_encoder_set_threadgroup_memory(enc, 256, 0), 0);
            assert_eq!(
                amdmacgpu_mtl_compute_encoder_dispatch_threadgroups(enc, 2, 1, 1, 32, 1, 1),
                0
            );
            assert_eq!(
                amdmacgpu_mtl_compute_encoder_dispatch_threads(enc, 100, 1, 1, 32, 1, 1),
                0
            );
            assert_eq!(amdmacgpu_mtl_compute_encoder_end(enc), 0);
            amdmacgpu_mtl_compute_encoder_destroy(enc);

            let mut seq = 0u64;
            assert_eq!(amdmacgpu_mtl_command_buffer_commit(cmd, &mut seq), 0);
            assert!(seq >= 1);
            assert_eq!(amdmacgpu_mtl_command_buffer_dispatch_count(cmd), 2);
            assert_ne!(
                amdmacgpu_mtl_command_buffer_backend_flags(cmd)
                    & AMDMACGPU_MTL_CMD_FLAG_PM4_SUBMITTED,
                0
            );
            assert_eq!(amdmacgpu_mtl_command_buffer_wait(cmd, u64::MAX), 0);

            amdmacgpu_mtl_command_buffer_destroy(cmd);
            amdmacgpu_mtl_command_queue_destroy(queue);
            amdmacgpu_mtl_buffer_destroy(buf_out);
            amdmacgpu_mtl_buffer_destroy(buf_a);
            amdmacgpu_mtl_compute_pipeline_destroy(pso);
            amdmacgpu_mtl_function_destroy(func);
            amdmacgpu_mtl_library_destroy(lib);
        }

        amdmacgpu_mtl_device_destroy(dev);
    }

    #[cfg(all(target_os = "macos", feature = "air-translate"))]
    #[test]
    fn air_translate_compiles_real_metallib_compute_pipeline_and_encodes_dispatch() {
        use std::path::PathBuf;
        use std::process::Command;

        std::env::set_var("AMDMACGPU_DARWIN_MOCK", "1");

        let metal_src = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("tests")
            .join("fixtures")
            .join("smoke_shaders.metal");
        let tmp_dir = std::env::temp_dir().join(format!("amdmacgpu_m5d_{}", std::process::id()));
        std::fs::create_dir_all(&tmp_dir).unwrap();
        let air_path = tmp_dir.join("smoke.air");
        let lib_path = tmp_dir.join("smoke.metallib");

        assert!(Command::new("xcrun")
            .args([
                "-sdk",
                "macosx",
                "metal",
                "-std=macos-metal2.4",
                "-c",
                metal_src.to_str().unwrap(),
                "-o",
                air_path.to_str().unwrap(),
            ])
            .status()
            .unwrap()
            .success());
        assert!(Command::new("xcrun")
            .args([
                "-sdk",
                "macosx",
                "metallib",
                air_path.to_str().unwrap(),
                "-o",
                lib_path.to_str().unwrap(),
            ])
            .status()
            .unwrap()
            .success());

        let bytes = std::fs::read(&lib_path).unwrap();
        let _ = std::fs::remove_dir_all(&tmp_dir);

        let dev = amdmacgpu_mtl_device_create();
        assert!(!dev.is_null());

        let lib = amdmacgpu_mtl_library_create_from_data(dev, bytes.as_ptr(), bytes.len());
        assert!(!lib.is_null());
        assert!(amdmacgpu_mtl_library_function_count(lib) >= 2);

        let fn_name = CString::new("vector_add_f32").unwrap();
        let func = amdmacgpu_mtl_library_new_function(lib, fn_name.as_ptr());
        assert!(!func.is_null());

        let pso = amdmacgpu_mtl_compute_pipeline_create(dev, func);
        assert!(!pso.is_null());

        let mut pso_info = AmdMacGpuMtlComputePipelineInfo::default();
        assert_eq!(amdmacgpu_mtl_compute_pipeline_get_info(pso, &mut pso_info), 0);
        assert_ne!(pso_info.pipeline_flags & AMDMACGPU_MTL_PSO_FLAG_SPIRV_COMPILED, 0);
        assert!(pso_info.spirv_word_count > 10);

        let queue = amdmacgpu_mtl_command_queue_create(dev);
        let cmd = amdmacgpu_mtl_command_buffer_create(queue);
        let enc = amdmacgpu_mtl_compute_encoder_create(cmd);
        assert_eq!(amdmacgpu_mtl_compute_encoder_set_pipeline(enc, pso), 0);
        assert_eq!(
            amdmacgpu_mtl_compute_encoder_dispatch_threadgroups(enc, 4, 1, 1, 32, 1, 1),
            0
        );
        assert_eq!(amdmacgpu_mtl_compute_encoder_end(enc), 0);
        amdmacgpu_mtl_compute_encoder_destroy(enc);

        let mut seq = 0u64;
        assert_eq!(amdmacgpu_mtl_command_buffer_commit(cmd, &mut seq), 0);
        assert_eq!(amdmacgpu_mtl_command_buffer_wait(cmd, u64::MAX), 0);
        assert_eq!(amdmacgpu_mtl_command_buffer_dispatch_count(cmd), 1);

        amdmacgpu_mtl_command_buffer_destroy(cmd);
        amdmacgpu_mtl_command_queue_destroy(queue);
        amdmacgpu_mtl_compute_pipeline_destroy(pso);
        amdmacgpu_mtl_function_destroy(func);
        amdmacgpu_mtl_library_destroy(lib);
        amdmacgpu_mtl_device_destroy(dev);
    }
}