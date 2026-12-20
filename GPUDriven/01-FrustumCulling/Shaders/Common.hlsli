struct InstanceData
{
    float4 PositionScale;
    float4 Bounds; // xyz = world center, w = radius
    float4 Tint;
};

StructuredBuffer<InstanceData> Instances : register(t0);
