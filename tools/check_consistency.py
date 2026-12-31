#!/usr/bin/env python3
# Copyright (c) 2026 Shahin Sharkar
# SPDX-License-Identifier: MIT
#
# Read-only consistency checks across the repo. Runs anywhere; touches no hardware.
# Exits non-zero and prints every mismatch so CI can fail on drift.

import plistlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
errors = []


def fail(msg):
    errors.append(msg)


def device_table_ids():
    text = (ROOT / "kext/Bringup/AMDGPUDeviceTable.hpp").read_text()
    block = text[text.index("kAmddgpuDeviceTable[] = {"):]
    block = block[: block.index("};")]
    entries = re.findall(r"\{\s*0x([0-9A-Fa-f]+)u,\s*0x([0-9A-Fa-f]+)u,", block)
    return {(v.lower(), d.lower()) for v, d in entries}


def readme_ids():
    text = (ROOT / "README.md").read_text()
    # Rows of the "Target Hardware" table: | `0x15E7` | ...
    return {d.lower() for d in re.findall(r"^\|\s*`0x([0-9A-Fa-f]{4})`\s*\|", text, re.M)}


def plist_match_ids(path):
    data = plistlib.loads((ROOT / path).read_bytes())
    personalities = data["IOKitPersonalities"]
    ids = set()
    for p in personalities.values():
        for token in p.get("IOPCIMatch", "").split():
            m = re.fullmatch(r"0x([0-9A-Fa-f]{4})1002", token)
            if not m:
                fail(f"{path}: malformed IOPCIMatch token '{token}'")
            else:
                ids.add(m.group(1).lower())
    return ids, data


table = device_table_ids()
table_devs = {d for _, d in table}

# 1. Every README hardware row must be in the device table, and vice versa
readme = readme_ids()
for d in sorted(readme - table_devs):
    fail(f"README lists 0x{d} but kAmddgpuDeviceTable does not")
for d in sorted(table_devs - readme):
    fail(f"kAmddgpuDeviceTable has 0x{d} but README does not list it")

# 2. Both kext personalities must match exactly the device-table IDs
for kext in ("kext/Bringup/Info.plist", "kext/Framebuffer/Info.plist"):
    ids, data = plist_match_ids(kext)
    for d in sorted(table_devs - ids):
        fail(f"{kext}: IOPCIMatch is missing 0x{d}")
    for d in sorted(ids - table_devs):
        fail(f"{kext}: IOPCIMatch has 0x{d} which is not in the device table")

    # 3. Bundle identifier must be org.amdmacgpu.* (matches kmod_info.c and install scripts)
    bid = data.get("CFBundleIdentifier", "")
    if not bid.startswith("org.amdmacgpu."):
        fail(f"{kext}: CFBundleIdentifier '{bid}' should be org.amdmacgpu.*")

# 4. kmod_info version must equal CFBundleVersion for each kext
pairs = {
    "kext/Bringup": ("kext/Bringup/Info.plist", "kext/Bringup/kmod_info.c"),
    "kext/Framebuffer": ("kext/Framebuffer/Info.plist", "kext/Framebuffer/kmod_info.c"),
}
for name, (plist, kmod) in pairs.items():
    data = plistlib.loads((ROOT / plist).read_bytes())
    kmod_text = (ROOT / kmod).read_text()
    m = re.search(r'KMOD_EXPLICIT_DECL\([^,]+,\s*"([^"]+)"', kmod_text)
    if not m:
        fail(f"{kmod}: KMOD_EXPLICIT_DECL version not found")
    elif m.group(1) != data.get("CFBundleVersion"):
        fail(f"{kmod} version {m.group(1)} != {plist} CFBundleVersion {data.get('CFBundleVersion')}")

# 5. No stale duplicate device tables
for path in ROOT.rglob("*.hpp"):
    if "kKnownDevices" in path.read_text():
        fail(f"{path.relative_to(ROOT)} still references kKnownDevices (duplicate table)")

# 6. Mesa patch hunk headers must match their bodies
for patch in sorted((ROOT / "patches/mesa-radv-darwin").glob("*.patch")):
    lines = patch.read_text().split("\n")
    i = 0
    while i < len(lines):
        m = re.match(r"^@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", lines[i])
        if not m:
            i += 1
            continue
        want_old = int(m.group(1) or 1)
        want_new = int(m.group(2) or 1)
        i += 1
        old = new = 0
        while i < len(lines) and not lines[i].startswith(("@@", "diff --git", "-- ")):
            l = lines[i]
            if l == "" and i == len(lines) - 1:
                break
            if l.startswith("+"):
                new += 1
            elif l.startswith("-"):
                old += 1
            elif l.startswith("\\"):
                pass
            else:
                old += 1
                new += 1
            i += 1
        if (old, new) != (want_old, want_new):
            fail(f"{patch.name}: hunk header -{want_old}/+{want_new} but body is -{old}/+{new}")

if errors:
    print(f"consistency check FAILED ({len(errors)} problem(s)):")
    for e in errors:
        print("  -", e)
    sys.exit(1)

print(f"consistency check passed: {len(table_devs)} device IDs, 2 kexts, "
      f"bundle IDs, kmod versions, and Mesa hunks all agree.")
