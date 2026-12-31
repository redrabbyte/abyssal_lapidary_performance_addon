// For every 16x16 pixel tile: one bit per light that can reach the surfaces in it, for each group.
// The lighting channels of the group are added in bits 28 to 30.
#include "common.hlsl"
cbuffer Job : register(b1) { uint2 tiles; uint groups, group; float4 rect; };
StructuredBuffer<Bound> Bounds : register(t0);
StructuredBuffer<uint> Used : register(t1);
Texture2D Depth : register(t2);
Texture2D Material : register(t4);
RWStructuredBuffer<uint> Out : register(u0);
RWStructuredBuffer<uint> Special : register(u1);
SamplerState S1_ : register(s1);
float3 place(float2 px, float z) {
    float2 s = px * rect.zw * float2(2, -2) + float2(-1, 1);
    s *= V[31].w >= 1 ? 1 : z;
    return s.x * V[52].xyz + s.y * V[53].xyz + z * V[54].xyz + V[55].xyz;
}
float lin(float d) { return d * V[78].x + V[78].y + 1 / (d * V[78].z - V[78].w); }
[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= tiles)) return;
    float2 o = id.xy * TILE;
    float4 dl = 1e30, dh = 0;
    // depth range of the tile, 4 pixels per read
    [loop] for (uint y = 1; y < TILE; y += 2) [unroll] for (uint x = 1; x < TILE; x += 2) {
        float2 at = min(o + float2(x, y), rect.xy - 1) * rect.zw * (V[79].xy * float2(2, -2)) + (V[79].wz + V[79].xy * float2(-1, 1));
        float4 g = Depth.GatherRed(S1_, at);
        dl = min(dl, g); dh = max(dh, g);
    }
    float z0 = lin(max(max(dh.x, dh.y), max(dh.z, dh.w))), z1 = lin(min(min(dl.x, dl.y), min(dl.z, dl.w)));
    float3 lo = 1e30, hi = -1e30;
    float2 e2 = min(o + TILE, rect.xy);
    [unroll] for (uint q = 0; q < 8; q++) { float3 p = place(float2(q & 1 ? e2.x : o.x, q & 2 ? e2.y : o.y), q & 4 ? z1 : z0); lo = min(lo, p); hi = max(hi, p); }
    float3 c = 0.5 * (lo + hi), e = 0.5 * (hi - lo);
    float r = length(e);
    static const uint first[6] = { 0, F1, F2, F3, F4, F5 };
    // a few samples of the surface type: thin, skin, hair, ... are not handled by the fast program
    float2 uvm = (o + TILE * 0.5) * rect.zw * (V[79].xy * float2(2, -2)) + (V[79].wz + V[79].xy * float2(-1, 1));
    uint4 ty = (uint4)(Material.GatherAlpha(S1_, uvm) * 255 + 0.5) & 15;
    if (any(ty > 1 && ty < 10)) Special[0] = 1;
    uint at = id.y * tiles.x + id.x, all = tiles.x * tiles.y, flats = Used[U_FLATS];
    for (uint gr = 0; gr <= groups; gr++) {   // the last one: rectangular lamps
        bool flat = gr == groups;
        uint m = 0, u = flat ? flats : Used[gr];
        [branch] if (u) for (uint t = 0; t < (flat ? 1u : 6u); t++) {
            uint n = (u >> (4 * t)) & 15;
            for (uint i = 0; i < n; i++) {
                uint s = first[t] + i;
                Bound b = Bounds[gr * 32 + s];
                float3 g = max(abs(b.a.xyz - c) - e, 0);
                bool hit = dot(g, g) * b.a.w < 1;
                [branch] if (hit && b.flat) hit = dot(b.a.xyz - c, b.c.xyz) + dot(abs(b.c.xyz), e) > 0;   // some of it on the lit side
                [branch] if (hit && b.k.x > 0) {
                    float3 v = c - b.a.xyz, dir = normalize(b.c.xyz);
                    float along = -dot(v, dir), side = sqrt(max(dot(v, v) - along * along, 0));
                    hit = b.k.x * side - b.k.y * along < r;
                }
                if (hit) m |= 1u << s;
            }
        }
        [branch] if (flat) for (uint k = m; k; k &= k - 1) InterlockedAdd(Special[4 + firstbitlow(k)], 1);   // how many tiles each lamp reaches
        Out[gr * all + at] = m && !flat ? m | (u >> 24) << 28 : m;   // lamps have their channels among their settings
    }
}
