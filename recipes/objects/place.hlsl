// Works out where the game's objects stand, once per copy instead of once per point: the three directions with their size, and the place. How that is done comes from the game's
// vertex shader (gamecode.h, recipes.h): its instructions 0-85, and 110-112 which add the camera. The depth has to match the game's to the last bit, so everything stays exact.
// 80 bytes per place in the list of copies: x + object number, y + the object's flags, z + sign of the size, place, 1 / size.
#define NO_cb2
#include "game/declarations"
RWByteAddressBuffer u0 : register(u0);
cbuffer N : register(b2) { uint count; };
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {
    uint k = id.x; if (k >= count) return;
    uint v1 = k, v2 = 0;             // where the draw starts in the list, number of the copy
#include "game/registers"
#include "game/0-85,110-112"
    k *= 80;
    u0.Store4(k, uint4(D_69, D_15)); u0.Store4(k + 16, uint4(D_70, D_85)); u0.Store4(k + 32, uint4(D_71, D_74));
    u0.Store4(k + 48, uint4(D_112, 0)); u0.Store4(k + 64, uint4(D_72, 0));
}
