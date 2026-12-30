#include "cloud-march.slang"

[[vk::push_constant]] ConstantBuffer<CloudInputs> push;

[shader("vertex")]
float4 vertMain(uint vertex_id : SV_VertexID) : SV_Position
{
    float2 position = float2((vertex_id << 1) & 2, vertex_id & 2);
    return float4(position * 2.0 - 1.0, 0.0, 1.0);
}

// A half-resolution texel contributes to at most 4x4 scene pixels with bilinear
// filtering. It is unused if every surface there ends above the cloud base.
bool column_occluded(Texture2DMS<float> scene_depth, int2 extent, float2 uv, CloudData data)
{
    int2 first = int2(uv * extent + 0.5) - 2;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            int2 pixel = clamp(first + int2(x, y), int2(0), extent - 1);
            // A single covered sample suffices: the composite uses the nearest one.
            float depth = scene_depth.Load(pixel, 0);
            float2 ndc = cloud_ndc((float2(pixel) + 0.5) / extent);
            if (depth >= 1.0 ||
                data.camera_position_time.y + camera_offset(ndc, depth, data).y <= data.layer.x)
                return false;
        }
    }
    return true;
}

[shader("fragment")]
float4 fragMain(float4 position : SV_Position) : SV_Target
{
    CloudData data = load_cloud_data(ResourceDescriptorHeap[push.data]);
    Texture2DMS<float> scene_depth = ResourceDescriptorHeap[push.depth];
    uint width, height, sample_count;
    scene_depth.GetDimensions(width, height, sample_count);
    float2 uv = position.xy / ceil(float2(width, height) / data.steps.w);
    float2 ndc = cloud_ndc(uv);

    // A reduced-resolution texel must represent the entire layer. The composite
    // resolves foreground and partially occluded rays at their own depth.
    float distance = data.march.x;
    if (data.steps.w == 1) {
        float depth = nearest_depth(scene_depth, int2(position.xy), sample_count);
        if (depth < 1.0)
            distance = length(camera_offset(ndc, depth, data));
    }
    else if (column_occluded(scene_depth, int2(width, height), uv, data))
        return float4(0.0, 0.0, 0.0, 1.0);
    return march_clouds(push, data, position.xy, world_ray(ndc, data), distance);
}
