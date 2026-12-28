// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use amdmacgpu_metal_bridge::{query_gpu_info, AMDGpuInfoOut, IP_DISCOVERY_SIGNATURE};
use serde::Deserialize;
use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::ExitCode;

#[derive(Debug, Deserialize)]
struct LinuxCaptureReport {
    #[serde(default)]
    gpus: Vec<LinuxGpuEntry>,
}

#[derive(Debug, Deserialize)]
struct LinuxGpuEntry {
    card: Option<String>,
    device: Option<String>,
    revision: Option<String>,
    resource: Option<String>,
    mem_info_vram_total: Option<String>,
    #[serde(default)]
    ip_blocks: Vec<serde_json::Value>,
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
    field: &'static str,
    macos_val: String,
    linux_val: String,
    status: DiffStatus,
    note: &'static str,
}

struct CliArgs {
    diff_path: Option<PathBuf>,
    from_json: Option<PathBuf>,
    gpu_index: Option<usize>,
    as_json: bool,
    show_help: bool,
}

fn parse_args<I: IntoIterator<Item = String>>(iter: I) -> Result<CliArgs, String> {
    let mut args = CliArgs {
        diff_path: None,
        from_json: None,
        gpu_index: None,
        as_json: false,
        show_help: false,
    };

    let mut it = iter.into_iter().skip(1);
    while let Some(arg) = it.next() {
        match arg.as_str() {
            "-h" | "--help" => args.show_help = true,
            "--json" => args.as_json = true,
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
amdgpu-probe - Query AMDGPUBringupUserClient and diff against Linux amdgpu capture

USAGE:
    amdgpu-probe [OPTIONS]

OPTIONS:
    --diff <FILE>       Diff live telemetry against amdgpu_linux_capture.json
    --gpu-index <N>     Select GPU index in Linux capture (default: auto-match PCI ID)
    --json              Output live macOS telemetry as JSON
    --from-json <FILE>  Load macOS telemetry from a saved JSON file (offline diffing)
    -h, --help          Show this help message"
    );
}

fn parse_hex_u64(raw: &str) -> Option<u64> {
    let trimmed = raw.trim();
    let stripped = trimmed
        .strip_prefix("0x")
        .or_else(|| trimmed.strip_prefix("0X"))
        .unwrap_or(trimmed);
    u64::from_str_radix(stripped, 16).ok()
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
        let size = (end - start).saturating_add(1);
        bars[idx] = BarRange { phys: start, size };
    }
    bars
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

fn print_telemetry(info: &AMDGpuInfoOut) {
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
    size_label: &'static str,
    phys_label: &'static str,
    mac_phys: u64,
    mac_size: u64,
    lin: BarRange,
    rows: &mut Vec<DiffRow>,
) {
    let size_ok = mac_size == lin.size;
    rows.push(DiffRow {
        field: size_label,
        macos_val: format_bytes(mac_size),
        linux_val: format_bytes(lin.size),
        status: if size_ok { DiffStatus::Pass } else { DiffStatus::Fail },
        note: if size_ok { "" } else { "BAR aperture size mismatch" },
    });

    let phys_status = if mac_phys == lin.phys {
        DiffStatus::Pass
    } else {
        DiffStatus::Warn
    };
    rows.push(DiffRow {
        field: phys_label,
        macos_val: format!("0x{mac_phys:016x}"),
        linux_val: format!("0x{:016x}", lin.phys),
        status: phys_status,
        note: if phys_status == DiffStatus::Warn {
            "OS PCI reassignment (informational)"
        } else {
            ""
        },
    });
}

fn diff_telemetry(macos: &AMDGpuInfoOut, linux: &LinuxGpuEntry) -> Vec<DiffRow> {
    let mut rows = Vec::new();

    // PCI Device ID
    let linux_dev = linux.device.as_deref().and_then(parse_hex_u64);
    rows.push(match linux_dev {
        Some(ld) => {
            let ok = ld == u64::from(macos.device_id);
            DiffRow {
                field: "PCI Device ID",
                macos_val: format!("0x{:04x}", macos.device_id),
                linux_val: format!("0x{ld:04x}"),
                status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
                note: if ok { "" } else { "Different GPU or wrong --gpu-index" },
            }
        }
        None => DiffRow {
            field: "PCI Device ID",
            macos_val: format!("0x{:04x}", macos.device_id),
            linux_val: "<missing>".to_string(),
            status: DiffStatus::Skip,
            note: "Missing in Linux capture",
        },
    });

    // PCI Revision ID
    let linux_rev = linux.revision.as_deref().and_then(parse_hex_u64);
    rows.push(match linux_rev {
        Some(lr) => {
            let ok = lr == u64::from(macos.revision_id);
            DiffRow {
                field: "PCI Revision ID",
                macos_val: format!("0x{:02x}", macos.revision_id),
                linux_val: format!("0x{lr:02x}"),
                status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
                note: if ok { "" } else { "Revision mismatch" },
            }
        }
        None => DiffRow {
            field: "PCI Revision ID",
            macos_val: format!("0x{:02x}", macos.revision_id),
            linux_val: "<missing>".to_string(),
            status: DiffStatus::Skip,
            note: "Missing in Linux capture",
        },
    });

    // BAR0 / BAR2 / BAR5 Geometry
    if let Some(res) = linux.resource.as_deref() {
        let bars = parse_linux_bars(res);
        diff_bar("BAR0 Size", "BAR0 Phys", macos.bar0_phys, macos.bar0_size, bars[0], &mut rows);
        diff_bar("BAR2 Size", "BAR2 Phys", macos.bar2_phys, macos.bar2_size, bars[2], &mut rows);
        diff_bar("BAR5 Size", "BAR5 Phys", macos.bar5_phys, macos.bar5_size, bars[5], &mut rows);
    } else {
        rows.push(DiffRow {
            field: "BAR Geometry",
            macos_val: format!("BAR0={}", format_bytes(macos.bar0_size)),
            linux_val: "<missing>".to_string(),
            status: DiffStatus::Skip,
            note: "No 'resource' field in Linux capture",
        });
    }

    // VRAM Size (Stage 1+)
    let linux_vram_mb = linux
        .mem_info_vram_total
        .as_deref()
        .and_then(|s| s.trim().parse::<u64>().ok())
        .map(|bytes| (bytes / (1024 * 1024)) as u32);

    if macos.active_stage < 1 {
        rows.push(DiffRow {
            field: "VRAM Size (MB)",
            macos_val: "not probed (Stage 0)".to_string(),
            linux_val: linux_vram_mb
                .map(|m| format!("{m} MB"))
                .unwrap_or_else(|| "<missing>".to_string()),
            status: DiffStatus::Skip,
            note: "Boot with amdgpu_stage=1 to check",
        });
    } else if let Some(lmb) = linux_vram_mb {
        let ok = macos.vram_size_mb == lmb;
        rows.push(DiffRow {
            field: "VRAM Size (MB)",
            macos_val: format!("{} MB", macos.vram_size_mb),
            linux_val: format!("{lmb} MB"),
            status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
            note: if ok { "" } else { "RCC_CONFIG_MEMSIZE mismatch" },
        });
    } else {
        rows.push(DiffRow {
            field: "VRAM Size (MB)",
            macos_val: format!("{} MB", macos.vram_size_mb),
            linux_val: "<missing>".to_string(),
            status: DiffStatus::Skip,
            note: "mem_info_vram_total absent in Linux capture",
        });
    }

    // IP Discovery Magic (Stage 2+)
    if macos.active_stage < 2 {
        rows.push(DiffRow {
            field: "IP Discovery Magic",
            macos_val: "not probed (< Stage 2)".to_string(),
            linux_val: format!("0x{IP_DISCOVERY_SIGNATURE:08x}"),
            status: DiffStatus::Skip,
            note: "Boot with amdgpu_stage=2 to check",
        });
    } else {
        let ok = macos.ip_discovery_magic == IP_DISCOVERY_SIGNATURE;
        rows.push(DiffRow {
            field: "IP Discovery Magic",
            macos_val: format!("0x{:08x}", macos.ip_discovery_magic),
            linux_val: format!("0x{IP_DISCOVERY_SIGNATURE:08x}"),
            status: if ok { DiffStatus::Pass } else { DiffStatus::Fail },
            note: if ok {
                ""
            } else {
                "Needs MM_INDEX/MM_DATA fallback if BAR0 < VRAM"
            },
        });
    }

    rows
}

fn print_diff_table(rows: &[DiffRow], linux: &LinuxGpuEntry) -> bool {
    let card = linux.card.as_deref().unwrap_or("unknown");
    println!("\n=== Diff vs Linux Capture ({card}) ===");
    println!(
        "{:<20} | {:<24} | {:<24} | {:<4} | Note",
        "Field", "macOS (Kext)", "Linux (amdgpu)", "Stat"
    );
    println!("{}", "-".repeat(102));

    let mut passes = 0usize;
    let mut warns = 0usize;
    let mut fails = 0usize;
    let mut skips = 0usize;

    for row in rows {
        match row.status {
            DiffStatus::Pass => passes += 1,
            DiffStatus::Warn => warns += 1,
            DiffStatus::Fail => fails += 1,
            DiffStatus::Skip => skips += 1,
        }
        println!(
            "{:<20} | {:<24} | {:<24} | {:<4} | {}",
            row.field,
            row.macos_val,
            row.linux_val,
            row.status.tag(),
            row.note
        );
    }

    println!("{}", "-".repeat(102));
    println!("Summary: {passes} PASS, {warns} WARN, {fails} FAIL, {skips} SKIP");
    if !linux.ip_blocks.is_empty() {
        println!(
            "Linux capture includes {} IP Discovery block(s) ready for Milestone 1A diffing.",
            linux.ip_blocks.len()
        );
    }

    fails == 0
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

    let macos_info = if let Some(ref json_path) = args.from_json {
        let raw = match fs::read_to_string(json_path) {
            Ok(s) => s,
            Err(e) => {
                eprintln!("error: failed to read {}: {e}", json_path.display());
                return ExitCode::FAILURE;
            }
        };
        match serde_json::from_str::<AMDGpuInfoOut>(&raw) {
            Ok(info) => info,
            Err(e) => {
                eprintln!("error: invalid macOS telemetry JSON {}: {e}", json_path.display());
                return ExitCode::FAILURE;
            }
        }
    } else {
        match query_gpu_info() {
            Ok(info) => info,
            Err(kr) => {
                eprintln!(
                    "error: failed to query AMDGPUBringupUserClient (kern_return=0x{:08x} / {kr}).",
                    kr as u32
                );
                eprintln!("hint: verify AMDGPUBringup.kext is loaded (`kextstat | grep amdmacgpu`) and booted with `amdgpu_enable=1`.");
                return ExitCode::FAILURE;
            }
        }
    };

    if args.as_json {
        match serde_json::to_string_pretty(&macos_info) {
            Ok(s) => println!("{s}"),
            Err(e) => {
                eprintln!("error: failed to serialize telemetry: {e}");
                return ExitCode::FAILURE;
            }
        }
    } else {
        print_telemetry(&macos_info);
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
        let linux_gpu = match select_linux_gpu(&report, &macos_info, args.gpu_index) {
            Ok(g) => g,
            Err(e) => {
                eprintln!("error: {e}");
                return ExitCode::FAILURE;
            }
        };

        let rows = diff_telemetry(&macos_info, linux_gpu);
        let ok = print_diff_table(&rows, linux_gpu);
        if !ok {
            return ExitCode::FAILURE;
        }
    }

    ExitCode::SUCCESS
}

#[cfg(test)]
mod tests {
    use super::*;

    const SAMPLE_RESOURCE: &str = "\
0x000000fc00000000 0x000000fc1fffffff 0x000000000014220c
0x0000000000000000 0x0000000000000000 0x0000000000000000
0x000000fc20000000 0x000000fc201fffff 0x000000000014220c
0x0000000000000000 0x0000000000000000 0x0000000000000000
0x000000000000d000 0x000000000000d0ff 0x0000000000040101
0x00000000fce00000 0x00000000fce7ffff 0x0000000000040200";

    #[test]
    fn parses_linux_sysfs_resource_bars() {
        let bars = parse_linux_bars(SAMPLE_RESOURCE);
        assert_eq!(bars[0], BarRange { phys: 0xfc_0000_0000, size: 512 * 1024 * 1024 });
        assert_eq!(bars[1], BarRange { phys: 0, size: 0 });
        assert_eq!(bars[2], BarRange { phys: 0xfc_2000_0000, size: 2 * 1024 * 1024 });
        assert_eq!(bars[5], BarRange { phys: 0xfce0_0000, size: 512 * 1024 });
    }

    #[test]
    fn diff_passes_with_warn_on_phys_reassignment() {
        let macos = AMDGpuInfoOut {
            vendor_id: 0x1002,
            device_id: 0x15e7,
            revision_id: 0xc1,
            is_apu: 1,
            active_stage: 2,
            family: 1,
            vram_size_mb: 512,
            bar0_phys: 0x0000_00fe_0000_0000, // shifted vs Linux -> WARN, not FAIL
            bar0_size: 512 * 1024 * 1024,
            bar2_phys: 0x0000_00fc_2000_0000,
            bar2_size: 2 * 1024 * 1024,
            bar5_phys: 0x0000_0000_fce0_0000,
            bar5_size: 512 * 1024,
            ip_discovery_magic: IP_DISCOVERY_SIGNATURE,
            reserved: 0,
        };

        let linux = LinuxGpuEntry {
            card: Some("card0".to_string()),
            device: Some("0x15e7".to_string()),
            revision: Some("0xc1".to_string()),
            resource: Some(SAMPLE_RESOURCE.to_string()),
            mem_info_vram_total: Some((512u64 * 1024 * 1024).to_string()),
            ip_blocks: vec![],
        };

        let rows = diff_telemetry(&macos, &linux);
        assert!(rows.iter().all(|r| r.status != DiffStatus::Fail));
        assert!(rows.iter().any(|r| r.field == "BAR0 Phys" && r.status == DiffStatus::Warn));
        assert!(rows.iter().any(|r| r.field == "IP Discovery Magic" && r.status == DiffStatus::Pass));
    }

    #[test]
    fn diff_fails_on_bar_size_mismatch() {
        let macos = AMDGpuInfoOut {
            vendor_id: 0x1002,
            device_id: 0x15e7,
            revision_id: 0xc1,
            active_stage: 0,
            bar0_size: 256 * 1024 * 1024, // mismatch vs 512 MiB
            bar2_size: 2 * 1024 * 1024,
            bar5_size: 512 * 1024,
            ..Default::default()
        };
        let linux = LinuxGpuEntry {
            card: Some("card0".to_string()),
            device: Some("0x15e7".to_string()),
            revision: Some("0xc1".to_string()),
            resource: Some(SAMPLE_RESOURCE.to_string()),
            mem_info_vram_total: Some((512u64 * 1024 * 1024).to_string()),
            ip_blocks: vec![],
        };

        let rows = diff_telemetry(&macos, &linux);
        assert!(rows.iter().any(|r| r.field == "BAR0 Size" && r.status == DiffStatus::Fail));
        assert!(rows.iter().any(|r| r.field == "VRAM Size (MB)" && r.status == DiffStatus::Skip));
    }
}
