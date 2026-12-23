struct VSInput {
    float3 position;
    float3 normal;
    float3 color;
    float2 uv;
    float4 tangent;
};

VSInput skin_vertex(VSInput input, float *m)
{
    // One column-major affine transform for each group of identical skin weights.
    // Scalar addressing matches GLM's 12-float mat4x3 without vec3 padding.
    float3 x = float3(m[0], m[1], m[2]);
    float3 y = float3(m[3], m[4], m[5]);
    float3 z = float3(m[6], m[7], m[8]);
    float3 t = float3(m[9], m[10], m[11]);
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
