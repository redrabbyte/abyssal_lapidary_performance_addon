// All lights of one group, for ordinary surfaces.
#include "common.hlsl"
cbuffer Job : register(b1) { uint2 tiles; uint groups, group; float4 rect; };
cbuffer Slots : register(b2) { float4 K[GROUP_ROWS]; };
SamplerState S1_ : register(s1);
Texture2D Depth : register(t2);
Texture2D Normal : register(t3);
Texture2D Material : register(t4);
Texture2D BaseColor : register(t5);
Texture2D Occlusion : register(t8);
Texture2D<uint4> Channels : register(t10);
#ifdef AO
static float AO_, W_;   // ambient occlusion; its effect on the current light
#define WEIGHT * W_
#define SETW W_ = asuint(K[MASK_ROW].y) & (1u << b) ? AO_ : 1;
#else
#define WEIGHT
#define SETW
#endif

// What the light loop needs to know about the surface: kept as small as possible.
static float3 P_, N_;
static float I_, NV, A_, K1, K2;       // 1/distance to camera, n.v, roughness^2, two parts of the highlight formula
static float3 D_, H0, H1;              // sums: light for the base colour, highlight, grazing part of the highlight

void roundLight(float sinA, float nl, float nv, float vl, out float nh, out float vh) {
    float cosA = sqrt(1 - sinA * sinA), rl = 2 * nl * nv - vl;
    float k = sinA * rsqrt(max(1 - rl * rl, 1e-8));
    float ntr = k * (nv - rl * nl), vtr = k * (2 * nv * nv - 1 - rl * vl);
    float t = sqrt(saturate(1 - nl * nl - nv * nv - vl * vl + 2 * nl * nv * vl)), ntb = k * t, vtb = k * 2 * t * nv;
    float nlv = nl * cosA + nv + ntr, vlp = vl * cosA + 1 + vtr;
    float p = ntb * vlp, q = nlv * vlp, u = vtb * nlv;
    float xn = q * (-0.5 * p + 0.25 * u), xd = p * p + u * (u - 2 * p) + nlv * ((nl * cosA + nv) * vlp * vlp + q * (-0.5 * (vlp + vl * cosA) - 0.5));
    float tw = 2 * xn / (xd * xd + xn * xn), s2 = tw * xd, c2 = 1 - tw * xn;
    float nl2 = nl * cosA + c2 * ntr + s2 * ntb, vl2 = vl * cosA + c2 * vtr + s2 * vtb, i = rsqrt(2 + 2 * vl2);
    nh = rl >= cosA ? 1 : saturate((nl2 + nv) * i);
    vh = rl >= cosA ? abs(nv) : saturate(i + i * vl2);
}
void highlight(float3 C, float vl, float nd, float nl, float el, float sinA, float soft) {
    float a2 = A_ * A_, k1 = K1, k2 = K2, a = A_, nh, vh, num = 1, den;
    if (sinA > 0) roundLight(sinA, nd, NV, vl, nh, vh);
    else { float h = rsqrt(2 + 2 * vl); nh = saturate((nd + NV) * h); vh = saturate(h + h * vl); }
    [branch] if (soft > 0) {
        float o2 = a2; a2 = min(a2 + soft * soft / (vh * 3.6 + 0.4), 1); a = sqrt(a2); num = a2 / o2;
        float nv = min(abs(NV) + 1e-5, 1); k1 = 2 * nv * (1 - a) + a; k2 = nv * a;
    }
    den = nl * k1 + k2;
    if (sinA > 0) { float v1 = a2 * (vh + 0.001); num *= v1; den *= v1 + sinA * (0.75 * a + 0.25 * sinA); }
    float g = 1 - vh, g2 = g * g, q = (nh * a2 - nh) * nh + 1, r = el * num / (q * q * den);
    H0 += C * r;
    H1 += C * (r * g2 * g2 * g);
}
#define START(o) float3 toL = K[o].xyz - P_; float d2 = dot(toL, toL), inv = rsqrt(d2), x = d2 * K[o].w, nd = dot(N_, toL) * inv;
#define CONE(c) { float k0 = saturate(dot(toL, K[c].xyz) * inv + K[c].w); e *= k0 * k0; }
#define PHYS float i2 = inv * inv, m = saturate(1 - x * x), e = m * m * (i2 - i2 * i2);
#define ROUND(d) float w = saturate(K[d].x * inv), kw = max(w + nd, 0), nl = nd < w ? kw * kw * max(K[d].y * d2 * inv, 0.25) : nd;

void plain(uint o, bool spot) {
    START(o) ROUND(o + 2)
    float e = saturate(1 - x);
    if (K[o + 1].w == 0) { float i2 = inv * inv; e = saturate(1 - x * x); e *= e * (i2 - i2 * i2); } else if (K[o + 1].w > 1.5) e *= e;
    if (spot) CONE(o + 3)
    D_ += K[o + 1].xyz * (e * nl WEIGHT);
}
void pointLike(uint o) {
    START(o) PHYS CONE(o + 2)
    e *= nd WEIGHT;
    [branch] if (e > 0) { D_ += K[o + 1].xyz * e; highlight(K[o + 1].xyz, -dot(P_, toL) * (I_ * inv), nd, nd, e * K[o + 1].w, 0, 0); }
}
void roundOne(uint o) {
    START(o) PHYS ROUND(o + 3)
    [branch] if (K[o + 2].w != 1) CONE(o + 2)
    e *= nl WEIGHT;
    [branch] if (e > 0) { D_ += K[o + 1].xyz * e; highlight(K[o + 1].xyz, -dot(P_, toL) * (I_ * inv), nd, nl, e * K[o + 1].w, saturate(inv * K[o + 3].x * (1 - A_)), 0); }
}
void mixed(uint o) {
    START(o) ROUND(o + 3)
    float i2 = inv * inv, y = saturate(1 - x * x), e = K[o + 3].z == 0 ? y * y * (i2 - i2 * i2) : pow(saturate(1 - x), K[o + 3].z);
    [branch] if (K[o + 2].w != 1) CONE(o + 2)
    e *= nl WEIGHT;
    [branch] if (e > 0) { D_ += K[o + 1].xyz * e; [branch] if (K[o + 1].w > 0) highlight(K[o + 1].xyz, -dot(P_, toL) * (I_ * inv), nd, nl, e * K[o + 1].w, saturate(inv * K[o + 3].x * (1 - A_)), saturate(inv * K[o + 3].w)); }
}
void tube(uint o) {
    float3 toL = K[o].xyz - P_, h = K[o + 4].xyz, l0 = toL - h, l1 = toL + h;
    float d2 = dot(toL, toL), x = d2 * K[o].w;
    [branch] if (x >= 1) return;
    float inv = rsqrt(d2), len = K[o + 4].w, i0 = rsqrt(dot(l0, l0)), i1 = rsqrt(dot(l1, l1)), ii = i0 * i1, lc = dot(l0, l1) * ii, near = ii / (lc * 0.5 + 0.5 + ii);
    float nd = 0.5 * (dot(N_, l0) * i0 + dot(N_, l1) * i1), w = sqrt(saturate(K[o + 3].x * K[o + 3].x * near)), kw = max(w + nd, 0), nl = saturate(nd < w ? kw * kw / (4 * w) : nd);
    float m = 1 - x * x, e = (K[o + 3].z == 0 ? m * m * near : pow(1 - x, K[o + 3].z)) * nl WEIGHT;
    [branch] if (K[o + 2].w != 1) CONE(o + 2)
    [branch] if (e > 0) {
        D_ += K[o + 1].xyz * e;
        [branch] if (K[o + 1].w > 0) {
            float3 v = P_ * -I_, rf = 2 * NV * N_ - v, ld = 2 * h;
            float rd = dot(rf, ld);
            float3 ls = l0 + ld * saturate(dot(l0, rf * rd - ld) / (len * len - rd * rd));
            float li = rsqrt(dot(ls, ls)), sinA = max(saturate(li * K[o + 3].x * (1 - A_)), 1e-4), vl = dot(v, ls) * li, nh, vh;
            float a2 = A_ * A_, soft = saturate(li * K[o + 3].w), a = A_, k1 = K1, k2 = K2, num = 1;
            roundLight(sinA, dot(N_, ls) * li, NV, vl, nh, vh);
            [branch] if (soft > 0) { float o2 = a2, nv = min(abs(NV) + 1e-5, 1); a2 = min(a2 + soft * soft / (vh * 3.6 + 0.4), 1); a = sqrt(a2); num = a2 / o2; k1 = 2 * nv * (1 - a) + a; k2 = nv * a; }
            float v1 = vh + 0.001, b2 = a2 + sinA * (0.75 * a + 0.25 * sinA) / v1, q2 = max(1.0001 - lc, 0) / (1 + lc), q1 = sqrt(q2);
            float en = a2 / b2 * sqrt(b2 / (b2 + 0.25 * q1 * (3 * sqrt(b2) + q1) / v1));
            float g = 1 - vh, g2 = g * g, q = (nh * a2 - nh) * nh + 1, r = e * K[o + 1].w * num * en / (q * q * (nl * k1 + k2));
            H0 += K[o + 1].xyz * r;
            H1 += K[o + 1].xyz * (r * g2 * g2 * g);
        }
    }
}
#ifdef LAMPS
#include "lamp.hlsl"
#endif
#define EACH(J, FIRST, N, OFF, R, CALL) [branch] if (m & (((1u << N) - 1) << (FIRST))) { [unroll] for (uint J = 0; J < N; J++) { const uint b = (FIRST) + J; [branch] if (m & (1u << b)) { uint o = (OFF) + J * R; SETW CALL; } } }
#define F0 0
#define O0 0
#ifdef LAMPS
#define IN nointerpolation uint2 bits : LIGHTS
#else
#define IN nointerpolation uint m : LIGHTS
#endif
float4 main(IN, float4 pos : SV_POSITION) : SV_Target {
    float2 sc = pos.xy * rect.zw * float2(2, -2) + float2(-1, 1), uv = sc * V[79].xy + V[79].wz;
#ifdef AO
    AO_ = Occlusion.SampleLevel(S1_, uv, 0).x;
#endif
    float d = Depth.SampleLevel(S1_, uv, 0).x, z = d * V[78].x + V[78].y + 1 / (d * V[78].z - V[78].w);
    sc *= V[31].w >= 1 ? 1 : z;
    P_ = sc.x * V[52].xyz + sc.y * V[53].xyz + z * V[54].xyz + V[55].xyz - V[81].xyz;   // seen from the camera
    N_ = normalize(Normal.SampleLevel(S1_, uv, 0).xyz * 2 - 1);
#ifdef ONCE
    float4 mat = Material.SampleLevel(S1_, uv, 0);
    float rough = max(mat.z, V[270].w);
#else
    float rough = max(Material.SampleLevel(S1_, uv, 0).z, V[270].w);
#endif
    I_ = rsqrt(dot(P_, P_));
    NV = -dot(N_, P_) * I_;
    A_ = rough * rough;
#ifdef LAMPS
    uint m = bits.x; ROUGH = rough;
#endif
    float nv = min(abs(NV) + 1e-5, 1);
    K1 = 2 * nv * (1 - A_) + A_; K2 = nv * A_;
    D_ = H0 = H1 = 0;
    EACH(j0, F0, S0, O0, R0, plain(o, false))
    EACH(j1, F1, S1, O1, R1, plain(o, true))
    EACH(j2, F2, S2, O2, R2, pointLike(o))
    EACH(j3, F3, S3, O3, R3, roundOne(o))
    EACH(j4, F4, S4, O4, R4, mixed(o))
#ifndef NOTUBE
    EACH(j5, F5, S5, O5, R5, tube(o))
#endif
#ifdef LAMPS
    uint ch = Channels.Load(int3(uv * V[152].xy, 0)).x;   // the lamp may light other channels than the group
    if (!(ch & (m >> 28))) D_ = H0 = H1 = 0;
    [branch] if (bits.y & (ch & (uint)L[4].w & 7 ? 1 : 0)) lamp();   // must come last: 0.5 ms slower anywhere else
#endif
#ifndef ONCE
    float4 mat = Material.SampleLevel(S1_, uv, 0);
#endif
    float3 base = BaseColor.SampleLevel(S1_, uv, 0).xyz;
    float3 f0 = lerp(0.08 * mat.y, base, mat.x) * V[158].w + V[158].xyz, albedo = (base - base * mat.x) * V[157].w + V[157].xyz;
    float3 c = albedo * D_ + (f0 * (H0 - H1) + saturate(50 * f0.y) * H1) * (A_ * A_ * (0.5 / 3.141593));
    bool on = (uint)(mat.w * 255 + 0.5) & 15;
#ifndef LAMPS
    on = on && (Channels.Load(int3(uv * V[152].xy, 0)).x & (m >> 28));
#endif
    return on ? float4(c * V[156].z, 0) : 0;
}
