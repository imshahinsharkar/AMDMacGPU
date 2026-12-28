// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use std::ffi::{c_char, c_void, CString};

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct AMDGpuInfoOut {
    pub vendor_id: u16,
    pub device_id: u16,
    pub revision_id: u8,
    pub is_apu: u8,
    pub active_stage: u16,
    pub family: u32,
    pub vram_size_mb: u32,
    pub bar0_phys: u64,
    pub bar0_size: u64,
    pub bar2_phys: u64,
    pub bar2_size: u64,
    pub bar5_phys: u64,
    pub bar5_size: u64,
    pub ip_discovery_magic: u32,
    pub reserved: u32,
}

#[cfg(target_os = "macos")]
mod iokit {
    use super::*;

    type MachPort = u32;
    type KernReturn = i32;
    type IoObject = u32;
    type IoConnect = u32;

    #[link(name = "IOKit", kind = "framework")]
    extern "C" {
        fn IOServiceMatching(name: *const c_char) -> *mut c_void;
        fn IOServiceGetMatchingService(main_port: MachPort, matching: *mut c_void) -> IoObject;
        fn IOServiceOpen(service: IoObject, owning_task: MachPort, conn_type: u32, connect: *mut IoConnect) -> KernReturn;
        fn IOServiceClose(connect: IoConnect) -> KernReturn;
        fn IOObjectRelease(object: IoObject) -> KernReturn;
        fn IOConnectCallStructMethod(
            connection: IoConnect,
            selector: u32,
            input_struct: *const c_void,
            input_struct_cnt: usize,
            output_struct: *mut c_void,
            output_struct_cnt: *mut usize,
        ) -> KernReturn;
        static mach_task_self_: MachPort;
    }

    pub fn query_kernel_gpu_info() -> Result<AMDGpuInfoOut, KernReturn> {
        unsafe {
            let name = CString::new("AMDGPUBringup").unwrap();
            let matching = IOServiceMatching(name.as_ptr());
            let service = IOServiceGetMatchingService(0, matching);
            if service == 0 {
                return Err(-536870212); // kIOReturnNotFound
            }

            let mut conn: IoConnect = 0;
            let kr = IOServiceOpen(service, mach_task_self_, 0, &mut conn);
            IOObjectRelease(service);
            if kr != 0 {
                return Err(kr);
            }

            let mut info = AMDGpuInfoOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuInfoOut>();
            let kr = IOConnectCallStructMethod(
                conn,
                0, // kSelectorGetGpuInfo
                std::ptr::null(),
                0,
                (&mut info as *mut AMDGpuInfoOut).cast(),
                &mut out_size,
            );
            IOServiceClose(conn);

            if kr == 0 { Ok(info) } else { Err(kr) }
        }
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_probe_device(out_info: *mut AMDGpuInfoOut) -> i32 {
    if out_info.is_null() {
        return -1;
    }
    #[cfg(target_os = "macos")]
    match iokit::query_kernel_gpu_info() {
        Ok(info) => {
            unsafe { *out_info = info; }
            0
        }
        Err(kr) => kr,
    }
    #[cfg(not(target_os = "macos"))]
    {
        -1
    }
}
