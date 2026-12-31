// Reflections and sky light for ordinary surfaces: the game's own pass (its instructions come in through #include "game/...", see recipes.h) with everything fixed that is the same for the whole
// picture, so that the compiler drops the parts for skin, hair, clear coat, cloth, eyes, leaves and directional highlights. The add-on lets the game's own shader draw surfaces of those types (reflect.h).
// Ours is what makes it quick on this chip: how cube pictures are read, what is worked out per corner instead of per pixel, and the ways round the probes.
// PICAO: ambient occlusion is a real picture; PICSSR: screen reflections are a real picture. Otherwise 1x1 placeholders, read once per corner.
#include "game/declarations"
cbuffer Sh : register(b5) { float4 SH[8]; };         // the sky's diffuse light, copied from the game's list t0
SamplerState s7 : register(s7);                      // like the game's for cube pictures, but without blending between sizes
#define PR                                           // nothing has to be exact to the last bit here
#ifdef VERTEX
void main(uint i : SV_VertexID, out float4 pos : SV_Position, out noperspective float3 ray : RAY, out noperspective float2 uv : UV, out nointerpolation float4 ssr : SSR, out nointerpolation float ao : AO) {
    float2 s = float2(i == 1 ? 3 : -1, i == 2 ? -3 : 1);
    pos = float4(s, 0.5, 1);                         // 0.5: between the two values of the picture that marks special surfaces
#include "game/registers"
    float4 v0 = float4((s * float2(0.5, -0.5) + 0.5) / K_2_2.zw + K_1_2.xy, 0, 1);      // this corner in pixels
#include "game/0-5"
    D_11 = asuint(1.0);                              // a point one unit away: its place without the camera's is the direction
#include "game/358-366"
    ray = asfloat(D_366) - K_366_2.xyz; uv = asfloat(D_0);
    ssr = t13.Load(int3(0, 0, 0)); ao = t14.Load(int3(0, 0, 0)).x;
}
#else
// Blending between two sizes of a cube picture is very slow on this chip (0.4 ms for the screen); two plain reads blended here are not.
float4 cube(TextureCube<float4> t, float3 c, float l) { l = max(l, 0); float f = floor(l); return lerp(t.SampleLevel(s7, c, f), t.SampleLevel(s7, c, f + 1), l - f); }
float4 cubes(TextureCubeArray<float4> t, float4 c, float l) { l = max(l, 0); float f = floor(l); return lerp(t.SampleLevel(s7, c, f), t.SampleLevel(s7, c, f + 1), l - f); }
#define t0_lds(i) asuint(SH[(uint)(i)])
#define t1_sl(s, c, l) cube(t1, c, l)
#define t2_sl(s, c, l) cube(t2, c, l)
#define t3_sl(s, c, l) cubes(t3, c, l)
#ifdef PICSSR
#define t13_s(s, c) t13.SampleLevel(s, c, 0)
#else
#define t13_s(s, c) ssr0
#endif
#ifndef PICAO
#define t14_sl(s, c, l) ao0.xxxx
#endif
float4 main(float4 v0 : SV_Position, noperspective float3 ray : RAY, noperspective float2 uv : UV, nointerpolation float4 ssr0 : SSR, nointerpolation float ao0 : AO) : SV_Target {
    float4 o0;
#include "game/registers"
    D_0 = asuint(uv);
#include "game/12-14,22-25"
    uint type = D_25; D_25 = 1;                      // an ordinary surface
#include "game/26-44"
    D_47 = 0;                                        // no test view
#include "game/48-316,318-322"
    D_328 = 0;                                       // no directional highlights
#include "game/329-357"
    D_371 = asuint(normalize(ray)); D_395 = D_40;
#include "game/396-414"
    D_420 = asuint(1.0);
#ifndef PICAO
    [branch] if (ao0 < 1)                            // at 1 the result is always 1
#endif
    {
#include "game/415-420"
    }
#include "game/421"
    uint probes = asuint(K_437_2.z);
    [branch] if (probes) {                           // which ones reach this part of the picture
        uint4 keep = r0; D_0 = asuint(uv);
#include "game/6-11"
        r0 = keep;
#include "game/1,422-439"
        D_366 = asuint(ray * asfloat(D_11) + K_366_2.xyz);
    }
#include "game/440-450"
    [branch] if (probes) {
        [branch] if (D_437) {
#include "game/451-509"
        }
    }
#include "game/510-690"
    return type == 0 ? 0 : float4(o0.xyz, 0);
}
#endif
