// Sorts the facets of a cut stone from the game's picture into the list that gem.hlsl reads: up to 64 single ones in fixed places, then "none",
// then the pairs that form a groove (marked by double length), then single ones that found no place.
cbuffer Stone : register(b0) { float4 S[9]; };
Texture2D<float4> Facets : register(t0);
RWStructuredBuffer<float4> Out : register(u0);   // 0: single ones, pairs, single ones at the end, not used; from 1 on as F in gem.hlsl
#define NONE 64
#define MORE 65
float4 facet(uint i, uint w) { return Facets.Load(int3(i % w, i / w, 0)); }
[numthreads(1, 1, 1)] void main() {
    uint w = max((uint)S[0].x, 1), n = min((uint)S[0].y, 512), one = 0, two = 0, late = 0, i;
    [loop] for (i = 0; i < n; i++) {
        float4 f = facet(i, w);
        [branch] if (dot(f.xyz, f.xyz) > 2.25 && i + 1 < n) {
            Out[1 + MORE + 2 * two] = 0.5 * f; Out[2 + MORE + 2 * two] = 0.5 * facet(i + 1, w); two++; i++;
        } else [branch] if (one < 64) Out[1 + one++] = f;
    }
    uint seen = 0;
    [branch] if (one == 64) [loop] for (i = 0; i < n; i++) {
        float4 f = facet(i, w);
        [branch] if (dot(f.xyz, f.xyz) > 2.25 && i + 1 < n) i++;
        else [branch] if (++seen > 64) Out[1 + MORE + 2 * two + late++] = f;
    }
    [loop] for (i = one; i < 64; i++) Out[1 + i] = float4(0, 0, 0, 1);
    Out[1 + NONE] = float4(1, 1, 0, 0);
    Out[0] = asfloat(uint4(one, two, late, 0));
}
