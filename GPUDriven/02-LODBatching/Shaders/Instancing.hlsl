#include "Common.hlsli"

StructuredBuffer<uint> VisibleInstanceIDs : register(t1);
cbuffer View : register(b0)
{
    row_major float4x4 ViewProjection;
    row_major float4x4 ClipToWorld;
    float4 Eye;
    uint3 Markers; // one distinct vertex index per LOD
    uint Frame;
    uint ColorByLOD;
};

cbuffer Batch : register(b1)
{
    uint BatchOffset;
    uint LOD;
};

struct VertexOut
{
    float4 position : SV_Position;
    float3 color : COLOR;
    float3 world : TEXCOORD;
};

VertexOut TransformTree(float3 position, float3 color, InstanceData tree)
{
    float3 world = position * tree.PositionScale.w + tree.PositionScale.xyz;
    VertexOut o;
    o.position = mul(float4(world, 1), ViewProjection);
    o.world = world;
    o.color = color * tree.Tint.rgb;
    if (ColorByLOD)
    {
        float3 tint = LOD == 0 ? float3(.10,.70,.42) :
                     (LOD == 1 ? float3(1,.53,.10) : float3(.20,.42,.97));
        o.color = tint * (.55 + .65 * color.g);
    }
    return o;
}

VertexOut TreeVS(float3 position : POSITION, float3 color : COLOR,
                 uint drawInstanceID : SV_InstanceID)
{
    uint id = VisibleInstanceIDs[BatchOffset + drawInstanceID];
    InstanceData tree = Instances[id];
    return TransformTree(position, color, tree);
}

// Test only. A frame tag detects stale writes without clearing the trace.
RWStructuredBuffer<uint4> Trace : register(u0);
VertexOut TraceVS(float3 position : POSITION, float3 color : COLOR,
                  uint localID : SV_InstanceID, uint vertex : SV_VertexID)
{
    uint slot = BatchOffset + localID;
    uint id = VisibleInstanceIDs[slot];
    InstanceData tree = Instances[id];
    if (any(vertex == Markers))
    {
        uint model = vertex == Markers.x ? 0 : (vertex == Markers.y ? 1 : 2);
        uint tag = (Frame << 24) | (model << 22) | (LOD << 20) | id;
        Trace[slot] = uint4(asuint(tree.PositionScale.xyz), tag);
    }
    return TransformTree(position, color, tree);
}

static const float3 Haze = float3(0.88, 0.92, 0.84);
float3 Fog(float3 c, float distance)
{
    return lerp(c, Haze, 1 - exp(-0.00012 * distance * distance));
}

float4 TreePS(VertexOut i) : SV_Target
{
    if (ColorByLOD) return float4(i.color, 1);
    return float4(Fog(i.color, length(i.world - Eye.xyz) * Eye.w), 1);
}

// A procedural backdrop, separate from the indexed tree draws.
VertexOut SkyVS(uint id : SV_VertexID)
{
    float2 p = float2(id == 2 ? 3 : -1, id == 1 ? 3 : -1);
    VertexOut o;
    o.position = float4(p, 1, 1);
    float4 world = mul(o.position, ClipToWorld);
    o.world = world.xyz / world.w;
    o.color = 0;
    return o;
}

float4 SkyPS(VertexOut i) : SV_Target
{
    float3 ray = normalize(i.world - Eye.xyz);
    float3 sky = lerp(Haze, float3(.32,.66,.83), saturate(ray.y * 2.1));
    float sun = saturate(dot(ray, normalize(float3(-.45,.28,1))));
    sky += float3(.34,.24,.10) * pow(sun, 26);
    float a = atan2(ray.x, ray.z);
    [unroll] for (int k = 0; k < 3; ++k)
    {
        float h = .085 - .031*k + .024*sin(a*13 + k*2) + .012*cos(a*33+k) + .004*sin(a*80);
        if (ray.y < h) sky = lerp(float3(.48,.65,.66), Haze, .72-.17*k);
    }
    if (ray.y >= 0) return float4(sky, 1);

    float t = -Eye.y / ray.y;
    float2 p = Eye.xz + ray.xz*t;
    float2 footprint = max(fwidth(p/4), .0001);
    float2 grid = abs(frac(p/4 + .5) - .5) / footprint;
    float gridLine = 1 - saturate(min(grid.x, grid.y));
    // Fade the four-unit grid before distant cells become subpixel.
    float gridFade = 1 - smoothstep(.15, .55, max(footprint.x, footprint.y));
    float3 grass = float3(.65,.75,.51) + gridLine * gridFade * .065;
    return float4(Fog(grass, t*Eye.w), 1);
}
