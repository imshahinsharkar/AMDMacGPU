# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT

#!/usr/bin/env python3
"""Read-only hardware capture from Linux amdgpu for macOS bring-up diffing."""
import glob, json, os, subprocess, sys

def read_text(path):
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read().strip()
    except OSError:
        return None

def collect():
    report = {"gpus": []}
    for card in sorted(glob.glob("/sys/class/drm/card[0-9]*")):
        dev_dir = os.path.join(card, "device")
        if read_text(os.path.join(dev_dir, "vendor")) != "0x1002":
            continue

        ip_blocks = []
        ip_root = os.path.join(dev_dir, "ip_discovery", "die")
        if os.path.isdir(ip_root):
            for dirpath, _, filenames in os.walk(ip_root):
                if "hw_id" in filenames:
                    entry = {fn: read_text(os.path.join(dirpath, fn)) for fn in filenames}
                    entry["path"] = os.path.relpath(dirpath, ip_root)
                    ip_blocks.append(entry)

        report["gpus"].append({
            "card": os.path.basename(card),
            "device": read_text(os.path.join(dev_dir, "device")),
            "revision": read_text(os.path.join(dev_dir, "revision")),
            "subsystem_vendor": read_text(os.path.join(dev_dir, "subsystem_vendor")),
            "subsystem_device": read_text(os.path.join(dev_dir, "subsystem_device")),
            "resource": read_text(os.path.join(dev_dir, "resource")),
            "vbios_version": read_text(os.path.join(dev_dir, "vbios_version")),
            "mem_info_vram_total": read_text(os.path.join(dev_dir, "mem_info_vram_total")),
            "ip_blocks": ip_blocks,
        })

    try:
        dmesg = subprocess.check_output(["dmesg"], text=True, errors="replace")
        report["amdgpu_dmesg"] = [
            line for line in dmesg.splitlines()
            if "amdgpu" in line and any(k in line for k in ("firmware", "PSP", "SMU", "DCN", "VRAM", "GTT", "GFX", "SDMA"))
        ]
    except Exception as exc:
        report["amdgpu_dmesg_error"] = str(exc)

    out_path = "amdgpu_linux_capture.json"
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)
    print(f"Wrote {out_path} ({len(report['gpus'])} AMD GPU(s) captured)")

if __name__ == "__main__":
    sys.exit(collect())
