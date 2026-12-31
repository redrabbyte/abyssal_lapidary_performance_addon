// T: part of the light that is still on its way. CLOUDY: U is the part that has been scattered and sees the surroundings blurred.
            float T = 1, sum = 0;
#ifdef CLOUDY
            float U = 0; float scatter; uint soft, own, q; uint2 glow;
            {
#include "game/keep"
#include "game/+317-319,324-325"
                soft = E_319; own = E_324; glow = E_325;
                scatter = asfloat(E_317);
#include "game/restore"
            }
#endif
            [loop] for (uint i = 0; i < most; i++) {
                float4 f = next(asfloat(E_240), asfloat(E_302));
                E_232 = asuint(f); E_233 = asuint(f.xyz);
                float2 e = exp2(fade * f.w); float A = e.x + HUE * (e.x - e.y);      // colour of the stone
#ifdef CLOUDY
                {
#include "game/keep"
#include "game/+278-281,297-300"
                    uint a = asuint(A), w = E_300;
                    E_317 = asuint(scatter); E_324 = own; E_325 = glow; E_332 = w;
#include "game/+333-336"
                    float W = asfloat(E_333), Q = asfloat(E_335); q = E_334;
                    E_358 = a; E_361 = asuint(f.xyz);
#include "game/+359-360,362-364"
                    E_370 = uint3(E_362, E_363, E_364);
#include "game/+371-374"
                    E_380 = uint3(E_372, E_373, E_374);
#ifdef LAST
#include "game/980-987,992"
                    sum += (T + U) * asfloat(D_992);
#else
#include "game/+381-387,392"
                    sum += (T + U) * asfloat(E_392);
#endif
                    U = (T * Q + U * (W + Q)) * A; T *= W * A;
#include "game/restore"
                }
#else
                T *= A;
#endif
#include "game/+239-252"
#ifdef CLOUDY
                [branch] if (E_248) {
#else
                [branch] if (E_248 && T >= CUT) {       // the angle is steep enough, part of it leaves
#endif
#include "game/+253-264,267-269"
                    E_275 = uint3(E_267, E_268, E_269);
                    float R = asfloat(E_264).x;
#ifdef CLOUDY
                    float far;
                    {
#include "game/keep"
                        uint3 to = E_275; E_319 = soft; E_334 = q;
#include "game/+343-344"
                        E_353 = to;
#include "game/+354"
                        far = asfloat(E_354);
#include "game/restore"
                    }
#include "game/+276"
                    sum += (1 - R) * (T * asfloat(E_276) + U * far); U *= R;
#else
#include "game/+276"
                    sum += T * (1 - R) * asfloat(E_276);
#endif
                    T *= R;
                }
                E_302 = E_244;
#ifdef CLOUDY
                if (T + U < CUT) break;
#else
                if (T < CUT) break;
#endif
            }
#ifndef CLOUDY
            [branch] if (T >= CUT)
#endif
            {                                           // what is left goes where the ray looks now
#include "game/+307-309"
                E_315 = uint3(E_307, E_308, E_309);
#include "game/+316"
                sum += T * asfloat(E_316);
#ifdef CLOUDY
                E_319 = soft;
#include "game/+320-322"
                sum += U * asfloat(E_322);
#endif
            }
            LIGHT = sum;
