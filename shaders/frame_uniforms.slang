import lights;

// Matches CameraData, ObjectData and LightsData in render-data.hpp.
struct CameraData {
    float4x4 view;
    float4x4 proj;
    float4 position;
    float4 fog_radiance;
    float4 fog_distances;
};

// Keep the translation out of the projection. Precomposing the two loses depth
// precision for nearby surfaces far from the origin. Read GLM columns separately
// to avoid whole-matrix loads from the heap (see external-defects.md).
float4 world_to_clip(ConstantBuffer<CameraData> camera, float4 world_position)
{
    float4 view_position = camera.view[0] * world_position.x + camera.view[1] * world_position.y +
                           camera.view[2] * world_position.z + camera.view[3] * world_position.w;
    return camera.proj[0] * view_position.x + camera.proj[1] * view_position.y +
           camera.proj[2] * view_position.z + camera.proj[3] * view_position.w;
}

struct ObjectData {
    float4x4 model;
    float4x4 normal_transform;
    float4 *water;
    uint water_pitch;
    uint water_layer;
    float water_blend;
    float water_time;
    uint water_layers;
    uint regional_water;
};

// Depth, proximity to a dry bank and regional velocity.
float4 water_vertex(float4 *samples, uint pitch, uint layer, uint layers, float blend, bool regional,
                  float2 corner, inout float3 position, inout float3 normal)
{
    uint2 cell = uint2(position.xz) + 1;
    float spacing = position.y;
    if (regional) {
        // The atlas stores depths at grid vertices, not cell centres. Follow
        // the bank down to zero depth so it meets a quarter-metre trench.
        uint index = cell.y * pitch + cell.x;
        float4 a = samples[index];
        float4 b = samples[index + 1];
        float4 c = samples[index + pitch];
        float4 d = samples[index + pitch + 1];
        float4 depths = float4(a.z, b.z, c.z, d.z);
        if (all(depths < 0.005)) {
            position = 0;
            return 0;
        }
        // Both triangles must touch the water when only one corner is wet.
        if (max(a.z, d.z) < 0.005) corner = float2(1 - corner.y, corner.x);
        float4 heights = lerp(float4(a.x, b.x, c.x, d.x), float4(a.y, b.y, c.y, d.y), blend);
        float2 gradient = float2(lerp(heights.y - heights.x, heights.w - heights.z, corner.y),
                                 lerp(heights.z - heights.x, heights.w - heights.y, corner.x));
        normal = normalize(float3(-gradient.x, spacing, -gradient.y));
        uint vertex = uint(corner.x) + 2 * uint(corner.y);
        float2 xz = (position.xz + corner) * spacing;
        position = float3(xz.x, heights[vertex], xz.y);
        uint packed = uint(float4(a.w, b.w, c.w, d.w)[vertex]);
        float2 flow = (float2(packed & 4095, packed >> 12) - 2048.0) * .002;
        return float4(depths[vertex], depths[vertex] < 0.005 ? 1.0 : 0.0, flow);
    }
    uint stride = pitch * pitch;
    float4 center = samples[layer * stride + cell.y * pitch + cell.x];
    if (center.z == 0) {
        position = float3(0);
        return 0;
    }

    uint2 origin = cell + uint2(corner) - 1;
    float2 edge = 0;
    float level = 0;
    float depth = 0;
    float count = 0;
    float2 gradient = 0;
    bool open = frac(center.w) > 0;
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        uint2 offset = uint2(k & 1, k >> 1);
        uint2 neighbour = origin + offset;
        uint index = neighbour.y * pitch + neighbour.x;
        for (uint l = 0; l < layers; ++l) {
            float4 s = samples[index + l * stride];
            if (s.z == 0) break;
            // Open-air rapids can drop several grid steps between samples.
            // Never weld them to a separate pool under the cave roof.
            if (abs(s.y - center.y) >= spacing && (!open || frac(s.w) == 0)) continue;
            float h = lerp(s.x, s.y, blend);
            level += h;
            gradient += (float2(offset) - 0.5) * h;
            depth += s.z;
            edge += 0.5 - float2(offset);
            count += 1;
            break;
        }
    }
    // Round exposed convex corners and fill concave notches. Every cell
    // sharing the corner sees the same four samples, including page borders.
    float reach = count == 1 ? 0.42 : (count == 3 ? 1.22 : 0.95 / count);
    float2 xz = (float2(origin) - 0.5 + edge * reach) * spacing;
    position = float3(xz.x, level / count, xz.y);
    gradient = (gradient + edge * (level / count)) * (4.0 / (count * spacing));
    normal = normalize(float3(-gradient.x, 1, -gradient.y));
    return float4(depth / count, saturate((4.0 - count) * 0.5), 0, 0);
};

struct LightsData {
    uint count;
    uint shadow_count;
    uint *clusters;
    Light lights[256];
};

// Two logarithmic slices per octave. First and last extend to the camera and infinity.
static const uint3 cluster_dim = uint3(16, 9, 24);
uint cluster_slice(float depth)
{
    return uint(clamp(log2(depth) * 2 + 4, 0.0, float(cluster_dim.z - 1)));
}
uint2 cluster_tile(float2 uv)
{
    return min(uint2(saturate(uv) * cluster_dim.xy), cluster_dim.xy - 1);
}
uint cluster_index(uint3 cell)
{
    return (cell.z * cluster_dim.y + cell.y) * cluster_dim.x + cell.x;
}
