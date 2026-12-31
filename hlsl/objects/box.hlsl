// The box round an object, placed like the object, to test whether any of it can be seen.
cbuffer V : register(b0) { float4 cb0[146]; };
cbuffer B : register(b13) { float4 lo, hi; };
float4 main(float4 x : INST0, float4 y : INST1, float4 z : INST2, float4 t : INST3, uint id : SV_VertexID) : SV_Position {
    static const uint c[36] = { 0,1,2,2,1,3, 4,6,5,5,6,7, 0,4,1,1,4,5, 2,3,6,6,3,7, 0,2,4,4,2,6, 1,5,3,3,5,7 };
    uint k = c[id]; float3 p = lerp(lo.xyz, hi.xyz, float3(k & 1, k >> 1 & 1, k >> 2));
    p = t.xyz + p.x * x.xyz + p.y * y.xyz + p.z * z.xyz;
    return p.x * cb0[0] + p.y * cb0[1] + p.z * cb0[2] + cb0[3];
}
