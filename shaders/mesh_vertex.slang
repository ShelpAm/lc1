struct VSInput {
    float3 position;
    float3 normal;
    float3 color;
    float2 uv;
    float4 tangent;
};

struct VertexInfluences {
    uint4 joints;
    float4 weights;
};

VSInput skin_vertex(VSInput input, VertexInfluences influences, float *palette)
{
    // Scalar addressing matches GLM's 12-float column-major mat4x3 without vec3 padding.
    float3 x = 0, y = 0, z = 0, t = 0;
    [unroll]
    for (uint i = 0; i < 4; ++i) {
        float weight = influences.weights[i];
        if (weight == 0)
            continue;
        float *m = palette + 12u * influences.joints[i];
        x += weight * float3(m[0], m[1], m[2]);
        y += weight * float3(m[3], m[4], m[5]);
        z += weight * float3(m[6], m[7], m[8]);
        t += weight * float3(m[9], m[10], m[11]);
    }
    input.position = x * input.position.x + y * input.position.y + z * input.position.z + t;

    float3 cofactor = cross(y, z);
    float sign = dot(x, cofactor) < 0.0 ? -1.0 : 1.0;
    input.normal = normalize(sign * (cofactor * input.normal.x + cross(z, x) * input.normal.y +
                                     cross(x, y) * input.normal.z));
    if (input.tangent.w != 0.0) {
        float3 tangent = x * input.tangent.x + y * input.tangent.y + z * input.tangent.z;
        input.tangent = float4(normalize(tangent - input.normal * dot(input.normal, tangent)),
                               input.tangent.w * sign);
    }
    return input;
}
