// Bending of moving models: 1dfc4b0617825f71 (8 bones per point), 6923aea68b6892d2 (4 bones, FOUR), 90f080ec91028443 (8 bones and cloth, CLOTH).
// Same result as the game's shaders, about 2.5 times as fast on this chip:
// - Bones are read as raw memory. The game reads them as numbers with a format, which is several times slower here.
// - Bones without weight aren't read (theirs always reads all 8 or 4).
// - The bone list of a point is read with one read (the add-on makes such a view of the game's buffer, skin.h). One read for a position would save
//   another 5%, but Windows doesn't allow such a view of a buffer that is also a vertex buffer.
cbuffer C0 : register(b0) { uint Num, OutAt, InAt, C03; uint C10, WeightAt, WeightStride, ClothAt; };
ByteAddressBuffer Bones : register(t0);
#ifdef CLOTH
Buffer<float> Cloth : register(t1);
#define T1 t2
#define T2 t3
#define T3 t4
#else
#define T1 t1
#define T2 t2
#define T3 t3
#endif
#ifdef FOUR
Buffer<uint2> Weights : register(T1);
#else
Buffer<uint4> Weights : register(T1);
#endif
Buffer<snorm float4> TangIn : register(T2);
Buffer<float> PosIn : register(T3);
RWBuffer<snorm float4> TangOut : register(u0);
RWBuffer<float> PosOut : register(u1);
#define ROW(n) asfloat(Bones.Load4(k + n * 16))
#define ADD(ix, w) { uint k = (ix) * 48; float s = (w) * (1 / 255.0); m0 += s * ROW(0); m1 += s * ROW(1); m2 += s * ROW(2); }
[numthreads(64, 1, 1)]
void main(uint id : SV_DispatchThreadID) {
    if (id >= Num) return;
    uint a = id * (WeightStride >> 2) + WeightAt, in2 = (id + InAt) * 2, in3 = (id + InAt) * 3, out3 = (id + OutAt) * 3, out2 = (id + OutAt) * 2;
#ifdef FOUR
    uint2 e = Weights[a >> 1];
    [branch] if (a & 1) e = uint2(e.y, Weights[(a >> 1) + 1].x);
    uint ia = e.x, wa = e.y;
#else
    uint4 e = Weights[a >> 2];
    [branch] if (a & 3) { uint4 f = Weights[(a >> 2) + 1]; e = (a & 3) == 1 ? uint4(e.yzw, f.x) : (a & 3) == 2 ? uint4(e.zw, f.xy) : uint4(e.w, f.xyz); }
    uint ia = e.x, wa = e.z;
#endif
    uint k = (ia & 255) * 48;
    float s = (wa & 255) * (1 / 255.0);
    float4 m0 = s * ROW(0), m1 = s * ROW(1), m2 = s * ROW(2);
    [branch] if (wa >> 8) {
        ADD(ia >> 8 & 255, wa >> 8 & 255)
        [branch] if (wa >> 16) {
            ADD(ia >> 16 & 255, wa >> 16 & 255)
            [branch] if (wa >> 24) ADD(ia >> 24, wa >> 24)
        }
    }
#ifndef FOUR
    [branch] if (e.w) {
        ADD(e.y & 255, e.w & 255)
        [branch] if (e.w >> 8) {
            ADD(e.y >> 8 & 255, e.w >> 8 & 255)
            [branch] if (e.w >> 16) { ADD(e.y >> 16 & 255, e.w >> 16 & 255) ADD(e.y >> 24, e.w >> 24) }
        }
    }
#endif
    float4 p = float4(PosIn[in3], PosIn[in3 + 1], PosIn[in3 + 2], 1), tx = TangIn[in2], tz = TangIn[in2 + 1];
#ifdef CLOTH
    uint c = (id + ClothAt) * 6;
    p.xyz += float3(Cloth[c], Cloth[c + 1], Cloth[c + 2]);
    tz.xyz = normalize(tz.xyz + float3(Cloth[c + 3], Cloth[c + 4], Cloth[c + 5]));
    tx.xyz = normalize(tx.xyz - dot(tx.xyz, tz.xyz) * tz.xyz);
#endif
    tx.xyz = normalize(float3(dot(m0.xyz, tx.xyz), dot(m1.xyz, tx.xyz), dot(m2.xyz, tx.xyz)));
    tz.xyz = normalize(float3(dot(m0.xyz, tz.xyz), dot(m1.xyz, tz.xyz), dot(m2.xyz, tz.xyz)));
    PosOut[out3] = dot(m0, p); PosOut[out3 + 1] = dot(m1, p); PosOut[out3 + 2] = dot(m2, p);
    TangOut[out2] = tx; TangOut[out2 + 1] = tz;
}
