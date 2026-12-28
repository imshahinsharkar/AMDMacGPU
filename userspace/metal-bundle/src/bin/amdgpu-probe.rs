// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use amdmacgpu_metal_bridge::{
    hw_id_name, query_fw_status, query_gpu_info, query_ip_blocks, query_mem_stats,
    query_ring_stats, AMDGpuFwStatusOut, AMDGpuInfoOut, AMDGpuIpBlockOut,
    AMDGpuIpDiscoverySummary, AMDGpuMemStatsOut, AMDGpuRingStatsOut, IP_DISCOVERY_SIGNATURE,
    PM4_NOP_PACKET,
};
#[cfg(target_os = "macos")]
use amdmacgpu_metal_bridge::{
    GpuSession, BO_DOMAIN_GART, BO_DOMAIN_VRAM, BO_FLAG_CPU_ACCESS, BO_FLAG_MAPPABLE,
    BO_FLAG_ZERO_INIT, CS_FLAG_USE_RELEASE_MEM, CS_OUT_FLAG_DOORBELL_RUNG,
    CS_OUT_FLAG_DRY_RUN_COMPLETED, CS_OUT_FLAG_USED_RELEASE_MEM, RING_ID_GFX0,
};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::ExitCode;

#[derive(Debug, Serialize, Deserialize)]
struct ProbeSnapshot {
    gpu_info: AMDGpuInfoOut,
    #[serde(default)]
    ip_discovery: Option<AMDGpuIpDiscoverySummary>,
    #[serde(default)]
    fw_status: Option<AMDGpuFwStatusOut>,
    #[serde(default)]
    mem_stats: Option<AMDGpuMemStatsOut>,
    #[serde(default)]
    ring_stats: Option<AMDGpuRingStatsOut>,
}

#[derive(Debug, Deserialize)]
struct LinuxCaptureReport {
    #[serde(default)]
    gpus: Vec<LinuxGpuEntry>,
    #[serde(default)]
    amdgpu_dmesg: Vec<String>,
}

#[derive(Debug, Deserialize)]
struct LinuxGpuEntry {
    card: Option<String>,
    device: Option<String>,
    revision: Option<String>,
    resource: Option<String>,
    mem_info_vram_total: Option<String>,
    #[serde(default)]
    ip_blocks: Vec<LinuxIpBlockRaw>,
}

#[derive(Debug, Deserialize)]
struct LinuxIpBlockRaw {
    path: Option<String>,
    hw_id: Option<String>,
    major: Option<String>,
    minor: Option<String>,
    revision: Option<String>,
    base_addr: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct ParsedLinuxIp {
    die_id: u16,
    hw_id: u16,
    instance: u8,
    major: u8,
    minor: u8,
    revision: u8,
    base0: Option<u64>,
}

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
struct BarRange {
    phys: u64,
    size: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum DiffStatus {
    Pass,
    Warn,
    Fail,
    Skip,
}

impl DiffStatus {
    fn tag(self) -> &'static str {
        match self {
            DiffStatus::Pass => "PASS",
            DiffStatus::Warn => "WARN",
            DiffStatus::Fail => "FAIL",
            DiffStatus::Skip => "SKIP",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct DiffRow {
    field: String,
    macos_val: String,
    linux_val: String,
    status: DiffStatus,
    note: String,
}

struct CliArgs {
    diff_path: Option<PathBuf>,
    from_json: Option<PathBuf>,
    gpu_index: Option<usize>,
    as_json: bool,
    bo_test: bool,
    cs_test: bool,
    show_help: bool,
}

fn parse_args<I: IntoIterator<Item = String>>(iter: I) -> Result<CliArgs, String> {
    let mut args = CliArgs {
        diff_path: None,
        from_json: None,
        gpu_index: None,
        as_json: false,
        bo_test: false,
        cs_test: false,
        show_help: false,
    };

    let mut it = iter.into_iter().skip(1);
    while let Some(arg) = it.next() {
        match arg.as_str() {
            "-h" | "--help" => args.show_help = true,
            "--json" => args.as_json = true,
            "--bo-test" => args.bo_test = true,
            "--cs-test" => args.cs_test = true,
            "--diff" => {
                let path = it.next().ok_or("--diff requires a path to amdgpu_linux_capture.json")?;
                args.diff_path = Some(PathBuf::from(path));
            }
            "--from-json" => {
                let path = it.next().ok_or("--from-json requires a path to a saved macOS JSON snapshot")?;
                args.from_json = Some(PathBuf::from(path));
            }
            "--gpu-index" => {
                let raw = it.next().ok_or("--gpu-index requires an integer index")?;
                let idx = raw.parse::<usize>().map_err(|_| format!("Invalid --gpu-index: {raw}"))?;
                args.gpu_index = Some(idx);
            }
            other => return Err(format!("Unknown argument: {other}")),
        }
    }
    Ok(args)
}

fn print_usage() {
    println!(
        "\
amdgpu-probe - Query AMDGPUBringupUserClient, diff vs Linux capture, and smoke-test M2/M3

USAGE:
    amdgpu-probe [OPTIONS]

OPTIONS:
    --diff <FILE>       Diff live telemetry & IP blocks against amdgpu_linux_capture.json
    --gpu-index <N>     Select GPU index in Linux capture (default: auto-match PCI ID)
    --bo-test           Run live Stage 4 GART/VRAM BO alloc, map, read/write, and free smoke test
    --cs-test           Run live Stage 5 PM4 ring IB submission & fence wait smoke test
    --json              Output live macOS snapshot as JSON
    --from-json <FILE>  Load macOS telemetry from a saved JSON snapshot (offline diffing)
    -h, --help          Show this help message"
    );
}

fn encode_nop_ib_bytes(dword_count: usize) -> Vec<u8> {
    let mut out = Vec::with_capacity(dword_count * 4);
    for _ in 0..dword_count {
        out.extend_from_slice(&PM4_NOP_PACKET.to_le_bytes());
    }
    out
}

fn parse_hex_u64(raw: &str) -> Option<u64> {
    let trimmed = raw.trim();
    let stripped = trimmed
        .strip_prefix("0x")
        .or_else(|| trimmed.strip_prefix("0X"))
        .unwrap_or(trimmed);
    u64::from_str_radix(stripped, 16).ok()
}

fn parse_num_u64(raw: &str) -> Option<u64> {
    let t = raw.trim();
    if t.starts_with("0x") || t.starts_with("0X") {
        parse_hex_u64(t)
    } else {
        t.parse::<u64>().ok()
    }
}

fn parse_linux_bars(resource: &str) -> [BarRange; 6] {
    let mut bars = [BarRange::default(); 6];
    for (idx, line) in resource.lines().take(6).enumerate() {
        let mut parts = line.split_whitespace();
        let (Some(s), Some(e), Some(f)) = (parts.next(), parts.next(), parts.next()) else {
            continue;
        };
        let (Some(start), Some(end), Some(flags)) =
            (parse_hex_u64(s), parse_hex_u64(e), parse_hex_u64(f))
        else {
            continue;
        };
        if flags == 0 || (start == 0 && end == 0) || end < start {
            continue;
        }
        bars[idx] = BarRange { phys: start, size: (end - start).saturating_add(1) };
    }
    bars
}

fn parse_linux_ip_block(raw: &LinuxIpBlockRaw) -> Option<ParsedLinuxIp> {
    let hw_id = raw.hw_id.as_deref().and_then(parse_num_u64)? as u16;
    let major = raw.major.as_deref().and_then(parse_num_u64)? as u8;
    let minor = raw.minor.as_deref().and_then(parse_num_u64)? as u8;
    let revision = raw.revision.as_deref().and_then(parse_num_u64)? as u8;

    let mut die_id: u16 = 0;
    let mut instance: u8 = 0;
    if let Some(p) = raw.path.as_deref() {
        let parts: Vec<&str> = p.split('/').collect();
        if let Some(first) = parts.first().and_then(|s| s.parse::<u16>().ok()) {
            die_id = first;
        }
        if let Some(last) = parts.last().and_then(|s| s.parse::<u8>().ok()) {
            instance = last;
        }
    }

    let base0 = raw
        .base_addr
        .as_deref()
        .and_then(|s| s.lines().next())
        .and_then(parse_num_u64);

    Some(ParsedLinuxIp { die_id, hw_id, instance, major, minor, revision, base0 })
}

fn format_bytes(bytes: u64) -> String {
    if bytes == 0 {
        return "0".to_string();
    }
    const GIB: u64 = 1024 * 1024 * 1024;
    const MIB: u64 = 1024 * 1024;
    const KIB: u64 = 1024;
    if bytes % GIB == 0 {
        format!("0x{bytes:x} ({} GiB)", bytes / GIB)
    } else if bytes % MIB == 0 {
        format!("0x{bytes:x} ({} MiB)", bytes / MIB)
    } else if bytes % KIB == 0 {
        format!("0x{bytes:x} ({} KiB)", bytes / KIB)
    } else {
        format!("0x{bytes:x} ({bytes} B)")
    }
}

fn print_telemetry(info: &AMDGpuInfoOut, ip: Option<&AMDGpuIpDiscoverySummary>) {
    println!("=== AMDGPUBringup Live Telemetry ===");
    println!("PCI ID           : 0x{:04x}:0x{:04x} (rev 0x{:02x})", info.vendor_id, info.device_id, info.revision_id);
    println!("Family           : {} (code={}, apu={})", info.family_name(), info.family, info.is_apu != 0);
    println!("Active Stage     : {}", info.active_stage);
    println!("VRAM Size        : {} MB", info.vram_size_mb);
    println!("BAR0 (VRAM)      : phys=0x{:016x}  size={}", info.bar0_phys, format_bytes(info.bar0_size));
    println!("BAR2 (Doorbell)  : phys=0x{:016x}  size={}", info.bar2_phys, format_bytes(info.bar2_size));
    println!("BAR5 (MMIO)      : phys=0x{:016x}  size={}", info.bar5_phys, format_bytes(info.bar5_size));
    println!(
        "IP Discovery     : 0x{:08x} ({})",
        info.ip_discovery_magic,
        if info.ip_discovery_magic == IP_DISCOVERY_SIGNATURE {
            "MATCHED"
        } else if info.active_stage < 2 {
            "not probed (requires amdgpu_stage=2)"
        } else {
            "MISMATCH / NOT READ"
        }
    );

    if let Some(summary) = ip {
        if !summary.blocks.is_empty() {
            println!(
                "\n=== IP Discovery Table (v{}, dies={}, blocks={}, method={}, csum_ok={}/{}) ===",
                summary.table_version,
                summary.num_dies,
                summary.blocks.len(),
                summary.read_method_name(),
                summary.binary_checksum_ok,
                summary.table_checksum_ok
            );
            println!(
                "{:<4} | {:<5} | {:<10} | {:<4} | {:<10} | {:<5} | Base0",
                "Die", "HWID", "Name", "Inst", "Version", "Bases"
            );
            println!("{}", "-".repeat(70));
            for b in &summary.blocks {
                println!(
                    "{:<4} | {:<5} | {:<10} | {:<4} | {:<10} | {:<5} | 0x{:08x}",
                    b.die_id,
                    b.hw_id,
                    hw_id_name(b.hw_id),
                    b.instance_number,
                    format!("{}.{}.{}", b.major, b.minor, b.revision),
                    b.num_base_address,
                    b.base_addresses[0]
                );
            }
        }
    }
}

fn print_fw_status(fw: Option<&AMDGpuFwStatusOut>, active_stage: u16) {
    println!("\n=== PSP (MP0) & SMU (MP1) Firmware Status ===");
    let Some(fw) = fw.filter(|f| f.probed()) else {
        if active_stage < 3 {
            println!("Not probed (boot with amdgpu_stage=3 to enable read-only SMN/PSP/SMU probe)");
        } else {
            println!("Unavailable (kSelectorGetFwStatus not supported by loaded kext)");
        }
        return;
    };

    println!(
        "Resolved IPs     : NBIF v{}.{} (PCIE_INDEX2=0x{:04x}, DATA2=0x{:04x}) | MP0 v{}.{} (base=0x{:x}) | MP1 v{}.{} (base=0x{:x})",
        fw.nbif_major, fw.nbif_minor, fw.pcie_index2_reg, fw.pcie_data2_reg,
        fw.mp0_major, fw.mp0_minor, fw.mp0_base_dword,
        fw.mp1_major, fw.mp1_minor, fw.mp1_base_dword
    );
    println!(
        "PSP (MP0)        : BootloaderReady={} | SosAlive={} | C2P33=0x{:08x} C2P35=0x{:08x} C2P81=0x{:08x}",
        fw.psp_bootloader_ready(),
        fw.psp_sos_alive(),
        fw.mp0_c2p_msg_33,
        fw.mp0_c2p_msg_35,
        fw.mp0_c2p_msg_81
    );

    let smn_mode = if fw.smn_attempted() {
        format!(
            "FW_FLAGS(0x{:08x})=0x{:08x} [intr_en={}] | PUB_CTRL(0x{:08x})=0x{:08x} [reset={}]",
            fw.smn_mp1_fw_flags_addr,
            fw.smn_mp1_fw_flags,
            fw.smu_interrupts_enabled(),
            fw.smn_mp1_pub_ctrl_addr,
            fw.smn_mp1_pub_ctrl,
            fw.smu_in_reset()
        )
    } else if fw.smn_skipped_apu() {
        "skipped on APU (pass amdgpu_allow_apu_smn=1 to opt in)".to_string()
    } else {
        "not attempted".to_string()
    };

    println!(
        "SMU (MP1)        : RespReady={} (C2P90=0x{:08x}, C2P82=0x{:08x})",
        fw.smu_response_ready(),
        fw.mp1_c2p_msg_90,
        fw.mp1_c2p_msg_82
    );
    println!("SMU SMN          : {smn_mode}");
}

fn print_mem_stats(stats: Option<&AMDGpuMemStatsOut>, active_stage: u16) {
    println!("\n=== Milestone 2 VRAM & GART BO Allocator ===");
    let Some(s) = stats.filter(|m| m.allocator_ready != 0) else {
        if active_stage < 4 {
            println!("Not initialized (boot with amdgpu_stage=4 to enable VRAM/GART BO allocator)");
        } else {
            println!("Unavailable (check Stage4Error in ioreg)");
        }
        return;
    };

    println!("Active BOs       : {}", s.active_bo_count);
    println!(
        "VRAM Safe Arena  : start=0x{:016x}  size={}  used={}",
        s.vram_arena_start,
        format_bytes(s.vram_arena_size),
        format_bytes(s.vram_used_bytes)
    );
    println!(
        "GART Aperture    : base=0x{:016x}   size={}  used={}",
        s.gart_aperture_base,
        format_bytes(s.gart_aperture_size),
        format_bytes(s.gart_used_bytes)
    );
    println!(
        "GART Shadow PT   : phys=0x{:016x}   ptes={}/{}",
        s.gart_table_phys_addr, s.active_gart_ptes, s.gart_pte_count
    );
}

fn print_ring_stats(stats: Option<&AMDGpuRingStatsOut>, active_stage: u16) {
    println!("\n=== Milestone 3 PM4 Command Ring & Fence Engine ===");
    let Some(r) = stats.filter(|s| s.ring_ready != 0) else {
        if active_stage < 5 {
            println!("Not initialized (boot with amdgpu_stage=5 to enable GFX0 PM4 ring & fence tracker)");
        } else {
            println!("Unavailable (check Stage5Error in ioreg)");
        }
        return;
    };

    println!(
        "GFX0 Ring Mode   : {} (size={} dwords, doorbell_dw_off=0x{:04x})",
        r.mode_name(),
        r.ring_size_dwords,
        r.doorbell_dword_offset
    );
    println!(
        "Ring Buffer      : gpu=0x{:016x}  phys=0x{:016x}",
        r.ring_gpu_addr, r.ring_phys_addr
    );
    println!(
        "WB / Fence Page  : gpu=0x{:016x}  phys=0x{:016x}",
        r.wb_gpu_addr, r.wb_phys_addr
    );
    println!(
        "Pointers & Fence : wptr={}  rptr={}  submitted={}  completed={}",
        r.wptr_dwords, r.rptr_dwords, r.last_submitted_fence, r.last_completed_fence
    );
}

#[cfg(target_os = "macos")]
fn run_bo_smoke_test() -> Result<(), String> {
    println!("\n=== Running Milestone 2 BO Allocator Smoke Test ===");
    let session = GpuSession::open()
        .map_err(|kr| format!("failed to open AMDGPUBringupUserClient (0x{:08x})", kr as u32))?;

    let before = session
        .get_mem_stats()
        .map_err(|kr| format!("kSelectorGetMemStats failed (0x{:08x})", kr as u32))?;
    if before.allocator_ready == 0 {
        return Err("allocator not ready (boot with amdgpu_stage=4)".to_string());
    }

    const TEST_SIZE: u64 = 64 * 1024;
    let gart_bo = session
        .alloc_bo(TEST_SIZE, BO_DOMAIN_GART, BO_FLAG_CPU_ACCESS | BO_FLAG_ZERO_INIT)
        .map_err(|kr| format!("GART alloc_bo failed (0x{:08x})", kr as u32))?;
    println!(
        "[GART] Allocated handle={} size={} gpu_addr=0x{:016x} first_phys=0x{:016x} pages={}",
        gart_bo.handle,
        format_bytes(gart_bo.aligned_size),
        gart_bo.gpu_addr,
        gart_bo.first_phys_addr,
        gart_bo.page_count
    );

    if (gart_bo.bo_flags & BO_FLAG_MAPPABLE) == 0 {
        let _ = session.free_bo(gart_bo.handle);
        return Err("GART BO did not report BO_FLAG_MAPPABLE".to_string());
    }

    {
        let mut mapped = session
            .map_bo(gart_bo.handle)
            .map_err(|kr| format!("IOConnectMapMemory64 failed for GART BO (0x{:08x})", kr as u32))?;
        if mapped.len() < TEST_SIZE as usize {
            return Err(format!("mapped GART BO size {} < {}", mapped.len(), TEST_SIZE));
        }
        if mapped.as_slice().iter().any(|&b| b != 0) {
            return Err("GART BO zero-init verification failed".to_string());
        }
        let buf = mapped.as_mut_slice();
        for (idx, chunk) in buf.chunks_exact_mut(4).enumerate() {
            let val = 0xA55A_0000u32 ^ (idx as u32);
            chunk.copy_from_slice(&val.to_le_bytes());
        }
        for (idx, chunk) in mapped.as_slice().chunks_exact(4).enumerate() {
            let expected = (0xA55A_0000u32 ^ (idx as u32)).to_le_bytes();
            if chunk != expected {
                return Err(format!("GART BO readback mismatch at dword {idx}"));
            }
        }
        println!("[GART] Mapped & verified 64 KiB read/write pattern across {} pages: PASS", gart_bo.page_count);
    }

    let mid = session
        .get_mem_stats()
        .map_err(|kr| format!("mid get_mem_stats failed (0x{:08x})", kr as u32))?;
    if mid.active_gart_ptes < before.active_gart_ptes + gart_bo.page_count {
        let _ = session.free_bo(gart_bo.handle);
        return Err(format!(
            "expected at least {} active GART PTEs, got {}",
            before.active_gart_ptes + gart_bo.page_count,
            mid.active_gart_ptes
        ));
    }

    session
        .free_bo(gart_bo.handle)
        .map_err(|kr| format!("GART free_bo failed (0x{:08x})", kr as u32))?;

    if before.vram_arena_size >= TEST_SIZE {
        let vram_bo = session
            .alloc_bo(TEST_SIZE, BO_DOMAIN_VRAM, BO_FLAG_CPU_ACCESS)
            .map_err(|kr| format!("VRAM alloc_bo failed (0x{:08x})", kr as u32))?;
        println!(
            "[VRAM] Allocated handle={} size={} vram_off=0x{:016x} bar0_phys=0x{:016x} mappable={}",
            vram_bo.handle,
            format_bytes(vram_bo.aligned_size),
            vram_bo.gpu_addr,
            vram_bo.first_phys_addr,
            (vram_bo.bo_flags & BO_FLAG_MAPPABLE) != 0
        );

        let arena_end = before.vram_arena_start + before.vram_arena_size;
        if vram_bo.gpu_addr < before.vram_arena_start || vram_bo.gpu_addr + vram_bo.aligned_size > arena_end {
            let _ = session.free_bo(vram_bo.handle);
            return Err("VRAM BO address fell outside safe VRAM arena".to_string());
        }

        session
            .free_bo(vram_bo.handle)
            .map_err(|kr| format!("VRAM free_bo failed (0x{:08x})", kr as u32))?;
        println!("[VRAM] Safe-arena allocation & release verified: PASS");
    } else {
        println!("[VRAM] Skipping VRAM BO test (safe VRAM arena size = 0)");
    }

    let after = session
        .get_mem_stats()
        .map_err(|kr| format!("after get_mem_stats failed (0x{:08x})", kr as u32))?;
    if after.active_bo_count != before.active_bo_count
        || after.gart_used_bytes != before.gart_used_bytes
        || after.vram_used_bytes != before.vram_used_bytes
        || after.active_gart_ptes != before.active_gart_ptes
    {
        return Err("memory stats did not return to baseline after freeing test BOs".to_string());
    }

    println!("[PASS] Milestone 2 BO allocator smoke test completed with zero leaks.");
    Ok(())
}

#[cfg(not(target_os = "macos"))]
fn run_bo_smoke_test() -> Result<(), String> {
    Err("--bo-test is only supported on macOS with AMDGPUBringup.kext loaded".to_string())
}

#[cfg(target_os = "macos")]
fn run_cs_smoke_test() -> Result<(), String> {
    println!("\n=== Running Milestone 3 PM4 Ring & Fence Smoke Test ===");
    let session = GpuSession::open()
        .map_err(|kr| format!("failed to open AMDGPUBringupUserClient (0x{:08x})", kr as u32))?;

    let before_ring = session
        .get_ring_stats()
        .map_err(|kr| format!("kSelectorGetRingStats failed (0x{:08x})", kr as u32))?;
    if before_ring.ring_ready == 0 {
        return Err("PM4 ring not ready (boot with amdgpu_stage=5)".to_string());
    }
    let before_mem = session
        .get_mem_stats()
        .map_err(|kr| format!("kSelectorGetMemStats failed (0x{:08x})", kr as u32))?;

    println!(
        "[RING] Ready in {} mode (ring_gpu=0x{:016x}, wb_gpu=0x{:016x}, wptr={})",
        before_ring.mode_name(),
        before_ring.ring_gpu_addr,
        before_ring.wb_gpu_addr,
        before_ring.wptr_dwords
    );

    // 1. Submit NOP-only fence packet (PACKET3_WRITE_DATA)
    let nop_sub = session
        .submit_cs(RING_ID_GFX0, 0, 0, 0, 0)
        .map_err(|kr| format!("NOP submit_cs failed (0x{:08x})", kr as u32))?;
    let nop_wait = session
        .wait_fence(RING_ID_GFX0, nop_sub.fence_seq, 500)
        .map_err(|kr| format!("NOP wait_fence failed (0x{:08x})", kr as u32))?;

    println!(
        "[CS-1] NOP + WRITE_DATA fence={} wptr={}->{} (+{} dw) signaled={} dry_run={} doorbell={}",
        nop_sub.fence_seq,
        nop_sub.ring_wptr_before,
        nop_sub.ring_wptr_after,
        nop_sub.dwords_emitted,
        nop_wait.signaled,
        (nop_sub.submit_flags & CS_OUT_FLAG_DRY_RUN_COMPLETED) != 0,
        (nop_sub.submit_flags & CS_OUT_FLAG_DOORBELL_RUNG) != 0
    );
    if nop_wait.signaled == 0 || nop_wait.completed_seq < nop_sub.fence_seq {
        return Err(format!(
            "NOP fence {} did not signal (completed={})",
            nop_sub.fence_seq, nop_wait.completed_seq
        ));
    }

    // 2. Allocate 4 KiB GART IB BO, write 4 PM4 NOP dwords, submit via PACKET3_INDIRECT_BUFFER + RELEASE_MEM
    let ib_bo = session
        .alloc_bo(4096, BO_DOMAIN_GART, BO_FLAG_CPU_ACCESS | BO_FLAG_ZERO_INIT)
        .map_err(|kr| format!("IB BO alloc_bo failed (0x{:08x})", kr as u32))?;

    {
        let mut mapped = session
            .map_bo(ib_bo.handle)
            .map_err(|kr| format!("IB BO map_bo failed (0x{:08x})", kr as u32))?;
        let ib_bytes = encode_nop_ib_bytes(4);
        mapped.as_mut_slice()[..ib_bytes.len()].copy_from_slice(&ib_bytes);
    }

    let ib_sub = session
        .submit_cs(RING_ID_GFX0, ib_bo.handle, 0, 4, CS_FLAG_USE_RELEASE_MEM)
        .map_err(|kr| {
            let _ = session.free_bo(ib_bo.handle);
            format!("IB submit_cs failed (0x{:08x})", kr as u32)
        })?;
    let ib_wait = session
        .wait_fence(RING_ID_GFX0, ib_sub.fence_seq, 500)
        .map_err(|kr| {
            let _ = session.free_bo(ib_bo.handle);
            format!("IB wait_fence failed (0x{:08x})", kr as u32)
        })?;

    session
        .free_bo(ib_bo.handle)
        .map_err(|kr| format!("IB free_bo failed (0x{:08x})", kr as u32))?;

    println!(
        "[CS-2] IB(handle={}, 4 dw) + RELEASE_MEM fence={} wptr={}->{} (+{} dw) signaled={} release_mem={}",
        ib_bo.handle,
        ib_sub.fence_seq,
        ib_sub.ring_wptr_before,
        ib_sub.ring_wptr_after,
        ib_sub.dwords_emitted,
        ib_wait.signaled,
        (ib_sub.submit_flags & CS_OUT_FLAG_USED_RELEASE_MEM) != 0
    );

    if ib_wait.signaled == 0 || ib_wait.completed_seq < ib_sub.fence_seq {
        return Err(format!(
            "IB fence {} did not signal (completed={})",
            ib_sub.fence_seq, ib_wait.completed_seq
        ));
    }
    if (ib_sub.ring_wptr_after % 8) != 0 {
        return Err(format!(
            "ring wptr {} is not 8-dword aligned",
            ib_sub.ring_wptr_after
        ));
    }

    let after_mem = session
        .get_mem_stats()
        .map_err(|kr| format!("after get_mem_stats failed (0x{:08x})", kr as u32))?;
    if after_mem.active_bo_count != before_mem.active_bo_count {
        return Err("IB BO leaked after --cs-test".to_string());
    }

    println!("[PASS] Milestone 3 PM4 ring & fence smoke test completed cleanly.");
    Ok(())
}

#[cfg(not(target_os = "macos"))]
fn run_cs_smoke_test() -> Result<(), String> {
    Err("--cs-test is only supported on macOS with AMDGPUBringup.kext loaded".to_string())
}

fn print_linux_dmesg_fw_reference(lines: &[String]) {
    let relevant: Vec<&str> = lines
        .iter()
        .map(String::as_str)
        .filter(|l| l.contains("PSP") || l.contains("SMU") || l.contains("firmware"))
        .take(6)
        .collect();

    if !relevant.is_empty() {
        println!("\n=== Linux dmesg PSP/SMU Reference ===");
        for line in relevant {
            println!("  {line}");
        }
    }
}

fn select_linux_gpu<'a>(
    report: &'a LinuxCaptureReport,
    macos: &AMDGpuInfoOut,
    explicit_idx: Option<usize>,
) -> Result<&'a LinuxGpuEntry, String> {
    if report.gpus.is_empty() {
        return Err("Linux capture contains no AMD GPUs in 'gpus' array.".to_string());
    }
    if let Some(idx) = explicit_idx {
        return report
            .gpus
            .get(idx)
            .ok_or_else(|| format!("--gpu-index {idx} out of range (capture has {} GPU(s))", report.gpus.len()));
    }
    if let Some(matched) = report.gpus.iter().find(|g| {
        g.device
            .as_deref()
            .and_then(parse_hex_u64)
            .map(|id| id == u64::from(macos.device_id))
            .unwrap_or(false)
    }) {
        return Ok(matched);
    }
    Ok(&report.gpus[0])
}

fn diff_bar(
    size_label: &str,
    phys_label: &str,
    mac_phys: u64,
    mac_size: u64,
    lin: BarRange,
    rows: &mut Vec<DiffRow>,
) {
    let size_ok = mac_size == lin.size;
    rows.push(DiffRow {
        field: size_label.to_string(),
        macos_val: format_bytes(mac_size),
        linux_val: format_bytes(lin.size),
        status: if size_ok { DiffStatus::Pass } else { DiffStatus::Fail },
        note: if size_ok { "" } else { "BAR aperture size mismatch" }.to_string(),
    });

    let phys_status = if mac_phys == lin.phys { DiffStatus::Pass } else { DiffStatus::Warn };
    rows.push(DiffRow {
        field: phys_label.to_string(),
        macos_val: format!("0x{mac_phys:016x}"),
        linux_val: format!("0x{:016x}", lin.phys),
        status: phys_status,
        note: if phys_status == DiffStatus::Warn {
            "OS PCI reassignment (informational)"
        } else {
            ""
        }
        .to_string(),
    });
}

fn diff_ip_blocks(
    mac_blocks: &[AMDGpuIpBlockOut],
    linux_raw: &[LinuxIpBlockRaw],
    rows: &mut Vec<DiffRow>,
) {
    let mut mac_map: BTreeMap<(u16, u16, u8), &AMDGpuIpBlockOut> = BTreeMap::new();
    for b in mac_blocks {
        mac_map.insert((b.die_id, b.hw_id, b.instance_number), b);
    }

    let mut lin_map: BTreeMap<(u16, u16, u8), ParsedLinuxIp> = BTreeMap::new();
    for raw in linux_raw {
        if let Some(p) = parse_linux_ip_block(raw) {
            lin_map.insert((p.die_id, p.hw_id, p.instance), p);
        }
    }

    for (&key, lin) in &lin_map {
        let (die_id, hw_id, inst) = key;
        let label = format!("IP {}[d{}:i{}]", hw_id_name(hw_id), die_id, inst);
        let lin_ver = format!(
            "v{}.{}.{} b0={}",
            lin.major,
            lin.minor,
            lin.revision,
            lin.base0.map(|v| format!("0x{v:x}")).unwrap_or_else(|| "n/a".into())
        );

        match mac_map.get(&key) {
            Some(mac) => {
                let mac_ver = format!(
                    "v{}.{}.{} b0=0x{:x}",
                    mac.major, mac.minor, mac.revision, mac.base_addresses[0]
                );
                let ver_ok = mac.major == lin.major && mac.minor == lin.minor && mac.revision == lin.revision;
                let base_ok = lin.base0.map(|b0| b0 == mac.base_addresses[0]).unwrap_or(true);
                rows.push(DiffRow {
                    field: label,
                    macos_val: mac_ver,
                    linux_val: lin_ver,
                    status: if ver_ok && base_ok { DiffStatus::Pass } else { DiffStatus::Fail },
                    note: if !ver_ok {
                        "IP version mismatch"
                    } else if !base_ok {
                        "base_addr[0] mismatch"
                    } else {
                        ""
                    }
                    .to_string(),
                });
            }
            None => rows.push(DiffRow {
                field: label,
                macos_val: "<missing>".to_string(),
                linux_val: lin_ver,
                status: DiffStatus::Fail,
                note: "Present on Linux but missing in macOS parse".to_string(),
            }),
        }
    }
}

fn diff_telemetry(
    macos: &AMDGpuInfoOut,
    ip: Option<&AMDGpuIpDiscoverySummary>,
    linux: &LinuxGpuEntry,
) -> Vec<DiffRow> {
    let mut rows = Vec::new();

    if let Some(ld) = linux.device.as_deref().and_then(parse_hex_u64) {
        let ok = ld == u64::from(macos.device_id);
        rows.push(DiffRow {
            field: "PCI Device ID".into(),
            macos_val: format!("0x{:04x}", macos.device_id),
            linux_val: format!("0x{ld:04x}"),
            status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
            note: if ok { "" } else { "Different GPU or wrong --gpu-index" }.into(),
        });
    }

    if let Some(lr) = linux.revision.as_deref().and_then(parse_hex_u64) {
        let ok = lr == u64::from(macos.revision_id);
        rows.push(DiffRow {
            field: "PCI Revision ID".into(),
            macos_val: format!("0x{:02x}", macos.revision_id),
            linux_val: format!("0x{lr:02x}"),
            status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
            note: if ok { "" } else { "Revision mismatch" }.into(),
        });
    }

    if let Some(res) = linux.resource.as_deref() {
        let bars = parse_linux_bars(res);
        diff_bar("BAR0 Size", "BAR0 Phys", macos.bar0_phys, macos.bar0_size, bars[0], &mut rows);
        diff_bar("BAR2 Size", "BAR2 Phys", macos.bar2_phys, macos.bar2_size, bars[2], &mut rows);
        diff_bar("BAR5 Size", "BAR5 Phys", macos.bar5_phys, macos.bar5_size, bars[5], &mut rows);
    }

    let linux_vram_mb = linux
        .mem_info_vram_total
        .as_deref()
        .and_then(|s| s.trim().parse::<u64>().ok())
        .map(|bytes| (bytes / (1024 * 1024)) as u32);

    if macos.active_stage < 1 {
        rows.push(DiffRow {
            field: "VRAM Size (MB)".into(),
            macos_val: "not probed (Stage 0)".into(),
            linux_val: linux_vram_mb.map(|m| format!("{m} MB")).unwrap_or_else(|| "<missing>".into()),
            status: DiffStatus::Skip,
            note: "Boot with amdgpu_stage=1".into(),
        });
    } else if let Some(lmb) = linux_vram_mb {
        let ok = macos.vram_size_mb == lmb;
        rows.push(DiffRow {
            field: "VRAM Size (MB)".into(),
            macos_val: format!("{} MB", macos.vram_size_mb),
            linux_val: format!("{lmb} MB"),
            status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
            note: if ok { "" } else { "RCC_CONFIG_MEMSIZE mismatch" }.into(),
        });
    }

    if macos.active_stage < 2 {
        rows.push(DiffRow {
            field: "IP Discovery Magic".into(),
            macos_val: "not probed (< Stage 2)".into(),
            linux_val: format!("0x{IP_DISCOVERY_SIGNATURE:08x}"),
            status: DiffStatus::Skip,
            note: "Boot with amdgpu_stage=2".into(),
        });
    } else {
        let ok = macos.ip_discovery_magic == IP_DISCOVERY_SIGNATURE;
        rows.push(DiffRow {
            field: "IP Discovery Magic".into(),
            macos_val: format!("0x{:08x}", macos.ip_discovery_magic),
            linux_val: format!("0x{IP_DISCOVERY_SIGNATURE:08x}"),
            status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
            note: if ok { "" } else { "Check IPDiscoveryParseStatus in ioreg" }.into(),
        });

        if !linux.ip_blocks.is_empty() {
            if let Some(summary) = ip.filter(|s| !s.blocks.is_empty()) {
                diff_ip_blocks(&summary.blocks, &linux.ip_blocks, &mut rows);
            } else {
                rows.push(DiffRow {
                    field: "IP Discovery Blocks".into(),
                    macos_val: "0 blocks returned".into(),
                    linux_val: format!("{} block(s)", linux.ip_blocks.len()),
                    status: DiffStatus::Fail,
                    note: "kSelectorGetIpBlocks returned no parsed blocks".into(),
                });
            }
        }
    }

    rows
}

fn print_diff_table(rows: &[DiffRow], linux: &LinuxGpuEntry) -> bool {
    let card = linux.card.as_deref().unwrap_or("unknown");
    println!("\n=== Diff vs Linux Capture ({card}) ===");
    println!(
        "{:<22} | {:<26} | {:<26} | {:<4} | Note",
        "Field", "macOS (Kext)", "Linux (amdgpu)", "Stat"
    );
    println!("{}", "-".repeat(108));

    let (mut passes, mut warns, mut fails, mut skips) = (0, 0, 0, 0);
    for row in rows {
        match row.status {
            DiffStatus::Pass => passes += 1,
            DiffStatus::Warn => warns += 1,
            DiffStatus::Fail => fails += 1,
            DiffStatus::Skip => skips += 1,
        }
        println!(
            "{:<22} | {:<26} | {:<26} | {:<4} | {}",
            row.field, row.macos_val, row.linux_val, row.status.tag(), row.note
        );
    }

    println!("{}", "-".repeat(108));
    println!("Summary: {passes} PASS, {warns} WARN, {fails} FAIL, {skips} SKIP");
    fails == 0
}

fn load_snapshot(path: &PathBuf) -> Result<ProbeSnapshot, String> {
    let raw = fs::read_to_string(path).map_err(|e| format!("failed to read {}: {e}", path.display()))?;
    if let Ok(snap) = serde_json::from_str::<ProbeSnapshot>(&raw) {
        return Ok(snap);
    }
    let info = serde_json::from_str::<AMDGpuInfoOut>(&raw)
        .map_err(|e| format!("invalid macOS telemetry JSON {}: {e}", path.display()))?;
    Ok(ProbeSnapshot {
        gpu_info: info,
        ip_discovery: None,
        fw_status: None,
        mem_stats: None,
        ring_stats: None,
    })
}

fn main() -> ExitCode {
    let args = match parse_args(env::args()) {
        Ok(a) => a,
        Err(msg) => {
            eprintln!("error: {msg}\nRun `amdgpu-probe --help` for usage.");
            return ExitCode::from(2);
        }
    };

    if args.show_help {
        print_usage();
        return ExitCode::SUCCESS;
    }

    let snapshot = if let Some(ref json_path) = args.from_json {
        match load_snapshot(json_path) {
            Ok(s) => s,
            Err(e) => {
                eprintln!("error: {e}");
                return ExitCode::FAILURE;
            }
        }
    } else {
        let gpu_info = match query_gpu_info() {
            Ok(info) => info,
            Err(kr) => {
                eprintln!("error: failed to query AMDGPUBringupUserClient (kern_return=0x{:08x} / {kr}).", kr as u32);
                return ExitCode::FAILURE;
            }
        };
        let ip_discovery = query_ip_blocks().ok();
        let fw_status = query_fw_status().ok();
        let mem_stats = query_mem_stats().ok();
        let ring_stats = query_ring_stats().ok();
        ProbeSnapshot {
            gpu_info,
            ip_discovery,
            fw_status,
            mem_stats,
            ring_stats,
        }
    };

    if args.as_json {
        match serde_json::to_string_pretty(&snapshot) {
            Ok(s) => println!("{s}"),
            Err(e) => {
                eprintln!("error: failed to serialize snapshot: {e}");
                return ExitCode::FAILURE;
            }
        }
    } else {
        print_telemetry(&snapshot.gpu_info, snapshot.ip_discovery.as_ref());
        print_fw_status(snapshot.fw_status.as_ref(), snapshot.gpu_info.active_stage);
        print_mem_stats(snapshot.mem_stats.as_ref(), snapshot.gpu_info.active_stage);
        print_ring_stats(snapshot.ring_stats.as_ref(), snapshot.gpu_info.active_stage);
    }

    if args.bo_test {
        if let Err(e) = run_bo_smoke_test() {
            eprintln!("error: BO smoke test failed: {e}");
            return ExitCode::FAILURE;
        }
    }

    if args.cs_test {
        if let Err(e) = run_cs_smoke_test() {
            eprintln!("error: CS smoke test failed: {e}");
            return ExitCode::FAILURE;
        }
    }

    if let Some(ref diff_path) = args.diff_path {
        let raw = match fs::read_to_string(diff_path) {
            Ok(s) => s,
            Err(e) => {
                eprintln!("error: failed to read {}: {e}", diff_path.display());
                return ExitCode::FAILURE;
            }
        };
        let report: LinuxCaptureReport = match serde_json::from_str(&raw) {
            Ok(r) => r,
            Err(e) => {
                eprintln!("error: invalid Linux capture JSON {}: {e}", diff_path.display());
                return ExitCode::FAILURE;
            }
        };
        let linux_gpu = match select_linux_gpu(&report, &snapshot.gpu_info, args.gpu_index) {
            Ok(g) => g,
            Err(e) => {
                eprintln!("error: {e}");
                return ExitCode::FAILURE;
            }
        };

        let rows = diff_telemetry(&snapshot.gpu_info, snapshot.ip_discovery.as_ref(), linux_gpu);
        let ok = print_diff_table(&rows, linux_gpu);
        print_linux_dmesg_fw_reference(&report.amdgpu_dmesg);
        if !ok {
            return ExitCode::FAILURE;
        }
    }

    ExitCode::SUCCESS
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn diffs_matching_and_mismatched_ip_blocks() {
        let mac_blocks = vec![AMDGpuIpBlockOut {
            die_id: 0,
            hw_id: 11,
            instance_number: 0,
            major: 11,
            minor: 0,
            revision: 1,
            num_base_address: 1,
            base_addresses: [0x1260, 0, 0, 0, 0, 0],
            ..Default::default()
        }];
        let lin_raw = vec![LinuxIpBlockRaw {
            path: Some("0/GC/0".into()),
            hw_id: Some("11".into()),
            major: Some("11".into()),
            minor: Some("0".into()),
            revision: Some("1".into()),
            base_addr: Some("0x00001260\n0x0000a000".into()),
        }];

        let mut rows = Vec::new();
        diff_ip_blocks(&mac_blocks, &lin_raw, &mut rows);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].status, DiffStatus::Pass);
    }

    #[test]
    fn encodes_pm4_nop_ib_words() {
        let bytes = encode_nop_ib_bytes(4);
        assert_eq!(bytes.len(), 16);
        for chunk in bytes.chunks_exact(4) {
            assert_eq!(u32::from_le_bytes(chunk.try_into().unwrap()), PM4_NOP_PACKET);
        }
    }
}