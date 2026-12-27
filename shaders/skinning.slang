import mesh_vertex;

// One entry per 128 vertices. Scalar addressing preserves Vertex's 60-byte stride
// and the packed 3x4 affine transforms supplied by GLM.
struct SkinJob {
    float *bind;
    float *output;
    VertexInfluences *influences;
    float *palette;
    uint count;
    uint padding;
};
[[vk::push_constant]] SkinJob *jobs;

[shader("compute")]
[numthreads(128, 1, 1)]
void skinMain(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    SkinJob job = jobs[group.x];
    if (lane >= job.count)
        return;
    float *src = job.bind + 15u * lane;
    VSInput input;
    input.position = float3(src[0], src[1], src[2]);
    input.normal = float3(src[3], src[4], src[5]);
    input.color = float3(src[6], src[7], src[8]);
    input.uv = float2(src[9], src[10]);
    input.tangent = float4(src[11], src[12], src[13], src[14]);

    VSInput result = skin_vertex(input, job.influences[lane], job.palette);
    float *dst = job.output + 15u * lane;
    for (uint i = 0; i < 3; ++i) {
        dst[i] = result.position[i];
        dst[i + 3] = result.normal[i];
        dst[i + 6] = result.color[i];
    }
    dst[9] = result.uv.x;
    dst[10] = result.uv.y;
    for (uint i = 0; i < 4; ++i)
        dst[i + 11] = result.tangent[i];
}
