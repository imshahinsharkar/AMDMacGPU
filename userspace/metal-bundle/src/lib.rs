// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use serde::{Deserialize, Serialize};

pub mod drm_shim;

pub const IP_DISCOVERY_SIGNATURE: u32 = 0x2821_1407;
pub const PM4_NOP_PACKET: u32 = 0xFFFF_1000;

pub const KSELECTOR_GET_GPU_INFO: u32 = 0;
pub const KSELECTOR_ALLOC_BO: u32 = 1;
pub const KSELECTOR_SUBMIT_CS: u32 = 2;
pub const KSELECTOR_GET_IP_BLOCKS: u32 = 3;
pub const KSELECTOR_GET_FW_STATUS: u32 = 4;
pub const KSELECTOR_FREE_BO: u32 = 5;
pub const KSELECTOR_GET_MEM_STATS: u32 = 6;
pub const KSELECTOR_WAIT_FENCE: u32 = 7;
pub const KSELECTOR_GET_RING_STATS: u32 = 8;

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

pub const BO_DOMAIN_GART: u32 = 1;
pub const BO_DOMAIN_VRAM: u32 = 2;

pub const BO_FLAG_CPU_ACCESS: u32 = 1 << 0;
pub const BO_FLAG_ZERO_INIT: u32 = 1 << 1;
pub const BO_FLAG_MAPPABLE: u32 = 1 << 8;

pub const RING_ID_GFX0: u32 = 0;

pub const CS_FLAG_USE_RELEASE_MEM: u32 = 1 << 0;
pub const CS_FLAG_DRY_RUN_ONLY: u32 = 1 << 1;
pub const CS_OUT_FLAG_DRY_RUN_COMPLETED: u32 = 1 << 8;
pub const CS_OUT_FLAG_DOORBELL_RUNG: u32 = 1 << 9;
pub const CS_OUT_FLAG_USED_RELEASE_MEM: u32 = 1 << 10;

pub const RING_FLAG_READY: u32 = 1 << 0;
pub const RING_FLAG_DRY_RUN_MODE: u32 = 1 << 1;
pub const RING_FLAG_HW_DOORBELL: u32 = 1 << 2;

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

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuAllocBoIn {
    pub size_bytes: u64,
    pub domain: u32,
    pub flags: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuAllocBoOut {
    pub handle: u32,
    pub domain: u32,
    pub aligned_size: u64,
    pub gpu_addr: u64,
    pub first_phys_addr: u64,
    pub page_count: u32,
    pub bo_flags: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct AMDGpuFreeBoIn {
    pub handle: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuMemStatsOut {
    pub allocator_ready: u32,
    pub active_bo_count: u32,
    pub vram_arena_start: u64,
    pub vram_arena_size: u64,
    pub vram_used_bytes: u64,
    pub gart_aperture_base: u64,
    pub gart_aperture_size: u64,
    pub gart_used_bytes: u64,
    pub gart_table_phys_addr: u64,
    pub gart_pte_count: u32,
    pub active_gart_ptes: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuSubmitCsIn {
    pub ring_id: u32,
    pub ib_bo_handle: u32,
    pub ib_byte_offset: u32,
    pub ib_dword_count: u32,
    pub flags: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuSubmitCsOut {
    pub fence_seq: u64,
    pub ring_wptr_before: u64,
    pub ring_wptr_after: u64,
    pub dwords_emitted: u32,
    pub submit_flags: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuWaitFenceIn {
    pub fence_seq: u64,
    pub ring_id: u32,
    pub timeout_ms: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuWaitFenceOut {
    pub completed_seq: u64,
    pub signaled: u32,
    pub elapsed_us: u32,
    pub status_flags: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct AMDGpuRingStatsOut {
    pub ring_ready: u32,
    pub ring_flags: u32,
    pub ring_size_dwords: u32,
    pub doorbell_dword_offset: u32,
    pub ring_gpu_addr: u64,
    pub ring_phys_addr: u64,
    pub wb_gpu_addr: u64,
    pub wb_phys_addr: u64,
    pub wptr_dwords: u64,
    pub rptr_dwords: u64,
    pub last_submitted_fence: u64,
    pub last_completed_fence: u64,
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

impl AMDGpuRingStatsOut {
    pub fn mode_name(&self) -> &'static str {
        if (self.ring_flags & RING_FLAG_HW_DOORBELL) != 0 {
            "hw-doorbell"
        } else if (self.ring_flags & RING_FLAG_DRY_RUN_MODE) != 0 {
            "dry-run"
        } else {
            "inactive"
        }
    }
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

    pub type MachPort = u32;
    pub type KernReturn = i32;
    pub type IoObject = u32;
    pub type IoConnect = u32;

    const K_IO_MAP_ANYWHERE: u32 = 0x0000_0001;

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
        fn IOConnectMapMemory64(
            connect: IoConnect,
            memory_type: u32,
            into_task: MachPort,
            at_address: *mut u64,
            of_size: *mut u64,
            options: u32,
        ) -> KernReturn;
        fn IOConnectUnmapMemory64(
            connect: IoConnect,
            memory_type: u32,
            from_task: MachPort,
            at_address: u64,
        ) -> KernReturn;
        static mach_task_self_: MachPort;
    }

    pub struct GpuSession {
        conn: IoConnect,
    }

    // IOKit Mach send rights are process-wide handles; synchronization is managed by callers.
    unsafe impl Send for GpuSession {}
    unsafe impl Sync for GpuSession {}

    pub struct MappedBo<'a> {
        session: &'a GpuSession,
        handle: u32,
        addr: u64,
        size: usize,
    }

    impl<'a> MappedBo<'a> {
        pub fn as_slice(&self) -> &[u8] {
            unsafe { std::slice::from_raw_parts(self.addr as *const u8, self.size) }
        }

        pub fn as_mut_slice(&mut self) -> &mut [u8] {
            unsafe { std::slice::from_raw_parts_mut(self.addr as *mut u8, self.size) }
        }

        pub fn len(&self) -> usize {
            self.size
        }

        pub fn is_empty(&self) -> bool {
            self.size == 0
        }
    }

    impl Drop for MappedBo<'_> {
        fn drop(&mut self) {
            let _ = self.session.unmap_bo_raw(self.handle, self.addr);
        }
    }

    impl Drop for GpuSession {
        fn drop(&mut self) {
            unsafe {
                let _ = IOServiceClose(self.conn);
            }
        }
    }

    impl GpuSession {
        pub fn open() -> Result<Self, KernReturn> {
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
                if kr != 0 { Err(kr) } else { Ok(Self { conn }) }
            }
        }

        pub fn get_gpu_info(&self) -> Result<AMDGpuInfoOut, KernReturn> {
            let mut info = AMDGpuInfoOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuInfoOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_GET_GPU_INFO,
                    std::ptr::null(),
                    0,
                    (&mut info as *mut AMDGpuInfoOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuInfoOut>() {
                return Err(-536_870_206);
            }
            Ok(info)
        }

        pub fn get_ip_blocks(&self) -> Result<AMDGpuIpDiscoverySummary, KernReturn> {
            let mut summary = AMDGpuIpDiscoverySummary::default();
            let mut start_index: u32 = 0;

            loop {
                let input = AMDGpuIpBlocksIn { start_index, reserved: 0 };
                let mut page = AMDGpuIpBlocksOut::default();
                let mut out_size = std::mem::size_of::<AMDGpuIpBlocksOut>();

                let kr = unsafe {
                    IOConnectCallStructMethod(
                        self.conn,
                        KSELECTOR_GET_IP_BLOCKS,
                        (&input as *const AMDGpuIpBlocksIn).cast(),
                        std::mem::size_of::<AMDGpuIpBlocksIn>(),
                        (&mut page as *mut AMDGpuIpBlocksOut).cast(),
                        &mut out_size,
                    )
                };
                if kr != 0 { return Err(kr); }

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
            Ok(summary)
        }

        pub fn get_fw_status(&self) -> Result<AMDGpuFwStatusOut, KernReturn> {
            let mut status = AMDGpuFwStatusOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuFwStatusOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_GET_FW_STATUS,
                    std::ptr::null(),
                    0,
                    (&mut status as *mut AMDGpuFwStatusOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuFwStatusOut>() {
                return Err(-536_870_206);
            }
            Ok(status)
        }

        pub fn get_mem_stats(&self) -> Result<AMDGpuMemStatsOut, KernReturn> {
            let mut stats = AMDGpuMemStatsOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuMemStatsOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_GET_MEM_STATS,
                    std::ptr::null(),
                    0,
                    (&mut stats as *mut AMDGpuMemStatsOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuMemStatsOut>() {
                return Err(-536_870_206);
            }
            Ok(stats)
        }

        pub fn get_ring_stats(&self) -> Result<AMDGpuRingStatsOut, KernReturn> {
            let mut stats = AMDGpuRingStatsOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuRingStatsOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_GET_RING_STATS,
                    std::ptr::null(),
                    0,
                    (&mut stats as *mut AMDGpuRingStatsOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuRingStatsOut>() {
                return Err(-536_870_206);
            }
            Ok(stats)
        }

        pub fn alloc_bo(&self, size_bytes: u64, domain: u32, flags: u32) -> Result<AMDGpuAllocBoOut, KernReturn> {
            let input = AMDGpuAllocBoIn { size_bytes, domain, flags };
            let mut out = AMDGpuAllocBoOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuAllocBoOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_ALLOC_BO,
                    (&input as *const AMDGpuAllocBoIn).cast(),
                    std::mem::size_of::<AMDGpuAllocBoIn>(),
                    (&mut out as *mut AMDGpuAllocBoOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuAllocBoOut>() {
                return Err(-536_870_206);
            }
            Ok(out)
        }

        pub fn free_bo(&self, handle: u32) -> Result<(), KernReturn> {
            let input = AMDGpuFreeBoIn { handle, reserved: 0 };
            let mut out_size: usize = 0;
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_FREE_BO,
                    (&input as *const AMDGpuFreeBoIn).cast(),
                    std::mem::size_of::<AMDGpuFreeBoIn>(),
                    std::ptr::null_mut(),
                    &mut out_size,
                )
            };
            if kr != 0 { Err(kr) } else { Ok(()) }
        }

        pub fn map_bo_raw(&self, handle: u32) -> Result<(u64, usize), KernReturn> {
            let mut addr: u64 = 0;
            let mut size: u64 = 0;
            let kr = unsafe {
                IOConnectMapMemory64(
                    self.conn,
                    handle,
                    mach_task_self_,
                    &mut addr,
                    &mut size,
                    K_IO_MAP_ANYWHERE,
                )
            };
            if kr != 0 { Err(kr) } else { Ok((addr, size as usize)) }
        }

        pub fn unmap_bo_raw(&self, handle: u32, addr: u64) -> Result<(), KernReturn> {
            let kr = unsafe {
                IOConnectUnmapMemory64(self.conn, handle, mach_task_self_, addr)
            };
            if kr != 0 { Err(kr) } else { Ok(()) }
        }

        pub fn map_bo(&self, handle: u32) -> Result<MappedBo<'_>, KernReturn> {
            let (addr, size) = self.map_bo_raw(handle)?;
            Ok(MappedBo {
                session: self,
                handle,
                addr,
                size,
            })
        }

        pub fn submit_cs(
            &self,
            ring_id: u32,
            ib_bo_handle: u32,
            ib_byte_offset: u32,
            ib_dword_count: u32,
            flags: u32,
        ) -> Result<AMDGpuSubmitCsOut, KernReturn> {
            let input = AMDGpuSubmitCsIn {
                ring_id,
                ib_bo_handle,
                ib_byte_offset,
                ib_dword_count,
                flags,
                reserved: 0,
            };
            let mut out = AMDGpuSubmitCsOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuSubmitCsOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_SUBMIT_CS,
                    (&input as *const AMDGpuSubmitCsIn).cast(),
                    std::mem::size_of::<AMDGpuSubmitCsIn>(),
                    (&mut out as *mut AMDGpuSubmitCsOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuSubmitCsOut>() {
                return Err(-536_870_206);
            }
            Ok(out)
        }

        pub fn wait_fence(
            &self,
            ring_id: u32,
            fence_seq: u64,
            timeout_ms: u32,
        ) -> Result<AMDGpuWaitFenceOut, KernReturn> {
            let input = AMDGpuWaitFenceIn {
                fence_seq,
                ring_id,
                timeout_ms,
            };
            let mut out = AMDGpuWaitFenceOut::default();
            let mut out_size = std::mem::size_of::<AMDGpuWaitFenceOut>();
            let kr = unsafe {
                IOConnectCallStructMethod(
                    self.conn,
                    KSELECTOR_WAIT_FENCE,
                    (&input as *const AMDGpuWaitFenceIn).cast(),
                    std::mem::size_of::<AMDGpuWaitFenceIn>(),
                    (&mut out as *mut AMDGpuWaitFenceOut).cast(),
                    &mut out_size,
                )
            };
            if kr != 0 { return Err(kr); }
            if out_size != std::mem::size_of::<AMDGpuWaitFenceOut>() {
                return Err(-536_870_206);
            }
            Ok(out)
        }
    }
}

#[cfg(target_os = "macos")]
pub use iokit::{GpuSession, MappedBo};

pub fn query_gpu_info() -> Result<AMDGpuInfoOut, i32> {
    #[cfg(target_os = "macos")]
    { GpuSession::open()?.get_gpu_info() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

pub fn query_ip_blocks() -> Result<AMDGpuIpDiscoverySummary, i32> {
    #[cfg(target_os = "macos")]
    { GpuSession::open()?.get_ip_blocks() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

pub fn query_fw_status() -> Result<AMDGpuFwStatusOut, i32> {
    #[cfg(target_os = "macos")]
    { GpuSession::open()?.get_fw_status() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

pub fn query_mem_stats() -> Result<AMDGpuMemStatsOut, i32> {
    #[cfg(target_os = "macos")]
    { GpuSession::open()?.get_mem_stats() }
    #[cfg(not(target_os = "macos"))]
    { Err(-1) }
}

pub fn query_ring_stats() -> Result<AMDGpuRingStatsOut, i32> {
    #[cfg(target_os = "macos")]
    { GpuSession::open()?.get_ring_stats() }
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

    #[test]
    fn bo_allocator_structs_match_cpp_abi() {
        assert_eq!(size_of::<AMDGpuAllocBoIn>(), 16);
        assert_eq!(align_of::<AMDGpuAllocBoIn>(), 8);
        assert_eq!(offset_of!(AMDGpuAllocBoIn, domain), 8);
        assert_eq!(offset_of!(AMDGpuAllocBoIn, flags), 12);

        assert_eq!(size_of::<AMDGpuAllocBoOut>(), 40);
        assert_eq!(align_of::<AMDGpuAllocBoOut>(), 8);
        assert_eq!(offset_of!(AMDGpuAllocBoOut, aligned_size), 8);
        assert_eq!(offset_of!(AMDGpuAllocBoOut, gpu_addr), 16);
        assert_eq!(offset_of!(AMDGpuAllocBoOut, first_phys_addr), 24);
        assert_eq!(offset_of!(AMDGpuAllocBoOut, page_count), 32);
        assert_eq!(offset_of!(AMDGpuAllocBoOut, bo_flags), 36);

        assert_eq!(size_of::<AMDGpuFreeBoIn>(), 8);

        assert_eq!(size_of::<AMDGpuMemStatsOut>(), 72);
        assert_eq!(align_of::<AMDGpuMemStatsOut>(), 8);
        assert_eq!(offset_of!(AMDGpuMemStatsOut, vram_arena_start), 8);
        assert_eq!(offset_of!(AMDGpuMemStatsOut, gart_aperture_base), 32);
        assert_eq!(offset_of!(AMDGpuMemStatsOut, gart_table_phys_addr), 56);
        assert_eq!(offset_of!(AMDGpuMemStatsOut, gart_pte_count), 64);
        assert_eq!(offset_of!(AMDGpuMemStatsOut, active_gart_ptes), 68);
    }

    #[test]
    fn pm4_ring_and_fence_structs_match_cpp_abi() {
        assert_eq!(size_of::<AMDGpuSubmitCsIn>(), 24);
        assert_eq!(align_of::<AMDGpuSubmitCsIn>(), 4);
        assert_eq!(offset_of!(AMDGpuSubmitCsIn, ib_bo_handle), 4);
        assert_eq!(offset_of!(AMDGpuSubmitCsIn, ib_byte_offset), 8);
        assert_eq!(offset_of!(AMDGpuSubmitCsIn, ib_dword_count), 12);
        assert_eq!(offset_of!(AMDGpuSubmitCsIn, flags), 16);

        assert_eq!(size_of::<AMDGpuSubmitCsOut>(), 32);
        assert_eq!(align_of::<AMDGpuSubmitCsOut>(), 8);
        assert_eq!(offset_of!(AMDGpuSubmitCsOut, ring_wptr_before), 8);
        assert_eq!(offset_of!(AMDGpuSubmitCsOut, ring_wptr_after), 16);
        assert_eq!(offset_of!(AMDGpuSubmitCsOut, dwords_emitted), 24);
        assert_eq!(offset_of!(AMDGpuSubmitCsOut, submit_flags), 28);

        assert_eq!(size_of::<AMDGpuWaitFenceIn>(), 16);
        assert_eq!(align_of::<AMDGpuWaitFenceIn>(), 8);
        assert_eq!(offset_of!(AMDGpuWaitFenceIn, ring_id), 8);
        assert_eq!(offset_of!(AMDGpuWaitFenceIn, timeout_ms), 12);

        assert_eq!(size_of::<AMDGpuWaitFenceOut>(), 24);
        assert_eq!(align_of::<AMDGpuWaitFenceOut>(), 8);
        assert_eq!(offset_of!(AMDGpuWaitFenceOut, signaled), 8);
        assert_eq!(offset_of!(AMDGpuWaitFenceOut, elapsed_us), 12);
        assert_eq!(offset_of!(AMDGpuWaitFenceOut, status_flags), 16);

        assert_eq!(size_of::<AMDGpuRingStatsOut>(), 80);
        assert_eq!(align_of::<AMDGpuRingStatsOut>(), 8);
        assert_eq!(offset_of!(AMDGpuRingStatsOut, doorbell_dword_offset), 12);
        assert_eq!(offset_of!(AMDGpuRingStatsOut, ring_gpu_addr), 16);
        assert_eq!(offset_of!(AMDGpuRingStatsOut, wb_gpu_addr), 32);
        assert_eq!(offset_of!(AMDGpuRingStatsOut, wptr_dwords), 48);
        assert_eq!(offset_of!(AMDGpuRingStatsOut, last_submitted_fence), 64);
        assert_eq!(offset_of!(AMDGpuRingStatsOut, last_completed_fence), 72);
    }
}