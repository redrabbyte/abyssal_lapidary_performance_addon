// One square per screen tile that lights of this group reach.
cbuffer Job : register(b1) { uint2 tiles; uint groups, group; float4 rect; };
StructuredBuffer<uint> Tiles : register(t1);
#ifdef LAMPS   // with a rectangular lamp: group = group (255: none) + 256 x number of the lamp
#define OUT nointerpolation uint2 bits
#else
#define OUT nointerpolation uint m
#endif
void main(uint v : SV_VertexID, uint i : SV_InstanceID, out OUT : LIGHTS, out float4 p : SV_POSITION) {
    uint all = tiles.x * tiles.y;
#ifdef LAMPS
    uint g = group & 255, l = Tiles[groups * all + i], m;
    bits = uint2(g < 255 ? Tiles[g * all + i] : 0, (l >> (group >> 8)) & 1);
    m = bits.x | bits.y;
#else
    m = Tiles[group * all + i];
#endif
    float2 c = min((float2(i % tiles.x, i / tiles.x) + float2(v & 1, v >> 1)) * 16, rect.xy) * rect.zw * float2(2, -2) + float2(-1, 1);
    p = m ? float4(c, 0.5, 1) : float4(2, 2, 0.5, 1);
}
