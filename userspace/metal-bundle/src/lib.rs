// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use serde::{Deserialize, Serialize};

pub const IP_DISCOVERY_SIGNATURE: u32 = 0x2821_1407;
pub const KSELECTOR_GET_GPU_INFO: u32 = 0;
pub const KSELECTOR_GET_IP_BLOCKS: u32 = 3;
pub const KSELECTOR_GET_FW_STATUS: u32 = 4;

pub const MAX_IP_BASE_ADDRESSES: usize = 6;
pub const MAX_IP_BLOCKS_PER_CALL: usize = 48;

pub const FW_FLAG_PROBED: u32 = 1 << 0;
pub const FW_FLAG_MMIO_AVAILABLE: u32 = 1 << 1;
pub const FW_FLAG_SMN_ATTEMPTED: u32 = 1 << 2;
pub const FW_FLAG_SMN_SKIPPED_APU: u32 = 1 << 3;
pub const FW_FLAG_PSP_BOOTLOADER_READY: u32 = 1 << 4;
pub const FW_FLAG_PSP_SOS_ALIVE: u32 = 1 << 5;
pub const FW_FLAG_SMU_FW_INTERRUPTS_EN: u32 = 1 << 6;
pub const FW_FLAG_SMU_RESPONSE_READY: u32 = 1 << 7;
pub const FW_FLAG_SMU_IN_RESET: u32 = 1 << 8;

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

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuIpBlockOut {
    pub die_id: u16,
    pub hw_id: u16,
    pub instance_number: u8,
    pub major: u8,
    pub minor: u8,
    pub revision: u8,
    pub sub_revision: u8,
    pub variant: u8,
    pub harvest: u8,
    pub num_base_address: u8,
    pub reserved: u32,
    pub base_addresses: [u64; MAX_IP_BASE_ADDRESSES],
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy)]
pub struct AMDGpuIpBlocksIn {
    pub start_index: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct AMDGpuIpBlocksOut {
    pub total_blocks: u32,
    pub start_index: u32,
    pub returned_blocks: u32,
    pub table_version: u16,
    pub num_dies: u16,
    pub read_method: u8,
    pub binary_checksum_ok: u8,
    pub table_checksum_ok: u8,
    pub base_addr_64_bit: u8,
    pub binary_size: u32,
    pub reserved: u64,
    pub blocks: [AMDGpuIpBlockOut; MAX_IP_BLOCKS_PER_CALL],
}

impl Default for AMDGpuIpBlocksOut {
    fn default() -> Self {
        Self {
            total_blocks: 0,
            start_index: 0,
            returned_blocks: 0,
            table_version: 0,
            num_dies: 0,
            read_method: 0,
            binary_checksum_ok: 0,
            table_checksum_ok: 0,
            base_addr_64_bit: 0,
            binary_size: 0,
            reserved: 0,
            blocks: [AMDGpuIpBlockOut::default(); MAX_IP_BLOCKS_PER_CALL],
        }
    }
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuFwStatusOut {
    pub probe_flags: u32,
    pub active_stage: u32,
    pub nbif_major: u8,
    pub nbif_minor: u8,
    pub mp0_major: u8,
    pub mp0_minor: u8,
    pub mp1_major: u8,
    pub mp1_minor: u8,
    pub reserved0: u16,
    pub pcie_index2_reg: u32,
    pub pcie_data2_reg: u32,
    pub mp0_base_dword: u32,
    pub mp1_base_dword: u32,
    pub smn_mp1_fw_flags_addr: u32,
    pub smn_mp1_pub_ctrl_addr: u32,
    pub mp0_c2p_msg_33: u32,
    pub mp0_c2p_msg_35: u32,
    pub mp0_c2p_msg_81: u32,
    pub mp1_c2p_msg_82: u32,
    pub mp1_c2p_msg_90: u32,
    pub smn_mp1_fw_flags: u32,
    pub smn_mp1_pub_ctrl: u32,
    pub reserved1: u32,
}

impl AMDGpuFwStatusOut {
    pub fn probed(&self) -> bool { (self.probe_flags & FW_FLAG_PROBED) != 0 }
    pub fn smn_attempted(&self) -> bool { (self.probe_flags & FW_FLAG_SMN_ATTEMPTED) != 0 }
    pub fn smn_skipped_apu(&self) -> bool { (self.probe_flags & FW_FLAG_SMN_SKIPPED_APU) != 0 }
    pub fn psp_bootloader_ready(&self) -> bool { (self.probe_flags & FW_FLAG_PSP_BOOTLOADER_READY) != 0 }
    pub fn psp_sos_alive(&self) -> bool { (self.probe_flags & FW_FLAG_PSP_SOS_ALIVE) != 0 }
    pub fn smu_interrupts_enabled(&self) -> bool { (self.probe_flags & FW_FLAG_SMU_FW_INTERRUPTS_EN) != 0 }
    pub fn smu_response_ready(&self) -> bool { (self.probe_flags & FW_FLAG_SMU_RESPONSE_READY) != 0 }
    pub fn smu_in_reset(&self) -> bool { (self.probe_flags & FW_FLAG_SMU_IN_RESET) != 0 }
}

#[derive(Debug, Default, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuIpDiscoverySummary {
    pub table_version: u16,
    pub num_dies: u16,
    pub read_method: u8,
    pub binary_checksum_ok: bool,
    pub table_checksum_ok: bool,
    pub base_addr_64_bit: bool,
    pub binary_size: u32,
    pub blocks: Vec<AMDGpuIpBlockOut>,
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

impl AMDGpuIpDiscoverySummary {
    pub fn read_method_name(&self) -> &'static str {
        match self.read_method {
            1 => "bar0-direct",
            2 => "mm-index-indirect",
            _ => "none",
        }
    }
}

pub fn hw_id_name(hw_id: u16) -> &'static str {
    match hw_id {
        1 => "MP1",
        2 => "MP2",
        10 => "PWR",
        11 => "GC",
        12 => "VCN",
        13 => "AUDIO_AZ",
        14 => "ACP",
        15 => "DCI",
        34 => "MMHUB",
        35 => "ATHUB",
        40 => "OSSSYS",
        41 => "HDP",
        42 => "SDMA0",
        43 => "SDMA1",
        49 => "SMUIO",
        50 => "THM",
        51 => "CLK",
        52 => "UMC",
        108 => "NBIF",
        255 => "MP0",
        271 => "DMU",
        _ => "UNKNOWN",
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

    fn open_user_client() -> Result<IoConnect, KernReturn> {
        unsafe {
            let name = CString::new("AMDGPUBringup").expect("valid service name");
            let matching = IOServiceMatching(name.as_ptr());
            let service = IOServiceGetMatchingService(0, matching);
            if service == 0 {
                return Err(-536_870_212); // kIOReturnNotFound
            }

            let mut conn: IoConnect = 0;
            let kr = IOServiceOpen(service, mach_task_self_, 0, &mut conn);
            IOObjectRelease(service);
            if kr != 0 { Err(kr) } else { Ok(conn) }
        }
    }

    pub fn query_kernel_gpu_info() -> Result<AMDGpuInfoOut, KernReturn> {
        let conn = open_user_client()?;
        let mut info = AMDGpuInfoOut::default();
        let mut out_size = std::mem::size_of::<AMDGpuInfoOut>();
        let kr = unsafe {
            IOConnectCallStructMethod(
                conn,
                KSELECTOR_GET_GPU_INFO,
                std::ptr::null(),
                0,
                (&mut info as *mut AMDGpuInfoOut).cast(),
                &mut out_size,
            )
        };
        unsafe { IOServiceClose(conn); }

        if kr != 0 {
            return Err(kr);
        }
        if out_size != std::mem::size_of::<AMDGpuInfoOut>() {
            return Err(-536_870_206); // kIOReturnBadArgument
        }
        Ok(info)
    }

    pub fn query_kernel_ip_blocks() -> Result<AMDGpuIpDiscoverySummary, KernReturn> {
        let conn = open_user_client()?;
        let mut summary = AMDGpuIpDiscoverySummary::default();
        let mut start_index: u32 = 0;

        loop {
            let input = AMDGpuIpBlocksIn { start_index, reserved: 0 };
            let mut page = AMDGpuIpBlocksOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuIpBlocksOut>();

            let kr = unsafe {
                IOConnectCallStructMethod(
                    conn,
                    KSELECTOR_GET_IP_BLOCKS,
                    (&input as *const AMDGpuIpBlocksIn).cast(),
                    std::mem::size_of::<AMDGpuIpBlocksIn>(),
                    (&mut page as *mut AMDGpuIpBlocksOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 {
                unsafe { IOServiceClose(conn); }
                return Err(kr);
            }

            if start_index == 0 {
                summary.table_version = page.table_version;
                summary.num_dies = page.num_dies;
                summary.read_method = page.read_method;
                summary.binary_checksum_ok = page.binary_checksum_ok != 0;
                summary.table_checksum_ok = page.table_checksum_ok != 0;
                summary.base_addr_64_bit = page.base_addr_64_bit != 0;
                summary.binary_size = page.binary_size;
            }

            let count = (page.returned_blocks as usize).min(MAX_IP_BLOCKS_PER_CALL);
            summary.blocks.extend_from_slice(&page.blocks[..count]);

            if count == 0 || (summary.blocks.len() as u32) >= page.total_blocks {
                break;
            }
            start_index = start_index.saturating_add(count as u32);
        }

        unsafe { IOServiceClose(conn); }
        Ok(summary)
    }

    pub fn query_kernel_fw_status() -> Result<AMDGpuFwStatusOut, KernReturn> {
        let conn = open_user_client()?;
        let mut status = AMDGpuFwStatusOut::default();
        let mut out_size = std::mem::size_of::<AMDGpuFwStatusOut>();
        let kr = unsafe {
            IOConnectCallStructMethod(
                conn,
                KSELECTOR_GET_FW_STATUS,
                std::ptr::null(),
                0,
                (&mut status as *mut AMDGpuFwStatusOut).cast(),
                &mut out_size,
            )
        };
        unsafe { IOServiceClose(conn); }

        if kr != 0 {
            return Err(kr);
        }
        if out_size != std::mem::size_of::<AMDGpuFwStatusOut>() {
            return Err(-536_870_206); // kIOReturnBadArgument
        }
        Ok(status)
    }
}

pub fn query_gpu_info() -> Result<AMDGpuInfoOut, i32> {
    #[cfg(target_os = "macos")]
    { iokit::query_kernel_gpu_info() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

pub fn query_ip_blocks() -> Result<AMDGpuIpDiscoverySummary, i32> {
    #[cfg(target_os = "macos")]
    { iokit::query_kernel_ip_blocks() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

pub fn query_fw_status() -> Result<AMDGpuFwStatusOut, i32> {
    #[cfg(target_os = "macos")]
    { iokit::query_kernel_fw_status() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

#[no_mangle]
pub extern "C" fn amdmacgpu_probe_device(out_info: *mut AMDGpuInfoOut) -> i32 {
    if out_info.is_null() {
        return -1;
    }
    match query_gpu_info() {
        Ok(info) => {
            unsafe { *out_info = info; }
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
    fn kernel_userclient_structs_match_cpp_abi() {
        assert_eq!(size_of::<AMDGpuInfoOut>(), 72);
        assert_eq!(align_of::<AMDGpuInfoOut>(), 8);

        assert_eq!(size_of::<AMDGpuIpBlockOut>(), 64);
        assert_eq!(align_of::<AMDGpuIpBlockOut>(), 8);
        assert_eq!(offset_of!(AMDGpuIpBlockOut, hw_id), 2);
        assert_eq!(offset_of!(AMDGpuIpBlockOut, num_base_address), 11);
        assert_eq!(offset_of!(AMDGpuIpBlockOut, base_addresses), 16);

        assert_eq!(size_of::<AMDGpuIpBlocksIn>(), 8);

        assert_eq!(size_of::<AMDGpuIpBlocksOut>(), 3104);
        assert!(size_of::<AMDGpuIpBlocksOut>() < 4096);
        assert_eq!(offset_of!(AMDGpuIpBlocksOut, table_version), 12);
        assert_eq!(offset_of!(AMDGpuIpBlocksOut, read_method), 16);
        assert_eq!(offset_of!(AMDGpuIpBlocksOut, blocks), 32);
    }

    #[test]
    fn fw_status_out_matches_cpp_abi() {
        assert_eq!(size_of::<AMDGpuFwStatusOut>(), 72);
        assert_eq!(align_of::<AMDGpuFwStatusOut>(), 4);
        assert_eq!(offset_of!(AMDGpuFwStatusOut, nbif_major), 8);
        assert_eq!(offset_of!(AMDGpuFwStatusOut, pcie_index2_reg), 16);
        assert_eq!(offset_of!(AMDGpuFwStatusOut, smn_mp1_fw_flags_addr), 32);
        assert_eq!(offset_of!(AMDGpuFwStatusOut, mp0_c2p_msg_33), 40);
        assert_eq!(offset_of!(AMDGpuFwStatusOut, smn_mp1_fw_flags), 60);
        assert_eq!(offset_of!(AMDGpuFwStatusOut, smn_mp1_pub_ctrl), 64);
    }
}