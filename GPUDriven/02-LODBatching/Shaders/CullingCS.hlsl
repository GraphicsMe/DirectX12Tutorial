#include "Common.hlsli"

cbuffer Culling : register(b0)
{
    float4 Planes[6];
    float4 EyeNear;       // xyz = culling eye, w = near plane
    float4 ForwardScale;  // xyz = unit forward, w = height / tan(fovY/2)
    uint CandidateCount;
    uint EnableCulling;
    uint ForcedLOD;       // 3 = automatic
    float HighPx;
    float MediumPx;
};

RWByteAddressBuffer IndirectArgs : register(u0);
RWStructuredBuffer<uint> Output : register(u1);

static const uint Stride = 28;     // batchOffset, lod, DRAW_INDEXED
static const uint CountByte = 12;
static const uint Invalid = 0xffffffff;

uint SelectLOD(float4 sphere)
{
    if (EnableCulling)
    {
        [unroll]
        for (uint i = 0; i < 6; ++i)
        {
            if (dot(Planes[i], float4(sphere.xyz, 1)) < -sphere.w)
                return Invalid;
        }
    }
    if (ForcedLOD < 3) return ForcedLOD;
    float z = dot(sphere.xyz - EyeNear.xyz, ForwardScale.xyz);
    if (z <= EyeNear.w + sphere.w) return 0;
    float diameter = sphere.w * ForwardScale.w / z;
    return diameter >= HighPx ? 0 : (diameter >= MediumPx ? 1 : 2);
}

uint Reserve(uint lod)
{
    uint rank;
    IndirectArgs.InterlockedAdd(Stride * lod + CountByte, 1, rank);
    return rank;
}

[numthreads(64, 1, 1)]
void Fixed(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    if (id >= CandidateCount) return;
    uint lod = SelectLOD(Instances[id].Bounds);
    if (lod == Invalid) return;
    uint rank = Reserve(lod);
    Output[lod * CandidateCount + rank] = id;
}

[numthreads(64, 1, 1)]
void Count(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    if (id >= CandidateCount) return;
    uint lod = SelectLOD(Instances[id].Bounds);
    uint ticket = Invalid;
    if (lod != Invalid)
        ticket = (lod << 30) | Reserve(lod);
    Output[id] = ticket; // overwrite last frame's tickets even for culled IDs
}

// Three bins only. The last count determines the end, not a start offset.
[numthreads(1, 1, 1)]
void Prefix()
{
    uint c0 = IndirectArgs.Load(CountByte);
    uint c1 = IndirectArgs.Load(Stride + CountByte);
    IndirectArgs.Store(0, 0);
    IndirectArgs.Store(Stride, c0);
    IndirectArgs.Store(Stride * 2, c0 + c1);
}
