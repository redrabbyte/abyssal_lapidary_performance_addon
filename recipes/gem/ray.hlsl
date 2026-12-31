// The way of one colour through the stone. LIGHT: where its light goes, HUE: how its colour lies in the stone's. The numbers are those of the game's code for red, "shift" moves them to the other two.
    {
        const uint most = D_92;                         // facets at most
        [branch] if (cloudy) {
#define CLOUDY
#include "way.hlsl"
#undef CLOUDY
        } else {
#include "way.hlsl"
        }
    }
