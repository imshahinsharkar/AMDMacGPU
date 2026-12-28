// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

use metal2vulkan::device::{Device, DeviceDescription};
use metal2vulkan::library::Library;
use metal2vulkan::pipeline::{
    ComputePipelineDescriptor, FunctionDescriptor, RenderPipelineDescriptor, StageSource,
};
use metal2vulkan::{Budget, CancelToken};
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

const SPIRV_MAGIC: u32 = 0x0723_0203;

fn fixture_dir() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("tests")
        .join("fixtures")
}

fn load_profile_json() -> String {
    let path = env::var("AMDMACGPU_VK_PROFILE")
        .map(PathBuf::from)
        .unwrap_or_else(|_| fixture_dir().join("radv_vulkan13_profile.json"));
    fs::read_to_string(&path)
        .unwrap_or_else(|e| panic!("failed to read Vulkan profile JSON {}: {e}", path.display()))
}

fn build_device() -> Device {
    let json = load_profile_json();
    let desc = DeviceDescription::from_khronos_json(&json, None)
        .expect("Khronos Vulkan profile JSON should parse cleanly");
    Device::from_queries(desc).expect("Device::from_queries should accept Vulkan 1.3 RADV profile")
}

/// Compiles a `.metal` file into a `.metallib` using macOS Xcode's Metal toolchain.
fn compile_metal_to_metallib(metal_src: &Path, tag: &str) -> Vec<u8> {
    let out_dir = env::temp_dir().join(format!(
        "amdmacgpu_air_test_{}_{}",
        std::process::id(),
        tag
    ));
    fs::create_dir_all(&out_dir).expect("create temp dir for metallib compilation");

    let air_path = out_dir.join("shader.air");
    let lib_path = out_dir.join("shader.metallib");

    let metal_status = Command::new("xcrun")
        .args([
            "-sdk",
            "macosx",
            "metal",
            "-std=macos-metal2.4",
            "-c",
            metal_src.to_str().unwrap(),
            "-o",
            air_path.to_str().unwrap(),
        ])
        .output()
        .expect("failed to invoke `xcrun -sdk macosx metal` (Xcode CLT required on macOS)");
    assert!(
        metal_status.status.success(),
        "`xcrun metal` failed:\nstdout: {}\nstderr: {}",
        String::from_utf8_lossy(&metal_status.stdout),
        String::from_utf8_lossy(&metal_status.stderr),
    );

    let lib_status = Command::new("xcrun")
        .args([
            "-sdk",
            "macosx",
            "metallib",
            air_path.to_str().unwrap(),
            "-o",
            lib_path.to_str().unwrap(),
        ])
        .output()
        .expect("failed to invoke `xcrun -sdk macosx metallib`");
    assert!(
        lib_status.status.success(),
        "`xcrun metallib` failed:\nstdout: {}\nstderr: {}",
        String::from_utf8_lossy(&lib_status.stdout),
        String::from_utf8_lossy(&lib_status.stderr),
    );

    let bytes = fs::read(&lib_path).expect("read compiled .metallib bytes");
    let _ = fs::remove_dir_all(&out_dir);
    bytes
}

fn spirv_words_to_bytes(words: &[u32]) -> Vec<u8> {
    let mut bytes = Vec::with_capacity(words.len() * 4);
    for &w in words {
        bytes.extend_from_slice(&w.to_le_bytes());
    }
    bytes
}

fn validate_spirv_words(words: &[u32], label: &str) {
    assert!(
        words.len() >= 5,
        "{label}: emitted SPIR-V module too short ({} words)",
        words.len()
    );
    assert_eq!(
        words[0], SPIRV_MAGIC,
        "{label}: invalid SPIR-V magic 0x{:08x} (expected 0x{SPIRV_MAGIC:08x})",
        words[0]
    );

    let spirv_val = env::var("METAL2VULKAN_SPIRV_VAL").unwrap_or_else(|_| "spirv-val".to_string());
    let require_val = env::var("AMDMACGPU_REQUIRE_SPIRV_VAL")
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false);

    let spv_path = env::temp_dir().join(format!(
        "amdmacgpu_{}_{}.spv",
        std::process::id(),
        label
    ));
    fs::write(&spv_path, spirv_words_to_bytes(words)).expect("write temporary .spv file");

    let run = Command::new(&spirv_val)
        .args(["--target-env", "vulkan1.3", spv_path.to_str().unwrap()])
        .output();
    let _ = fs::remove_file(&spv_path);

    match run {
        Ok(out) => {
            assert!(
                out.status.success(),
                "{label}: spirv-val rejected emitted SPIR-V:\nstdout: {}\nstderr: {}",
                String::from_utf8_lossy(&out.stdout),
                String::from_utf8_lossy(&out.stderr),
            );
            println!("{label}: spirv-val PASS ({} words)", words.len());
        }
        Err(e) if !require_val => {
            eprintln!(
                "{label}: skipping external spirv-val ({e}); set AMDMACGPU_REQUIRE_SPIRV_VAL=1 to enforce"
            );
        }
        Err(e) => {
            panic!("{label}: AMDMACGPU_REQUIRE_SPIRV_VAL=1 set, but `{spirv_val}` failed to run: {e}");
        }
    }
}

#[test]
#[cfg(target_os = "macos")]
fn translates_and_validates_compute_and_vertex_air() {
    let device = build_device();
    let metallib = compile_metal_to_metallib(&fixture_dir().join("smoke_shaders.metal"), "smoke");

    let library = Library::parse(&metallib).expect("Library::parse should parse .metallib");
    let fn_names: Vec<String> = library.functions().map(|f| f.name.to_string()).collect();
    assert!(
        fn_names.iter().any(|n| n == "vector_add_f32")
            && fn_names.iter().any(|n| n == "null_raster_vertex"),
        "expected both fixtures in metallib, got {fn_names:?}"
    );

    let cancel = CancelToken::new();
    let mut budget = Budget::standard();
    budget.cancel = Some(cancel);

    // 1. Compute pipeline: vector_add_f32
    let compute_fn = FunctionDescriptor::new(
        library
            .function("vector_add_f32")
            .expect("lookup vector_add_f32"),
    );
    let compute_desc = ComputePipelineDescriptor::new(StageSource::Function(compute_fn));
    let compute_pipeline = device
        .compile_compute_pipeline(&compute_desc, &budget)
        .expect("compile_compute_pipeline should succeed for vector_add_f32");

    assert!(compute_pipeline.stage.stats.blocks > 0);
    assert!(compute_pipeline.stage.stats.instructions > 0);
    println!(
        "vector_add_f32: {} blocks, {} instructions",
        compute_pipeline.stage.stats.blocks, compute_pipeline.stage.stats.instructions
    );
    validate_spirv_words(&compute_pipeline.stage.spirv, "vector_add_f32");

    // 2. Determinism check: second compile must emit byte-identical SPIR-V words
    let compute_pipeline_repeat = device
        .compile_compute_pipeline(&compute_desc, &budget)
        .expect("repeat compile_compute_pipeline should succeed");
    assert_eq!(
        compute_pipeline.stage.spirv, compute_pipeline_repeat.stage.spirv,
        "emitted SPIR-V must be deterministic across compiles"
    );

    // 3. Vertex-only (rasterization-disabled) render pipeline: null_raster_vertex
    let vertex_fn = FunctionDescriptor::new(
        library
            .function("null_raster_vertex")
            .expect("lookup null_raster_vertex"),
    );
    let render_desc = RenderPipelineDescriptor::new(StageSource::Function(vertex_fn));
    let render_pipeline = device
        .compile_render_pipeline(&render_desc, &budget)
        .expect("compile_render_pipeline should succeed for rasterization-disabled vertex shader");

    let vertex_stage = render_pipeline
        .stages
        .first()
        .expect("render pipeline should contain a compiled vertex stage");
    assert!(vertex_stage.stats.blocks > 0);
    println!(
        "null_raster_vertex: {} blocks, {} instructions",
        vertex_stage.stats.blocks, vertex_stage.stats.instructions
    );
    validate_spirv_words(&vertex_stage.spirv, "null_raster_vertex");
}

#[test]
fn refuses_profile_missing_buffer_device_address() {
    let broken_json = load_profile_json().replace(
        "\"bufferDeviceAddress\": true",
        "\"bufferDeviceAddress\": false",
    );
    let parsed = DeviceDescription::from_khronos_json(&broken_json, None);
    let device_result = parsed.and_then(Device::from_queries);

    assert!(
        device_result.is_err(),
        "metal2vulkan must refuse profiles lacking bufferDeviceAddress"
    );
}