// The game's vertex shaders without working out the place, which comes ready made from place.hlsl as a second stream of points, one entry per copy. Everything else is taken from the
// game's shader. KIND 1-3 draw depth, 4-6 material. NO_CLIP: without the cutting plane, for when the game has it off.
#include "game/declarations"
void main(float3 v0 : ATTRIBUTE0, float4 x : INST0, float4 y : INST1, float4 z : INST2, float3 t : INST3,
#if KIND >= 4
    float3 rs : INST4,
#endif
#if KIND >= 3
    uint v3 : SV_VertexID,
#endif
#include "game/outputs"
) {
#include "game/registers"
    D_69 = asuint(x.xyz); D_70 = asuint(y.xyz); D_71 = asuint(z.xyz);
#if KIND == 1
#include "game/79-81"
    D_84 = asuint(t);
#include "game/85-92"
#ifndef NO_CLIP
#include "game/93"
#endif
#elif KIND <= 3
    D_80 = asuint(y.w);
#include "game/81-83"
    D_86 = asuint(t);
#if KIND == 2
#include "game/87-104"
#ifndef NO_CLIP
#include "game/105"
#endif
#else
#include "game/87-107"
#ifndef NO_CLIP
#include "game/108"
#endif
#include "game/109-110"
#endif
#else
    D_15 = asuint(x.w); D_72 = asuint(rs); D_74 = asuint(z.w); D_85 = asuint(y.w);
#include "game/86-109"
    D_112 = asuint(t);
#if KIND == 4
#include "game/113-134"
#ifndef NO_CLIP
#include "game/135"
#endif
#include "game/136-140"
#elif KIND == 5
#include "game/113-132"
#ifndef NO_CLIP
#include "game/133"
#endif
#include "game/134-136"
#else
#include "game/113-141"
#ifndef NO_CLIP
#include "game/142"
#endif
#include "game/143-151"
#endif
#endif
}
