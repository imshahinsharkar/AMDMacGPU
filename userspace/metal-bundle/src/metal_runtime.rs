// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

//! Rust Metal runtime bridge backing `/Library/GPUBundles/AMDMacGPUMetal.bundle`.
//! Routes Metal device, buffer, command queue, command buffer, and library calls
//! through `drm_shim` (AMDGPUBringupUserClient or mock) and optional `metal2vulkan`.

use crate::drm_shim::{
    amdgpu_bo_alloc, amdgpu_bo_cpu_map, amdgpu_bo_cpu_unmap, amdgpu_bo_free,
    amdgpu_cs_ctx_create, amdgpu_cs_ctx_free, amdgpu_cs_query_fence_status, amdgpu_cs_submit,
    amdgpu_darwin_bo_get_gpu_addr, amdgpu_device_deinitialize, amdgpu_device_initialize,
    amdgpu_query_gpu_info, amdgpu_query_info, AmdgpuBo, AmdgpuBoAllocRequest, AmdgpuContext,
    AmdgpuCsFence, AmdgpuCsFenceInfo, AmdgpuCsIbInfo, AmdgpuCsRequest, AmdgpuDevice,
    AmdgpuGpuInfo, DrmAmdgpuMemoryInfo, AMDGPU_DARWIN_LIVE_FD, AMDGPU_DARWIN_MOCK_FD,
};
use crate::PM4_NOP_PACKET;
use std::ffi::{c_char, c_int, c_void, CString};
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

pub const AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND: u32 = 1 << 0;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_AIR_TRANSLATE: u32 = 1 << 1;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_VULKAN_RUNTIME: u32 = 1 << 2;
pub const AMDMACGPU_MTL_RUNTIME_FLAG_VK_ICD_SET: u32 = 1 << 3;

const METALLIB_MAGIC: &[u8; 4] = b"MTLB";
const LLVM_BITCODE_MAGIC: &[u8; 4] = b"BC\xC0\xDE";
const LLVM_WRAPPER_MAGIC: [u8; 4] = 0x0B17_C0DEu32.to_le_bytes();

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
    committed: bool,
    completed: bool,
    fence_seq: u64,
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
        }
    }
}

pub struct AmdMacGpuMtlLibrary {
    _dev: Arc<AmdMacGpuMtlDevice>,
    _raw_bytes: Vec<u8>,
    function_names: Vec<CString>,
}

fn family_label(family_id: u32) -> &'static str {
    match family_id {
        AMDGPU_FAMILY_RV => "GFX9/Vega",
        AMDGPU_FAMILY_NV => "RDNA 2",
        AMDGPU_FAMILY_GC_11_0_0 => "RDNA 3",
        AMDGPU_FAMILY_GC_12_0_0 => "RDNA 4",
        _ => "AMD",
    }
}

fn mock_env_enabled() -> bool {
    std::env::var("AMDMACGPU_DARWIN_MOCK")
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false)
}

unsafe fn borrow_mtl_device(dev: *mut AmdMacGpuMtlDevice) -> Option<Arc<AmdMacGpuMtlDevice>> {
    if dev.is_null() {
        return None;
    }
    Arc::increment_strong_count(dev);
    Some(Arc::from_raw(dev))
}

unsafe fn borrow_mtl_queue(
    queue: *mut AmdMacGpuMtlCommandQueue,
) -> Option<Arc<AmdMacGpuMtlCommandQueue>> {
    if queue.is_null() {
        return None;
    }
    Arc::increment_strong_count(queue);
    Some(Arc::from_raw(queue))
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_create() -> *mut AmdMacGpuMtlDevice {
    let use_mock = mock_env_enabled();
    let fd = if use_mock {
        AMDGPU_DARWIN_MOCK_FD
    } else {
        AMDGPU_DARWIN_LIVE_FD
    };

    let mut major = 0u32;
    let mut minor = 0u32;
    let mut drm_dev: *mut AmdgpuDevice = std::ptr::null_mut();
    if amdgpu_device_initialize(fd, &mut major, &mut minor, &mut drm_dev) != 0 || drm_dev.is_null() {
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
    if dev.is_null() {
        return;
    }
    unsafe {
        drop(Arc::from_raw(dev));
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_get_info(
    dev: *mut AmdMacGpuMtlDevice,
    out_info: *mut AmdMacGpuMtlDeviceInfo,
) -> c_int {
    if dev.is_null() || out_info.is_null() {
        return -22; // -EINVAL
    }
    let dev_ref = unsafe { &*dev };
    unsafe {
        *out_info = dev_ref.info;
    }
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_device_get_name(dev: *mut AmdMacGpuMtlDevice) -> *const c_char {
    if dev.is_null() {
        return std::ptr::null();
    }
    let dev_ref = unsafe { &*dev };
    dev_ref.name.as_ptr()
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_create(
    dev: *mut AmdMacGpuMtlDevice,
    length: u64,
    storage_mode: u32,
    initial_bytes: *const c_void,
) -> *mut AmdMacGpuMtlBuffer {
    if dev.is_null() || length == 0 {
        return std::ptr::null_mut();
    }
    let Some(dev_arc) = (unsafe { borrow_mtl_device(dev) }) else {
        return std::ptr::null_mut();
    };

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
        return std::ptr::null_mut();
    }

    let mut cpu_ptr: *mut c_void = std::ptr::null_mut();
    if !want_private {
        if amdgpu_bo_cpu_map(bo, &mut cpu_ptr) != 0 || cpu_ptr.is_null() {
            let _ = amdgpu_bo_free(bo);
            return std::ptr::null_mut();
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

    Box::into_raw(Box::new(AmdMacGpuMtlBuffer {
        _dev: dev_arc,
        bo,
        cpu_ptr,
        length,
        gpu_addr,
    }))
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_buffer_destroy(buf: *mut AmdMacGpuMtlBuffer) {
    if buf.is_null() {
        return;
    }
    unsafe {
        drop(Box::from_raw(buf));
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
    let Some(dev_arc) = (unsafe { borrow_mtl_device(dev) }) else {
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
    if queue.is_null() {
        return;
    }
    unsafe {
        drop(Arc::from_raw(queue));
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_create(
    queue: *mut AmdMacGpuMtlCommandQueue,
) -> *mut AmdMacGpuMtlCommandBuffer {
    let Some(queue_arc) = (unsafe { borrow_mtl_queue(queue) }) else {
        return std::ptr::null_mut();
    };

    Box::into_raw(Box::new(AmdMacGpuMtlCommandBuffer {
        queue: queue_arc,
        state: Mutex::new(CmdBufState {
            ib_bo: std::ptr::null_mut(),
            committed: false,
            completed: false,
            fence_seq: 0,
        }),
    }))
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_destroy(cmd: *mut AmdMacGpuMtlCommandBuffer) {
    if cmd.is_null() {
        return;
    }
    unsafe {
        drop(Box::from_raw(cmd));
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_command_buffer_commit(
    cmd: *mut AmdMacGpuMtlCommandBuffer,
    fence_seq_out: *mut u64,
) -> c_int {
    if cmd.is_null() {
        return -22; // -EINVAL
    }
    let cmd_ref = unsafe { &*cmd };
    let Ok(_qguard) = cmd_ref.queue.submit_lock.lock() else {
        return -5;
    };
    let Ok(mut st) = cmd_ref.state.lock() else {
        return -5;
    };
    if st.committed {
        return -22;
    }

    // Allocate a 4 KiB GTT IB BO and write 4 PM4 NOP dwords (placeholder until M5D RADV dispatch)
    let mut ib_req = AmdgpuBoAllocRequest {
        alloc_size: 4096,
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
        let words = std::slice::from_raw_parts_mut(cpu_ptr.cast::<u32>(), 4);
        words.fill(PM4_NOP_PACKET);
    }
    let _ = amdgpu_bo_cpu_unmap(ib_bo);

    let mut ib_gpu_addr = 0u64;
    let _ = amdgpu_darwin_bo_get_gpu_addr(ib_bo, &mut ib_gpu_addr);

    let mut ib = AmdgpuCsIbInfo {
        flags: 0,
        ib_mc_address: ib_gpu_addr,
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

    let rc = amdgpu_cs_submit(cmd_ref.queue.ctx, 0, &mut cs_req, 1);
    if rc != 0 {
        let _ = amdgpu_bo_free(ib_bo);
        return rc;
    }

    st.ib_bo = ib_bo;
    st.committed = true;
    st.fence_seq = cs_req.seq_no;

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
        return -60; // -ETIMEDOUT on macOS
    }

    st.completed = true;
    if !st.ib_bo.is_null() {
        let _ = amdgpu_bo_free(st.ib_bo);
        st.ib_bo = std::ptr::null_mut();
    }
    0
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_create_from_data(
    dev: *mut AmdMacGpuMtlDevice,
    bytes: *const u8,
    len: usize,
) -> *mut AmdMacGpuMtlLibrary {
    if dev.is_null() || bytes.is_null() || len < 4 {
        return std::ptr::null_mut();
    }
    let Some(dev_arc) = (unsafe { borrow_mtl_device(dev) }) else {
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
            if let Ok(cs) = CString::new(f.name.as_ref()) {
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

    Box::into_raw(Box::new(AmdMacGpuMtlLibrary {
        _dev: dev_arc,
        _raw_bytes: slice.to_vec(),
        function_names,
    }))
}

#[no_mangle]
pub extern "C" fn amdmacgpu_mtl_library_destroy(lib: *mut AmdMacGpuMtlLibrary) {
    if lib.is_null() {
        return;
    }
    unsafe {
        drop(Box::from_raw(lib));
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CStr;
    use std::mem::{align_of, offset_of, size_of};

    #[test]
    fn mtl_device_info_matches_c_abi() {
        assert_eq!(size_of::<AmdMacGpuMtlDeviceInfo>(), 48);
        assert_eq!(align_of::<AmdMacGpuMtlDeviceInfo>(), 8);
        assert_eq!(offset_of!(AmdMacGpuMtlDeviceInfo, registry_id), 16);
        assert_eq!(
            offset_of!(AmdMacGpuMtlDeviceInfo, recommended_max_working_set_size),
            24
        );
        assert_eq!(offset_of!(AmdMacGpuMtlDeviceInfo, max_buffer_length), 32);
        assert_eq!(offset_of!(AmdMacGpuMtlDeviceInfo, has_unified_memory), 40);
    }

    #[test]
    fn mock_metal_runtime_lifecycle() {
        std::env::set_var("AMDMACGPU_DARWIN_MOCK", "1");

        let dev = amdmacgpu_mtl_device_create();
        assert!(!dev.is_null());

        let mut info = AmdMacGpuMtlDeviceInfo::default();
        assert_eq!(amdmacgpu_mtl_device_get_info(dev, &mut info), 0);
        assert_eq!(info.vendor_id, 0x1002);
        assert_eq!(info.device_id, 0x747E);
        assert_ne!(info.runtime_flags & AMDMACGPU_MTL_RUNTIME_FLAG_MOCK_BACKEND, 0);

        let name = unsafe { CStr::from_ptr(amdmacgpu_mtl_device_get_name(dev)) }
            .to_str()
            .unwrap();
        assert!(name.contains("0x747e"));

        // Buffer alloc + initial bytes copy + GPU address
        let payload: [u32; 4] = [0x1122_3344, 0x5566_7788, 0x99AA_BBCC, 0xDDEE_FF00];
        let buf = amdmacgpu_mtl_buffer_create(dev, 16, 0, payload.as_ptr().cast());
        assert!(!buf.is_null());
        assert_eq!(amdmacgpu_mtl_buffer_length(buf), 16);
        assert_ne!(amdmacgpu_mtl_buffer_gpu_address(buf), 0);

        let contents = amdmacgpu_mtl_buffer_contents(buf).cast::<u32>();
        assert!(!contents.is_null());
        let readback = unsafe { std::slice::from_raw_parts(contents, 4) };
        assert_eq!(readback, &payload);
        amdmacgpu_mtl_buffer_destroy(buf);

        // Command queue + command buffer commit & wait
        let queue = amdmacgpu_mtl_command_queue_create(dev);
        assert!(!queue.is_null());
        let cmd = amdmacgpu_mtl_command_buffer_create(queue);
        assert!(!cmd.is_null());
        let mut seq = 0u64;
        assert_eq!(amdmacgpu_mtl_command_buffer_commit(cmd, &mut seq), 0);
        assert!(seq >= 1);
        assert_eq!(amdmacgpu_mtl_command_buffer_wait(cmd, u64::MAX), 0);
        amdmacgpu_mtl_command_buffer_destroy(cmd);
        amdmacgpu_mtl_command_queue_destroy(queue);

        // Invalid library bytes must be rejected cleanly
        let bad_lib = amdmacgpu_mtl_library_create_from_data(dev, b"NOPE".as_ptr(), 4);
        assert!(bad_lib.is_null());

        amdmacgpu_mtl_device_destroy(dev);
    }
}
