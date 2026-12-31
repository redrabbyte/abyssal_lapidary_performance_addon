#ifndef NOVIEW
cbuffer View : register(b0) { float4 V[317]; };
#endif
#define TILE 16
// Fixed places for lights, by type. The program knows the type of each place, so it contains no unneeded steps.
#ifndef S0
#define S0 5   // no highlight, point light
#define S1 2   // no highlight, spot light
#define S2 6   // highlight, no size
#define S3 6   // highlight, round
#define S4 3   // like S3, with exponent falloff or soft
#define S5 1   // tube
#endif
// Lights are spread over groups; each group is drawn on its own, only where its lights reach.
#define GROUPS 8         // the lamps' rows start after them
#define GROUP_ROWS 96
#define MASK_ROW 95  // y: which places use ambient occlusion
// Bookkeeping, one number per group: 4 bits per type for the places in use, lighting channels of the group in bits 24-26.
#define F1 S0
#define F2 (F1 + S1)
#define F3 (F2 + S2)
#define F4 (F3 + S3)
#define F5 (F4 + S4)
#define SLOTS (F5 + S5)
// constants: how many 4-number rows each type needs, and where they start
#define R0 3
#define R1 4
#define R2 3
#define R3 4
#define R4 4
#define R5 5
#define O1 (S0 * R0)
#define O2 (O1 + S1 * R1)
#define O3 (O2 + S2 * R2)
#define O4 (O3 + S3 * R3)
#define O5 (O4 + S4 * R4)
#define ROWS (O5 + S5 * R5)
// Rectangular lamps have a list of their own after the groups. One (the add-on picks one that was visible lately) goes along with the
// first group (light.hlsl with LAMPS), the others are drawn one by one (flat.hlsl).
#define FLATS 15    // places
#define FLAT_R 16   // rows each; only 5 are used, but settings can only be selected in steps of 16
#define U_LOST 9    // places in the list Used after the groups: lights without a place, static shadows, flat lights with unusual settings, number of flat lights
#define U_ODD 10
#define U_FLATODD 11
#define U_FLATS 12
struct Bound { float4 a, c; float2 k; uint channels, flat; };  // position 1/reach^2, cone, cos sin of the cone angle, lighting channels; flat: only its front side is lit
