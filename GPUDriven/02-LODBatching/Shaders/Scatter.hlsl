#include "BatchLayout.hlsli"

cbuffer Params : register(b0) { uint CandidateCount; };
StructuredBuffer<uint> Tickets : register(t0);
RWByteAddressBuffer IndirectArgs : register(u0);
RWStructuredBuffer<uint> VisibleInstanceIDs : register(u1);

[numthreads(64, 1, 1)]
void Scatter(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    if (id >= CandidateCount) return;

    // Thread 0 publishes offsets for ExecuteIndirect even if tree 0 was culled.
    // No thread in this dispatch reads the offsets being written.
    if (id == 0)
    {
        uint c0 = IndirectArgs.Load(CountByte);
        uint c1 = IndirectArgs.Load(Stride + CountByte);
        IndirectArgs.Store(0, 0);
        IndirectArgs.Store(Stride, c0);
        IndirectArgs.Store(2 * Stride, c0 + c1);
    }

    uint ticket = Tickets[id];
    if (ticket == Invalid) return;

    uint lod = ticket >> 30;
    uint rank = ticket & 0x3fffffff;
    uint batchOffset = 0;
    if (lod >= 1) batchOffset = IndirectArgs.Load(CountByte);
    if (lod == 2) batchOffset += IndirectArgs.Load(Stride + CountByte);
    VisibleInstanceIDs[batchOffset + rank] = id;
}
