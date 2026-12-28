// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use serde::{Deserialize, Serialize};

pub const IP_DISCOVERY_SIGNATURE: u32 = 0x2821_1407;
pub const KSELECTOR_GET_GPU_INFO: u32 = 0;

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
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

impl AMDGpuInfoOut {
    pub fn family_name(&self) -> &'static str {
        match self.family {
            1 => "GFX9 APU (Vega)",
            2 => "RDNA 2",
            3 => "RDNA 3",
            4 => "RDNA 4",
            _ => "Unknown",
        }
    }
}

#[cfg(target_os = "macos")]
mod iokit {
    use super::*;
    use std::ffi::{c_char, c_void, CString};

    type MachPort = u32;
    type KernReturn = i32;
    type IoObject = u32;
    type IoConnect = u32;

    #[link(name = "IOKit", kind = "framework")]
    extern "C" {
        fn IOServiceMatching(name: *const c_char) -> *mut c_void;
        fn IOServiceGetMatchingService(main_port: MachPort, matching: *mut c_void) -> IoObject;
        fn IOServiceOpen(
            service: IoObject,
            owning_task: MachPort,
            conn_type: u32,
            connect: *mut IoConnect,
        ) -> KernReturn;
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
            let name = CString::new("AMDGPUBringup").expect("valid service name");
            let matching = IOServiceMatching(name.as_ptr());
            let service = IOServiceGetMatchingService(0, matching);
            if service == 0 {
                return Err(-536_870_212); // kIOReturnNotFound (0xe00002f0)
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
                KSELECTOR_GET_GPU_INFO,
                std::ptr::null(),
                0,
                (&mut info as *mut AMDGpuInfoOut).cast(),
                &mut out_size,
            );
            IOServiceClose(conn);

            if kr != 0 {
                return Err(kr);
            }
            if out_size != std::mem::size_of::<AMDGpuInfoOut>() {
                return Err(-536_870_206); // kIOReturnBadArgument
            }
            Ok(info)
        }
    }
}

pub fn query_gpu_info() -> Result<AMDGpuInfoOut, i32> {
    #[cfg(target_os = "macos")]
    {
        iokit::query_kernel_gpu_info()
    }
    #[cfg(not(target_os = "macos"))]
    {
        Err(-1)
    }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_probe_device(out_info: *mut AMDGpuInfoOut) -> i32 {
    if out_info.is_null() {
        return -1;
    }
    match query_gpu_info() {
        Ok(info) => {
            unsafe {
                *out_info = info;
            }
            0
        }
        Err(kr) => kr,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::{align_of, offset_of, size_of};

    #[test]
    fn amdgpu_info_out_matches_cpp_abi() {
        assert_eq!(size_of::<AMDGpuInfoOut>(), 72);
        assert_eq!(align_of::<AMDGpuInfoOut>(), 8);
        assert_eq!(offset_of!(AMDGpuInfoOut, vendor_id), 0);
        assert_eq!(offset_of!(AMDGpuInfoOut, device_id), 2);
        assert_eq!(offset_of!(AMDGpuInfoOut, revision_id), 4);
        assert_eq!(offset_of!(AMDGpuInfoOut, is_apu), 5);
        assert_eq!(offset_of!(AMDGpuInfoOut, active_stage), 6);
        assert_eq!(offset_of!(AMDGpuInfoOut, family), 8);
        assert_eq!(offset_of!(AMDGpuInfoOut, vram_size_mb), 12);
        assert_eq!(offset_of!(AMDGpuInfoOut, bar0_phys), 16);
        assert_eq!(offset_of!(AMDGpuInfoOut, bar0_size), 24);
        assert_eq!(offset_of!(AMDGpuInfoOut, bar2_phys), 32);
        assert_eq!(offset_of!(AMDGpuInfoOut, bar2_size), 40);
        assert_eq!(offset_of!(AMDGpuInfoOut, bar5_phys), 48);
        assert_eq!(offset_of!(AMDGpuInfoOut, bar5_size), 56);
        assert_eq!(offset_of!(AMDGpuInfoOut, ip_discovery_magic), 64);
        assert_eq!(offset_of!(AMDGpuInfoOut, reserved), 68);
    }
}