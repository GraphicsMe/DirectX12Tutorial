#include "Common.hlsli"

cbuffer Culling : register(b0)
{
    float4 Planes[6];
    uint CandidateCount;
    uint EnableCulling;
};

RWStructuredBuffer<uint> VisibleInstanceIDs : register(u0);
RWByteAddressBuffer IndirectArgs : register(u1);

bool Outside(float4 sphere)
{
    [unroll]
    for (uint i = 0; i < 6; ++i)
    {
        float d = dot(Planes[i], float4(sphere.xyz, 1));
        if (d < -sphere.w) return true;
    }
    return false;
}

[numthreads(64, 1, 1)]
void Cull(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    if (id >= CandidateCount) return;
    if (EnableCulling && Outside(Instances[id].Bounds)) return;

    // One slot per candidate at most. Byte 4 = InstanceCount.
    uint slot;
    IndirectArgs.InterlockedAdd(4, 1, slot);
    VisibleInstanceIDs[slot] = id;
}
