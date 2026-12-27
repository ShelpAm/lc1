#pragma once

// Y is up. Keep horizontal layers contiguous in the shared flow volume.
static const int3 grid_size = int3(64, 88, 56);
static const int stride_z = grid_size.x;
static const int stride_y = grid_size.x * grid_size.z;
static const int cell_count = stride_y * grid_size.y;
static const float cell_size = 0.018;
static const float3 grid_origin = (0.5 - float3(0.5, 0, 0.5) * grid_size) * cell_size;

struct Spark {
    float4 pos; // Local position in metres and remaining life in seconds.
    float4 vel; // Velocity in metres/second and per-spark variation.
};

int cell_index(int3 cell)
{
    return cell.x + cell.z * stride_z + cell.y * stride_y;
}

// Velocity (xyz) and heat (w) at a fractional cell coordinate. Clamp the lower
// corner so the full eight-sample stencil fits even for sparks outside the grid.
float4 sample_flow(float4 *flow, float3 cell_pos)
{
    float3 p = clamp(cell_pos, 0.0, float3(grid_size - 1));
    int3 lower = min(int3(p), grid_size - 2);
    float3 w = p - lower;
    int i = cell_index(lower);
    int j = i + stride_y;
    float4 a = lerp(flow[i], flow[i + 1], w.x);
    float4 b = lerp(flow[i + stride_z], flow[i + stride_z + 1], w.x);
    float4 c = lerp(flow[j], flow[j + 1], w.x);
    float4 d = lerp(flow[j + stride_z], flow[j + stride_z + 1], w.x);
    return lerp(lerp(a, b, w.z), lerp(c, d, w.z), w.y);
}

uint fire_hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x >> 8;
}

float fire_random(uint x)
{
    return float(fire_hash(x)) * (1.0 / 16777216.0);
}

float noise3(float3 p)
{
    float3 w = frac(p);
    w = w * w * (3.0 - 2.0 * w);
    uint k = uint(int(dot(floor(p), float3(1, 137, 2441))));
    float a = lerp(fire_random(k), fire_random(k + 1), w.x);
    float b = lerp(fire_random(k + 137), fire_random(k + 138), w.x);
    float c = lerp(fire_random(k + 2441), fire_random(k + 2442), w.x);
    float d = lerp(fire_random(k + 2578), fire_random(k + 2579), w.x);
    return lerp(lerp(a, b, w.y), lerp(c, d, w.y), w.z);
}
