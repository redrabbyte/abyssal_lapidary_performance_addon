// Copies of the merged draws one behind the other: entry at[i] of the placed copies (place.hlsl, 80 bytes each) becomes entry i. For merge.h.
cbuffer L : register(b0) { uint4 num; uint4 at[256]; };
RWByteAddressBuffer from : register(u0); RWByteAddressBuffer to : register(u1);
[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {
    uint i = id.x; if (i >= num.x) return;
    uint a = at[i >> 2][i & 3] * 80, b = i * 80;
    [unroll] for (uint k = 0; k < 80; k += 16) to.Store4(b + k, from.Load4(a + k));
}
