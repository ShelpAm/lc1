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
    float3 color;
    float2 uv;
    float4 tangent;
};

struct VSOutput {
    float4 pos : SV_Position;
    float3 world_position;
    float2 uv;
    float3 color;
    float3 world_normal;
    float4 world_tangent;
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
    float4 view_position = camera.view[0] * world_position.x + camera.view[1] * world_position.y + camera.view[2] * world_position.z + camera.view[3] * world_position.w;
    output.pos = camera.proj[0] * view_position.x + camera.proj[1] * view_position.y + camera.proj[2] * view_position.z + camera.proj[3] * view_position.w;
    output.world_position = world_position.xyz;
    output.uv = input.uv;
    output.color = input.color;
    output.world_normal = (object_data.normal_transform[0].xyz * input.normal.x + object_data.normal_transform[1].xyz * input.normal.y + object_data.normal_transform[2].xyz * input.normal.z);
    float handedness = dot(object_data.model[0].xyz, cross(object_data.model[1].xyz, object_data.model[2].xyz)) < 0.0 ? -1.0 : 1.0;
    output.world_tangent =
        float4((object_data.model[0].xyz * input.tangent.x + object_data.model[1].xyz * input.tangent.y + object_data.model[2].xyz * input.tangent.z), input.tangent.w * handedness);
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
