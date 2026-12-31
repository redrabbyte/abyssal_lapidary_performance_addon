// Marks the pixels whose surface type the fast program doesn't handle (thin, skin, hair, ...): depth 0 there, 1 everywhere else.
// The fast light then leaves them out, and the game's own light shader draws only them.
#ifdef VERTEX
float4 main(uint i : SV_VertexID) : SV_POSITION { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }
#else
#include "common.hlsl"
cbuffer Job : register(b1) { uint2 tiles; uint groups, group; float4 rect; };
Texture2D Material : register(t4);
SamplerState S1_ : register(s1);
void main(float4 pos : SV_POSITION) {
    float2 uv = (pos.xy * rect.zw * float2(2, -2) + float2(-1, 1)) * V[79].xy + V[79].wz;
    uint t = (uint)(Material.SampleLevel(S1_, uv, 0).w * 255 + 0.5) & 15;
    if (t < 2 || t > 9) discard;
}
#endif
