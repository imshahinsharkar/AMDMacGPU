// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

#include <metal_stdlib>
using namespace metal;

struct ComputeParams {
    uint count;
    float scale;
};

kernel void vector_add_f32(
    device const float* a [[buffer(0)]],
    device const float* b [[buffer(1)]],
    device float* out [[buffer(2)]],
    constant ComputeParams& params [[buffer(3)]],
    uint gid [[thread_position_in_grid]])
{
    if (gid < params.count) {
        out[gid] = (a[gid] + b[gid]) * params.scale;
    }
}

vertex void null_raster_vertex(
    device float4* out_positions [[buffer(0)]],
    uint vid [[vertex_id]])
{
    float x = float(vid & 1u) * 2.0f - 1.0f;
    float y = float((vid >> 1u) & 1u) * 2.0f - 1.0f;
    out_positions[vid] = float4(x, y, 0.0f, 1.0f);
}
