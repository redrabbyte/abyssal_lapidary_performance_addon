// Cut stones: follows a ray for red, green and blue through the stone, from facet to facet, like the game's pixel shader. Its instructions come in through #include "game/..." (see recipes.h):
// place and directions, how the light bends, what leaves at a facet, colour, haze and the reflection on the outside.
// Ours is the way through the stone (way.hlsl): the facets are read from constants, sorted by facets.hlsl, and the light is added up from the first facet on instead of from the last one back.
// So no scratch memory is needed, a ray can end when nothing visible is left of it, and the surroundings are only looked up where light leaves.
#define CUT 0.002                       // part of the light below which a ray ends
#define PR                              // nothing has to be exact to the last bit here
#define NO_t1
#include "game/declarations"
#define NONE 64
#define MORE 65
cbuffer Facets : register(b2) { uint4 N; float4 F[MORE + 514]; };   // N: single facets in the first 64 places, pairs, more single ones after the pairs
// Nearest facet from p in direction d. Its distance is b / a; the smallest is found without dividing. b below 0: the point lies outside of this facet (the facets are rounded), it doesn't count.
#define TEST(I) { float a = dot(d, F[I].xyz), b = F[I].w - dot(p, F[I].xyz); if (b >= 0 && b * den < num * a) { num = b; den = a; k = I; } }
#define TEST8(I) TEST(I) TEST(I + 1) TEST(I + 2) TEST(I + 3) TEST(I + 4) TEST(I + 5) TEST(I + 6) TEST(I + 7)
float4 next(float3 p, float3 d) {       // normal of the facet, distance
    float num = 1e6, den = 1; uint k = NONE;
    TEST8(0)
    [branch] if (N.x > 8) { TEST8(8)
    [branch] if (N.x > 16) { TEST8(16)
    [branch] if (N.x > 24) { TEST8(24)
    [branch] if (N.x > 32) { TEST8(32)
    [branch] if (N.x > 40) { TEST8(40)
    [branch] if (N.x > 48) { TEST8(48)
    [branch] if (N.x > 56) { TEST8(56) } } } } } } }
    [branch] if (N.z) { [loop] for (uint i = MORE + 2 * N.y; i < MORE + 2 * N.y + N.z; i++) TEST(i) }   // more than 64
    float t = num / den;
    [branch] if (N.y) {                 // grooves: the stone ends where the ray is outside of both facets
        [loop] for (uint j = MORE; j < MORE + 2 * N.y; j += 2) {
            float4 A = F[j], B = F[j + 1]; float2 a = float2(dot(d, A.xyz), dot(d, B.xyz)), b = float2(A.w - dot(p, A.xyz), B.w - dot(p, B.xyz)), u = a > 0 && b >= 0 ? b / a : -1;
            if (u.x >= 0 && u.x < t && dot(p + u.x * d, B.xyz) >= B.w - 0.0001) { t = u.x; k = j; }
            if (u.y >= 0 && u.y < t && dot(p + u.y * d, A.xyz) >= A.w - 0.0001) { t = u.y; k = j + 1; }
        }
    }
    return float4(F[k].xyz, t);
}
void main(centroid float4 v0 : TEXCOORD10, centroid float4 v1 : TEXCOORD11, nointerpolation uint v2 : PRIMITIVE_ID, float3 v3 : TEXCOORD9, float4 v4 : SV_Position,
#include "game/outputs"
) {
#include "game/registers"
    float3 light;
#include "game/0-133"
    const bool cloudy = asfloat(D_126) > 0 && asfloat(D_109) > 0 && K_127_1.z > 0;                      // light is scattered on the way
    // The stone's colour over a distance needs only its strongest and its weakest part, and where the ray's colour lies between them.
    const float3 part = asfloat(D_115), hue = D_121 ? asfloat(D_124) : 0;
    const float2 fade = 0.01 * asfloat(D_109) * asfloat(D_127).x * float2(max(part.x, max(part.y, part.z)), min(part.x, min(part.y, part.z)));
#include "game/shift 0"
#define LIGHT light.x
#define HUE hue.x
#include "ray.hlsl"
#include "game/403-429"
#include "game/shift 296"
#undef LIGHT
#define LIGHT light.y
#undef HUE
#define HUE hue.y
#include "ray.hlsl"
#include "game/699-732"
#include "game/shift 599"
#undef LIGHT
#define LIGHT light.z
#undef HUE
#define HUE hue.z
#define LAST                            // the third time, the game's code has one instruction more in the middle
#include "ray.hlsl"
    D_1007 = asuint(light);
#include "game/1008-1070"
    [branch] if (asfloat(D_125) > 0) {  // haze
#include "game/1071-1093"
    } else D_1093 = 0;
    [branch] if (asfloat(D_106) > 0) {  // a surface that isn't polished
#include "game/1094-1139"
    } else D_1139 = D_40;
#include "game/1140-1155,1202-1207"
}
