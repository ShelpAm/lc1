import frame_uniforms;

struct PushData {
    float2 screen_scale;
    uint camera_index;
    uint atlas_index;
    uint sampler_index;
};
[[vk::push_constant]] ConstantBuffer<PushData> push_data;
static const uint screen_text = 0xffffffffu;

// A subset of lc1::Vertex: the mesh vertex layout is reused unchanged, so the
// attributes text does not need are simply not declared.
struct VSInput {
    [[vk::location(0)]] float3 position;
    [[vk::location(2)]] float3 color;
    [[vk::location(3)]] float2 uv;
    [[vk::location(4)]] float4 uv_bounds;
};

struct VSOutput {
    float4 pos : SV_Position;
    float3 color;
    float2 uv;
    nointerpolation float4 uv_bounds;
};

[shader("vertex")]
VSOutput vertMain(VSInput input)
{
    VSOutput output;
    if (push_data.camera_index == screen_text)
        output.pos = float4(input.position.xy * push_data.screen_scale + float2(-1, 1), 0, 1);
    else {
        ConstantBuffer<CameraData> camera = ResourceDescriptorHeap[push_data.camera_index];
        output.pos = world_to_clip(camera, float4(input.position, 1));
    }
    output.color = input.color;
    output.uv = input.uv;
    output.uv_bounds = input.uv_bounds;
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_TARGET
{
    Texture2D<float4> atlas = ResourceDescriptorHeap[push_data.atlas_index];
    SamplerState atlas_sampler = SamplerDescriptorHeap[push_data.sampler_index];
    float coverage = 0;
    if (push_data.camera_index == screen_text)
        coverage = atlas.SampleLevel(atlas_sampler, input.uv, 0).a;
    else {
        // Integrate four half-pixel footprints. A single centre sample can miss
        // a thin stroke even when MSAA covers the whole glyph quad.
        float2 dx = ddx(input.uv) * 0.5;
        float2 dy = ddy(input.uv) * 0.5;
        [unroll]
        for (uint i = 0; i < 4; ++i) {
            float2 offset = float2(i & 1, i >> 1) - 0.5;
            float2 uv = input.uv + offset.x * dx + offset.y * dy;
            if (all(uv >= input.uv_bounds.xy) && all(uv <= input.uv_bounds.zw))
                coverage += 0.25 * atlas.SampleGrad(atlas_sampler, uv, dx, dy).a;
        }
    }
    // World text writes depth so the cloud layer cannot cover a label. The glyph quad
    // covers more than the glyph, so transparent texels have to be dropped here:
    // otherwise every quad writes depth and carves a box-shaped hole in the clouds
    // behind the label, showing as the label's own blue background.
    if (coverage < 0.1)
        discard;
    return float4(input.color, coverage);
}
