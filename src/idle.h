// More work that the picture doesn't need. Included by main.c after extra.h.
// hidden_skip_invisible_draws=1     draws whose pixel shader drops every pixel: some always do, others whenever their opacity (a number in a settings buffer) is 0.
// shader_plain_stone_depth=1        depth-only draws whose opacity is 1 drop nothing: drawn without a pixel shader.
// pass_skip_motion_picture=1        while nothing reads the motion picture (engine.h knows): only the depth of those draws is kept, and the picture isn't cleared.
// light_sun_only_when_visible=1     while the sun reaches no visible pixel (a query on a shader that drops unlit pixels), sun and sun shadow are drawn in every 4th frame only.
// light_sky_only_when_visible=1     while no sky is visible (a query on the sky draw), its colour tables are calculated in every 8th frame only.
// light_glass_only_when_visible=1   while nothing transparent reads them, the light volumes for transparent things are calculated in every 8th frame only.
// pass_skip_depth_pyramid=1         unless an effect needs it (engine.h), the depth pyramid only helps to leave lights out of a list that transparent things use: cleared to "far away" instead of calculated.
enum { X_ALWAYS, X_FADE, X_FADE2 };
#include "ghost.h"
#define X_MOTION   0xa6b83b186cd3250bull
#define X_MOTION2  0x67f7503e9207ecb2ull
#define X_FADEONLY 0xc7200f82716d7c17ull       // does nothing but drop pixels
#define X_SUN      0x0b6576c005b77f03ull
#define X_SUNMASK  0xf8d0f8b3f08bea7cull
#define X_SKY      0xc8395cd6fe7637baull
#define X_SKYVIEW  0xd046e5bee162efa8ull
#define X_SKYAIR   0x458a7e3b245a3432ull
#define X_GLASS0   0xa95b8b3a7078b337ull
#define X_GLASS1   0x6e12555b4d10b44bull
#define X_GLASS2   0x9598577fa67a5ae8ull
#define X_GLASS3   0x4f050b87e30813f9ull
#define X_PYR0     0x73fd52cdfe7fc2c3ull
#define X_PYR1     0x2ca8bfe2f0691964ull
typedef struct { ID3D11Query *q[4]; unsigned char asked[4]; int n, seen, known; u64 last, frame; int rest; } Witness;   // rest: this frame's decision
// Is the pixel shader that is being set one of the table?
static int idGhost(u64 h) { for (u32 i = 0; i < sizeof kGhost / sizeof *kGhost; i++) if (kGhost[i].ps == h) return 1; return 0; }
static struct {
    void *dev; Witness sun, sky, glass;
    ID3D11Query *open;                                      // counting right now
    ID3D11PixelShader *ps; int psSet;                       // the game's shader, to put back after the draw
    ID3D11RenderTargetView *rt[8]; ID3D11DepthStencilView *ds; int rtSet;
    void *motion; u64 motionFrame; int fade;
    void *vol[8]; int vols, watch;                          // the light volumes of this frame, and: watch the draws that follow
} ID;

static void idReady(void) { if (ID.dev != (void *)g_dev) { memset(&ID, 0, sizeof ID); ID.dev = g_dev; } }
static void witAsk(Witness *w) {
    for (int i = 0; i < 4; i++) if (!w->asked[i]) {
        if (!w->q[i]) { D3D11_QUERY_DESC d = { D3D11_QUERY_OCCLUSION, 0 }; if (FAILED(ID3D11Device3_CreateQuery(g_dev, &d, &w->q[i]))) return; }
        ID3D11DeviceContext4_Begin(g_ctx4, (ID3D11Asynchronous *)w->q[i]); ID.open = w->q[i]; w->asked[i] = 1; g_xSet = 1; return;
    }
}
static void witSaw(Witness *w, int yes) { w->known = 1; if (yes) { w->seen = 1; w->last = g_skFrame; } }
// Should the jobs of this group rest in this frame? The same answer for the whole frame.
static int witRest(Witness *w, u32 every) {
    if (w->frame == g_skFrame && w->n) return w->rest;
    w->frame = g_skFrame; w->n = 1;
    for (int i = 0; i < 4; i++) if (w->asked[i]) { UINT64 c = 0; HRESULT h = ID3D11DeviceContext4_GetData(g_ctx4, (ID3D11Asynchronous *)w->q[i], &c, sizeof c, D3D11_ASYNC_GETDATA_DONOTFLUSH); if (h == S_FALSE) continue; w->asked[i] = 0; if (h == S_OK) witSaw(w, c != 0); }
    if (w->seen && g_skFrame - w->last > 30) w->seen = 0;
    return w->rest = w->known && !w->seen && g_skFrame % every;
}
static void idPs(ID3D11PixelShader *p) { ID3D11DeviceContext4_PSGetShader(g_ctx4, &ID.ps, NULL, NULL); ID.psSet = 1; ID3D11DeviceContext4_PSSetShader(g_ctx4, p, NULL, 0); g_xSet = 1; }
static void idNoRt(void) { ID3D11DeviceContext4_OMGetRenderTargets(g_ctx4, 8, ID.rt, &ID.ds); ID3D11DeviceContext4_OMSetRenderTargets(g_ctx4, 0, NULL, ID.ds); ID.rtSet = 1; g_xSet = 1; }
static void idBack(void) {
    if (ID.open) { ID3D11DeviceContext4_End(g_ctx4, (ID3D11Asynchronous *)ID.open); ID.open = NULL; }
    if (ID.psSet) { ID3D11DeviceContext4_PSSetShader(g_ctx4, ID.ps, NULL, 0); if (ID.ps) ID3D11PixelShader_Release(ID.ps); ID.psSet = 0; }
    if (ID.rtSet) { ID3D11DeviceContext4_OMSetRenderTargets(g_ctx4, 8, ID.rt, ID.ds); for (int i = 0; i < 8; i++) if (ID.rt[i]) ID3D11RenderTargetView_Release(ID.rt[i]); if (ID.ds) ID3D11DepthStencilView_Release(ID.ds); ID.rtSet = 0; }
}
// Opacity of a draw: 0 nothing will be visible, 1 everything, 2 something in between or not known.
static int idFade(void) {
    for (u32 i = 0; i < sizeof kGhost / sizeof *kGhost; i++) if (kGhost[i].ps == g_ps) {
        if (kGhost[i].how == X_ALWAYS) return 0;
        float v[1][4]; int r = 2; ID3D11Buffer *b = g_psCb[kGhost[i].slot].b; UINT first = g_psCb[kGhost[i].slot].first;
        if (cbPeek(b, first + kGhost[i].row, 1, v)) { float f = v[0][kGhost[i].col]; r = f <= 0 ? 0 : f >= 0.8334f && kGhost[i].how == X_FADE ? 1 : 2; }
        return r;
    }
    return 2;
}
static void idVolumes(void) {
    ID3D11UnorderedAccessView *u[8] = { 0 }; ID3D11DeviceContext4_CSGetUnorderedAccessViews(g_ctx4, 0, 8, u);
    for (int i = 0; i < 8; i++) if (u[i]) { ID3D11Resource *r; ID3D11UnorderedAccessView_GetResource(u[i], &r); int k = 0; while (k < ID.vols && ID.vol[k] != (void *)r) k++; if (k == ID.vols && k < 8) ID.vol[ID.vols++] = r; ID3D11Resource_Release(r); ID3D11UnorderedAccessView_Release(u[i]); }
    ID.watch = 1;
}
static int idReads(void) {
    ID3D11ShaderResourceView *v[64] = { 0 }; int yes = 0;
    ID3D11DeviceContext4_PSGetShaderResources(g_ctx4, 0, 32, v); ID3D11DeviceContext4_VSGetShaderResources(g_ctx4, 0, 32, v + 32);
    for (int i = 0; i < 64; i++) if (v[i]) { ID3D11Resource *r; ID3D11ShaderResourceView_GetResource(v[i], &r); for (int k = 0; k < ID.vols; k++) yes |= ID.vol[k] == (void *)r; ID3D11Resource_Release(r); ID3D11ShaderResourceView_Release(v[i]); }
    return yes;
}
static void idFrame(void) { if (ID.watch) ID.glass.known = 1; ID.watch = ID.vols = 0; }
// Before every job; 1: leave it out.
static int idJob(u32 type) {
    int draw = type <= DRAWIND, compute = type == DISPATCH || type == DISPATCHIND;
    idReady();
    if (compute) {
        if (g_xOn[XO_PYRAMID] && !g_enBusy && (g_cs == X_PYR0 || g_cs == X_PYR1)) {
            ID3D11UnorderedAccessView *u[8] = { 0 }; static const FLOAT far_[4] = { 0, 0, 0, 0 }; ID3D11DeviceContext4_CSGetUnorderedAccessViews(g_ctx4, 0, 8, u);
            for (int i = 0; i < 8; i++) if (u[i]) { ID3D11DeviceContext4_ClearUnorderedAccessViewFloat(g_ctx4, u[i], far_); ID3D11UnorderedAccessView_Release(u[i]); }
            return 1;
        }
        if (g_xOn[XO_SKY] && (g_cs == X_SKYVIEW || g_cs == X_SKYAIR) && witRest(&ID.sky, 8)) { g_idSky++; return 1; }
        if (g_xOn[XO_GLASS] && (g_cs == X_GLASS0 || g_cs == X_GLASS1)) {
            int r = witRest(&ID.glass, 8); idVolumes(); if (g_cs == X_GLASS0) ID.watch = 0; if (r) { g_idGlass++; return 1; }
        }
        return 0;
    }
    if (!draw) return 0;
    if (g_xOn[XO_SUN] && (g_ps == X_SUN || g_ps == X_SUNMASK)) {
        if (witRest(&ID.sun, 4)) { g_idSun++; return 1; }
        if (g_ps == X_SUN) {
            ID3D11PixelShader *lit = ptShader(PT_SUN);
            if (lit) { idPs(lit); witAsk(&ID.sun); }
        }
        return 0;
    }
    if (g_xOn[XO_SKY] && g_ps == X_SKY) { witRest(&ID.sky, 8); witAsk(&ID.sky); return 0; }
    if (g_xOn[XO_GLASS] && (g_ps == X_GLASS2 || g_ps == X_GLASS3)) { if (witRest(&ID.glass, 8)) { g_idGlass++; return 1; } return 0; }
    if (g_xOn[XO_GLASS] && ID.watch) { int y = idReads(); if (y) { ID.watch = 0; witSaw(&ID.glass, 1); } }
    ID.fade = g_ghostPs ? idFade() : 2;
    if (g_xOn[XO_GHOST] && ID.fade == 0) { g_idGhost++; return 1; }
    return 0;
}
// Right before a draw that nothing else took over.
static void idDraw(void) {
    int f = ID.fade;
    if (g_xOn[XO_MOTION] && !g_enBusy && g_nrt == 1 && g_rtfmt == DXGI_FORMAT_R16G16B16A16_UNORM && (g_ps == X_MOTION || g_ps == X_MOTION2)) {
        ID.motion = g_rtRes; ID.motionFrame = g_skFrame;
        if (g_ps == X_MOTION || f == 1) { idNoRt(); idPs(NULL); g_idPlain++; }
    } else if (g_xOn[XO_PLAIN] && f == 1 && !g_nrt && g_ps == X_FADEONLY) { idPs(NULL); g_idPlain++; }
}
static int idClear(ID3D11RenderTargetView *v, const FLOAT *f) {   // 1: not needed
    ID3D11Resource *r = NULL; D3D11_RENDER_TARGET_VIEW_DESC d; if (!v || !ID.motion || g_skFrame - ID.motionFrame > 3) return 0;
    ID3D11RenderTargetView_GetDesc(v, &d); if (d.Format != DXGI_FORMAT_R16G16B16A16_UNORM || f[0] != 0 || f[1] != 0) return 0;
    ID3D11RenderTargetView_GetResource(v, &r); int same = (void *)r == ID.motion; ID3D11Resource_Release(r);
    return same;
}
