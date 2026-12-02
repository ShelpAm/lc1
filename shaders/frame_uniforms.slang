import lights;

// Matches CameraData, ObjectData and LightsData in render-data.hpp.
struct CameraData {
    float4x4 view;
    float4x4 proj;
    float4 position;
    float4 fog_radiance;
    float4 fog_distances;
};

struct ObjectData {
    float4x4 model;
    float4x4 normal_transform;
};

struct LightsData {
    uint count;
    Light lights[10];
};
