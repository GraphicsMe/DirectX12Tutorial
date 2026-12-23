cbuffer Params : register(b0) { uint CandidateCount; };
ByteAddressBuffer Args : register(t0);
StructuredBuffer<uint> Tickets : register(t1);
RWStructuredBuffer<uint> VisibleInstanceIDs : register(u0);

[numthreads(64, 1, 1)]
void Scatter(uint3 tid : SV_DispatchThreadID)
{
    uint id = tid.x;
    if (id >= CandidateCount) return;
    uint ticket = Tickets[id];
    if (ticket == 0xffffffff) return;

    uint lod = ticket >> 30;
    uint rank = ticket & 0x3fffffff;
    uint batchOffset = Args.Load(28 * lod);
    VisibleInstanceIDs[batchOffset + rank] = id;
}
