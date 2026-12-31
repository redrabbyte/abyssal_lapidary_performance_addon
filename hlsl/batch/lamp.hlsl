// A rectangular lamp of the game, included by light.hlsl (LAMPS) and flat.hlsl (ALONE).
cbuffer Lamp : register(b3) { float4 L[16]; };   // position 1/reach^2 | colour, highlight relative to it | axis x, half width | axis y, half height | direction
SamplerState S0_ : register(s0);    // the game's, for the two tables
Texture2D Stretch : register(t0);   // the game's two tables for flat lights
Texture2D Strength : register(t1);
#include "rect.hlsl"
static float ROUGH;
#ifdef ALONE      // flat.hlsl: numbers only, colours come at the end
static float d_, h0_, h1_;
#endif
void lamp() {
    float3 to = L[0].xyz - P_;
    float x = dot(to, to) * L[0].w, y = saturate(1 - x * x), z = dot(L[4].xyz, to), e = y * y;
    [branch] if (e > 0 && z > 0.001) {
        Rect r; r.p = float3(dot(L[2].xyz, to), dot(L[3].xyz, to), z); r.w = L[2].w; r.h = L[3].w;
        float3 n = float3(dot(L[2].xyz, N_), dot(L[3].xyz, N_), dot(L[4].xyz, N_)), f = rectMatt(r);
        float on = above(dot(n, f), f, 0.318310);
        [branch] if (on > 0) {
#ifdef AO
            e *= L[4].w >= 8 ? AO_ : 1;
#endif
#ifdef ALONE
            d_ = e * on;
#else
            D_ += L[1].xyz * (e * on);
#endif
            [branch] if (L[1].w > 0) {
#ifndef ALONE     // fewer steps would do (see below), but then the driver finds no good layout for the big program: 0.5 ms slower
                float3 v = float3(dot(L[2].xyz, P_), dot(L[3].xyz, P_), dot(L[4].xyz, P_)) * -I_;
                const float vv = 1, nv = NV;
#else
                float3 v = -float3(dot(L[2].xyz, P_), dot(L[3].xyz, P_), dot(L[4].xyz, P_));
                float vv = dot(P_, P_), nv = NV * (vv * I_);
#endif
                float2 tu = float2(max(ROUGH, 0.02), sqrt(1 - min(abs(NV) + 1e-5, 1))) * 0.984375 + 0.0078125, am = Strength.SampleLevel(S0_, tu, 0).xy;
                float a = e * L[1].w * rectShine(r, n, v, nv, vv, Stretch.SampleLevel(S0_, tu, 0));
#ifdef ALONE
                h0_ = a * am.x; h1_ = a * am.y;
#else
                a /= A_ * A_;             // light.hlsl multiplies its highlights by this / 2 pi at the end
                H0 += L[1].xyz * (a * am.x);
                H1 += L[1].xyz * (a * am.y);
#endif
            }
        }
    }
}
