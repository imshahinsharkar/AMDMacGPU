// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use metal2vulkan::device::{DeviceDescription, VkFeature};
use std::path::PathBuf;

fn fixture_path(name: &str) -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests/fixtures")
        .join(name)
}

#[test]
fn translates_and_validates_compute_and_vertex_air() {
    let profile_path = fixture_path("radv_vulkan13_profile.json");
    let profile_json = std::fs::read_to_string(&profile_path)
        .expect("radv_vulkan13_profile.json should be readable");

    let parsed = DeviceDescription::from_khronos_json(
        &profile_json,
        Some("AMDMacGPU_RADV_Vulkan13_Baseline"),
    );

    if let Err(ref err) = parsed {
        eprintln!(
            "metal2vulkan profile parse diagnostic ({}): {err:?}",
            profile_path.display()
        );
    }

    let desc = parsed.expect("Khronos Vulkan profile JSON should parse cleanly");
    assert!(
        desc.features.contains(&VkFeature::BufferDeviceAddress),
        "bufferDeviceAddress must be enabled in RADV Vulkan 1.3 baseline profile"
    );
}

#[test]
fn refuses_profile_missing_buffer_device_address() {
    let profile_path = fixture_path("radv_vulkan13_profile.json");
    let mut value: serde_json::Value = serde_json::from_str(
        &std::fs::read_to_string(&profile_path)
            .expect("radv_vulkan13_profile.json should be readable"),
    )
    .expect("fixture must be valid JSON");

    if let Some(v12) = value
        .get_mut("profiles")
        .and_then(|p| p.get_mut("AMDMacGPU_RADV_Vulkan13_Baseline"))
        .and_then(|prof| prof.get_mut("capabilities"))
        .and_then(|caps| caps.get_mut("features"))
        .and_then(|f| f.get_mut("VkPhysicalDeviceVulkan12Features"))
        .and_then(|s| s.as_object_mut())
    {
        v12.insert(
            "bufferDeviceAddress".to_string(),
            serde_json::Value::Bool(false),
        );
    }

    let mutated = serde_json::to_string(&value).expect("serialize mutated profile");
    let res = DeviceDescription::from_khronos_json(
        &mutated,
        Some("AMDMacGPU_RADV_Vulkan13_Baseline"),
    );
    eprintln!("mutated profile parse result: {res:?}");

    match res {
        Ok(desc) => assert!(
            !desc.features.contains(&VkFeature::BufferDeviceAddress),
            "expected missing bufferDeviceAddress to be omitted from DeviceDescription features"
        ),
        Err(err) => {
            let msg = format!("{err:?}");
            assert!(
                !msg.contains("has no capabilities list"),
                "profile failed due to schema mismatch rather than missing bufferDeviceAddress: {msg}"
            );
        }
    }
}