struct TemporalShadowData {
    float4x4 previous_view_projection;
    uint4 frame_info; // valid, sequence, max history frames, light count
};

// xyz contain ten 8-bit light values. z's high 16 bits contain surface identity;
// w contains receiver motion (raw pass) or history length (temporal resolve).
float unpack_visibility(uint4 values, uint index)
{
    return float((values[index / 4u] >> ((index % 4u) * 8u)) & 255u) / 255.0;
}
void pack_visibility(inout uint4 values, uint index, float value)
{
    uint shift = (index % 4u) * 8u;
    uint encoded = uint(round(saturate(value) * 255.0));
    values[index / 4u] = (values[index / 4u] & ~(255u << shift)) | (encoded << shift);
}

struct ShadowOutput {
    uint4 visibility : SV_Target0;
    float4 surface : SV_Target1;
};
