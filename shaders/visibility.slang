import frame_uniforms;
import octahedral;
import shadow_values;

// SamplerDescriptorHeap
// ResourceDescriptorHeap

struct VisibilityPushData {
    uint camera;
    uint object;
    uint surface_id;
    uint moving;
};
[[vk::push_constant]] ConstantBuffer<VisibilityPushData> pass_data;

struct VSInput {
    float3 position;
    float3 normal;
};

struct VSOutput {
    float4 pos : SV_Position;
    float3 world_position;
    float3 world_normal;
};

[shader("vertex")]
VSOutput vertMain(VSInput input)
{
    ConstantBuffer<CameraData> camera = ResourceDescriptorHeap[pass_data.camera];
    ConstantBuffer<ObjectData> object_data = ResourceDescriptorHeap[pass_data.object];
    VSOutput output;
    // Read GLM's stored columns explicitly: whole-matrix loads through heap
    // (untyped Uniform) pointers are mishandled here; see docs/technical-design/external-defects.md.
    float4 world_position = object_data.model[0] * input.position.x +
        object_data.model[1] * input.position.y + object_data.model[2] * input.position.z + object_data.model[3];
    output.pos = world_to_clip(camera, world_position);
    output.world_position = world_position.xyz;
    output.world_normal = (object_data.normal_transform[0].xyz * input.normal.x + object_data.normal_transform[1].xyz * input.normal.y + object_data.normal_transform[2].xyz * input.normal.z);
    return output;
}

// Keep the exact receiver normal for ray bias. Temporal filtering and DDGI
// continue to use the packed normal in the shared surface attachment.
[shader("fragment")]
[earlydepthstencil]
ShadowOutput surfaceMain(VSOutput input)
{
    float3 normal = input.world_normal * rsqrt(max(dot(input.world_normal, input.world_normal), 1e-8));
    ShadowOutput output;
    // Fragment SV_Position.w is reciprocal clip W. Bits 1..5 are free until traceMain.
    uint slice = cluster_slice(rcp(input.pos.w));
    output.visibility = uint4(asuint(normal), (pass_data.surface_id << 16) | (slice << 1) | pass_data.moving);
    output.surface = float4(input.world_position, pack_normal(normal));
    return output;
}
