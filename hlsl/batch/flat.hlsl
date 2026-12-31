// One rectangular lamp on its own, on the tiles it reaches.
#include "common.hlsl"
cbuffer Job : register(b1) { uint2 tiles; uint groups, group; float4 rect; };
SamplerState S1_ : register(s1);
Texture2D Depth : register(t2);
Texture2D Normal : register(t3);
Texture2D Material : register(t4);
Texture2D BaseColor : register(t5);
Texture2D Occlusion : register(t8);
Texture2D<uint4> Channels : register(t10);
#ifdef AO
static float AO_;
#endif
static float3 P_, N_;                  // as in light.hlsl
static float I_, NV;
#define ALONE
#include "lamp.hlsl"
float4 main(nointerpolation uint2 bits : LIGHTS, float4 pos : SV_POSITION) : SV_Target {
    float2 sc = pos.xy * rect.zw * float2(2, -2) + float2(-1, 1), uv = sc * V[79].xy + V[79].wz;
#ifdef AO
    AO_ = Occlusion.SampleLevel(S1_, uv, 0).x;
#endif
    float d = Depth.SampleLevel(S1_, uv, 0).x, z = d * V[78].x + V[78].y + 1 / (d * V[78].z - V[78].w);
    sc *= V[31].w >= 1 ? 1 : z;
    P_ = sc.x * V[52].xyz + sc.y * V[53].xyz + z * V[54].xyz + V[55].xyz - V[81].xyz;
    float4 mat = Material.SampleLevel(S1_, uv, 0);
    bool on = (uint)(mat.w * 255 + 0.5) & 15;
    on = on && (Channels.Load(int3(uv * V[152].xy, 0)).x & (uint)L[4].w & 7);
    N_ = normalize(Normal.SampleLevel(S1_, uv, 0).xyz * 2 - 1);
    I_ = rsqrt(dot(P_, P_));
    NV = -dot(N_, P_) * I_;
    ROUGH = mat.z;
    d_ = h0_ = h1_ = 0;
    [branch] if (on) lamp();
    float3 base = BaseColor.SampleLevel(S1_, uv, 0).xyz;
    float3 f0 = lerp(0.08 * mat.y, base, mat.x) * V[158].w + V[158].xyz, albedo = (base - base * mat.x) * V[157].w + V[157].xyz;
    return float4((albedo * d_ + f0 * ((h0_ - h1_) * 0.159155) + saturate(50 * f0) * (h1_ * 0.159155)) * (L[1].xyz * V[156].z), 0);
}
