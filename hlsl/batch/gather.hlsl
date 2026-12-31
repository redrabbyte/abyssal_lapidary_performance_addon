// Copies up to 12 light settings from the game's constant buffers into the fixed places of the groups.
#define NOVIEW
#include "common.hlsl"
cbuffer View : register(b13) { float4 V[317]; };
Texture2D Occlusion : register(t8);     // both are 1x1 placeholders when this program is used
Texture2D ShadowMask : register(t9);
#define LB(i) cbuffer L##i : register(b##i) { float4 l##i[10]; };
LB(1) LB(2) LB(3) LB(4) LB(5) LB(6) LB(7) LB(8) LB(9) LB(10) LB(11) LB(12)
cbuffer Job : register(b0) { uint base, count, groups, ao, flats; };   // flats: one bit per light that is a rectangle (another layout)  // ao: ambient occlusion is a real picture, read per pixel
RWStructuredBuffer<float4> Rows : register(u0);
RWStructuredBuffer<uint> Used : register(u1);
RWStructuredBuffer<Bound> Bounds : register(u2);
static uint used[GROUPS], lost, odd, flatOdd, nFlat;   // see common.hlsl; lights without a place; lights with static shadows
static float open_, shaded_;
static uint aoMask[GROUPS];
static const uint n[6] = { S0, S1, S2, S3, S4, S5 }, first[6] = { 0, F1, F2, F3, F4, F5 }, row[6] = { 0, O1, O2, O3, O4, O5 }, len[6] = { R0, R1, R2, R3, R4, R5 };
// Rectangles: position 1/reach^2 | colour, highlight relative to it | axis x, half width | axis y, half height | direction, channels.
void putFlat(float4 l[10]) {
    uint ch = asuint(l[2].w) & 7;
    if (!ch) return;
    if (any(l[0] != 0) || (asuint(l[2].z) > 1 && l[1].z != 0) || l[9].x > 0.035 || l[4].w != 0) flatOdd++;   // static or contact shadows, barn doors, other falloff: reported
    if (nFlat >= FLATS) { flatOdd++; return; }
    float diff = max(l[6].x * 0.318310, 1e-9);   // the program works with half light vectors
    uint o = groups * GROUP_ROWS + nFlat * FLAT_R;
    Rows[o] = float4(l[3].xyz - V[81].xyz, l[3].w * l[3].w);
    Rows[o + 1] = float4(l[4].xyz * diff * (asuint(l[2].z) ? shaded_ : open_), l[5].w * (2 * 6.283185) / diff);
    Rows[o + 2] = float4(cross(l[7].xyz, l[5].xyz), l[7].w);
    Rows[o + 3] = float4(l[7].xyz, l[8].w);
    Rows[o + 4] = float4(l[5].xyz, ch + (asuint(l[2].z) ? 0 : 8));   // lighting channels, + 8: uses ambient occlusion
    Bound q; q.a = float4(l[3].xyz, l[3].w * l[3].w); q.c = float4(l[5].xyz, 0); q.k = float2(0, 1); q.channels = ch; q.flat = 1;
    Bounds[groups * 32 + nFlat++] = q;
}
void put(uint i, float4 l[10]) {
    if (i >= count) return;
    if (flats & (1u << i)) { putFlat(l); return; }
    bool spot = l[8].x > -2, sized = l[7].w > 0, plainFall = l[4].w == 0 || l[4].w == 1 || l[4].w == 2;
    float hl = l[5].w, diff = max(l[6].x * 0.318310, 1e-9), size = l[7].w + 1e-3, ca = spot ? clamp(l[8].x, -1, 1) : -1;
    float4 a = float4(l[3].xyz, l[3].w * l[3].w), b = float4(l[4].xyz * diff, hl / diff), c = spot ? float4(l[5].xyz * l[8].y, -l[8].x * l[8].y) : float4(0, 0, 0, 1);
    float4 d = float4(size, 0.25 / size, l[4].w, l[8].z);
    uint t = l[8].w > 0 ? 5 : hl <= 0 && plainFall ? (spot ? 1 : 0) : l[4].w == 0 && l[8].z <= 0 ? (sized ? 3 : 2) : 4;
    if (any(l[0] != 0)) odd++;   // static shadows: reported
    uint g = 0, ch = asuint(l[2].w) & 7;
    if (!ch) return;   // touches nothing
    bool found = false;
    [loop] for (uint tryType = 0; tryType < 3 && !found; tryType++) {
        [loop] for (g = 0; g < groups; g++) if (((used[g] >> (4 * t)) & 15) < n[t] && (!used[g] || (used[g] >> 24) == ch)) { found = true; break; }   // a group has one set of lighting channels
        if (!found) t = t < 2 ? 4 : t == 2 ? 3 : t == 3 ? 4 : t;   // a more general type can take over
    }
    if (!found) { lost++; return; }
    b.xyz *= asuint(l[2].z) ? shaded_ : open_;
    uint k = (used[g] >> (4 * t)) & 15, o = g * GROUP_ROWS + row[t] + k * len[t], s = g * 32 + first[t] + k;
    Rows[o] = float4(a.xyz - V[81].xyz, a.w);
    if (t == 0) { Rows[o + 1] = float4(b.xyz, d.z); Rows[o + 2] = d; }
    else if (t == 1) { Rows[o + 1] = float4(b.xyz, d.z); Rows[o + 2] = d; Rows[o + 3] = c; }
    else if (t == 2) { Rows[o + 1] = b; Rows[o + 2] = c; }
    else if (t < 5) { Rows[o + 1] = b; Rows[o + 2] = c; Rows[o + 3] = d; }
    else { Rows[o + 1] = b; Rows[o + 2] = c; Rows[o + 3] = d; Rows[o + 4] = float4(l[7].xyz * l[8].w * 0.5, l[8].w); }
    used[g] = (used[g] + (1u << (4 * t))) & 0xffffff | ch << 24;
    if (!asuint(l[2].z)) aoMask[g] |= 1u << (first[t] + k);
    Bound q; q.a = a; q.c = c; q.k = float2(ca, sqrt(saturate(1 - ca * ca))); q.channels = ch; q.flat = 0;
    Bounds[s] = q;
}
[numthreads(1, 1, 1)] void main() {
    uint c;
    lost = base ? Used[U_LOST] : 0; odd = base ? Used[U_ODD] : 0; flatOdd = base ? Used[U_FLATODD] : 0; nFlat = base ? Used[U_FLATS] : 0;
    [loop] for (c = 0; c < groups; c++) { used[c] = base ? Used[c] : 0; aoMask[c] = base && ao ? asuint(Rows[c * GROUP_ROWS + MASK_ROW].y) : 0; }
    open_ = ao ? 1 : Occlusion.Load(int3(0, 0, 0)).x; shaded_ = ShadowMask.Load(int3(0, 0, 0)).z; shaded_ *= shaded_;
    put(0, l1); put(1, l2); put(2, l3); put(3, l4); put(4, l5); put(5, l6); put(6, l7); put(7, l8); put(8, l9); put(9, l10); put(10, l11); put(11, l12);
    [loop] for (c = 0; c < groups; c++) { Used[c] = used[c]; if (ao) Rows[c * GROUP_ROWS + MASK_ROW] = float4(0, asfloat(aoMask[c]), 0, 0); }
    Used[U_LOST] = lost; Used[U_ODD] = odd; Used[U_FLATODD] = flatOdd; Used[U_FLATS] = nFlat;
}
