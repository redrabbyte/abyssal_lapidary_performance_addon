// Fast light (light_all_in_one_pass=1): collects the game's light draws and does them all in one go (shaders/batch/v15). Included by main.c.
// The game's own state is put aside completely while this happens. Anything unusual is drawn one by one by the game's own shader.
#define BMAX 64
#define BGROUPS 8
#define BTILES 8192
#define BLAMPS 15              // the game's rectangular lamps (light_rect_lamps_in_one_pass=1) in one list; they have a light shader of their own, with its inputs two slots further on
#define BROWS (96 * BGROUPS + 16 * (BLAMPS + 1))
#define LAMP_PS 0x7207502034d51045ull
static struct {
    void *dev;
    int ok, n, ao, seen, blocked, wait, reasons, alone, special_, masked, turns;  // special_: how long the mask stays in use; masked: this list has one
    ID3D11VertexShader *maskV;
    ID3D11PixelShader *maskP;
    ID3D11DepthStencilView *mask_;
    ID3D11DepthStencilState *dsMark, *dsFast, *dsOwn;
    UINT maskW, maskH;
    ID3D11ComputeShader *gather, *cull;
    ID3D11VertexShader *tile, *tileLamp;
    ID3D11PixelShader *light[4], *flat[2], *lone;  // light: +1 with ambient occlusion, +2 with a lamp; flat: a lamp only; lone: in place of the game's lamp shader
    ID3DDeviceContextState *own;
    ID3D11Buffer *rows, *used, *bounds, *tiles, *special, *slots, *read;
    ID3D11ShaderResourceView *usedS, *boundsS, *tilesS;
    ID3D11UnorderedAccessView *rowsU, *usedU, *boundsU, *tilesU, *specialU;
    ID3D11Buffer *jobG[6], *jobT[BGROUPS + BLAMPS];
    ID3D11RasterizerState *rs;
    ID3D11DepthStencilState *ds;
    // the lights waiting to be drawn
    ID3D11Buffer *cb[BMAX], *view;
    UINT first[BMAX], count[BMAX], viewFirst, viewCount;
    ID3D11RenderTargetView *rt;
    ID3D11ShaderResourceView *sv[9];  // t2 to t10
    ID3D11SamplerState *smp;
    ID3D11BlendState *blend;
    FLOAT factor[4];
    UINT mask;
    D3D11_VIEWPORT vp;
    // lamps
    ID3D11ShaderResourceView *table[2];
    ID3D11SamplerState *smpTable;
    uint8_t isLamp[BMAX];
    int lamps, lampBlocked;
    u64 checked;                               // frame of the last look for special surfaces, plus 1
    struct { UINT w, h; int lamp; } pick[2], readPick;  // per picture size: the lamp that covered most tiles lately goes along with the first group
} B;

static void *loadFile(const char *name, size_t *n) {
    char path[MAX_PATH + 60];
    snprintf(path, sizeof path, "%s\\batch-%s.cso", g_shaderDir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    void *p = malloc(1 << 18);
    *n = p ? fread(p, 1, 1 << 18, f) : 0;
    fclose(f);
    return p;
}
static HRESULT listBuffer(UINT stride, UINT n, ID3D11Buffer **b, ID3D11ShaderResourceView **s, ID3D11UnorderedAccessView **u) {
    D3D11_BUFFER_DESC d = { stride * n, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride };
    HRESULT r = ID3D11Device3_CreateBuffer(g_dev, &d, NULL, b);
    if (SUCCEEDED(r) && s) r = ID3D11Device3_CreateShaderResourceView(g_dev, (ID3D11Resource *)*b, NULL, s);
    if (SUCCEEDED(r)) r = ID3D11Device3_CreateUnorderedAccessView(g_dev, (ID3D11Resource *)*b, NULL, u);
    return r;
}

// Prepares everything once per device.
static int batchReady(void) {
    if (B.dev == (void *)g_dev) return B.ok;
    memset(&B, 0, sizeof B);
    B.dev = g_dev;
    size_t n = 0;
    void *p;
    HRESULT r = E_FAIL;
    const char *step = "files";
#define TRY(what, call) do { step = what; r = call; if (FAILED(r)) goto done; } while (0)
    if ((p = loadFile("gather", &n))) { r = OD.CreateComputeShader(g_dev, p, n, NULL, &B.gather); free(p); } if (!B.gather) goto done;
    if ((p = loadFile("cull", &n))) { r = OD.CreateComputeShader(g_dev, p, n, NULL, &B.cull); free(p); } if (!B.cull) goto done;
    if ((p = loadFile("tile", &n))) { r = OD.CreateVertexShader(g_dev, p, n, NULL, &B.tile); free(p); } if (!B.tile) goto done;
    if ((p = loadFile("tile-lamp", &n))) { r = OD.CreateVertexShader(g_dev, p, n, NULL, &B.tileLamp); free(p); } if (!B.tileLamp) goto done;
    static const char *const ps[] = { "light", "light-ao", "lamp", "lamp-ao", "flat", "flat-ao", "lone" };
    ID3D11PixelShader **to[] = { &B.light[0], &B.light[1], &B.light[2], &B.light[3], &B.flat[0], &B.flat[1], &B.lone };
    for (int i = 0; i < 7; i++) { if ((p = loadFile(ps[i], &n))) { r = OD.CreatePixelShader(g_dev, p, n, NULL, to[i]); free(p); } if (!*to[i] && i < 6) goto done; }      // the last one may be missing: then the game draws such lamps
    if ((p = loadFile("maskv", &n))) { r = OD.CreateVertexShader(g_dev, p, n, NULL, &B.maskV); free(p); } if (!B.maskV) goto done;
    if ((p = loadFile("mask", &n))) { r = OD.CreatePixelShader(g_dev, p, n, NULL, &B.maskP); free(p); } if (!B.maskP) goto done;
    D3D_FEATURE_LEVEL lv[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 }, got;
    TRY("state", ID3D11Device3_CreateDeviceContextState(g_dev, (ID3D11Device3_GetCreationFlags(g_dev) & D3D11_CREATE_DEVICE_SINGLETHREADED) ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0,
                                                       lv, 2, D3D11_SDK_VERSION, &IID_ID3D11Device1, &got, &B.own));
    TRY("rows", listBuffer(16, BROWS, &B.rows, NULL, &B.rowsU));
    TRY("used", listBuffer(4, 64, &B.used, &B.usedS, &B.usedU));
    TRY("bounds", listBuffer(48, 32 * (BGROUPS + 1), &B.bounds, &B.boundsS, &B.boundsU));
    TRY("tiles", listBuffer(4, BTILES * (BGROUPS + 1), &B.tiles, &B.tilesS, &B.tilesU));
    TRY("special", listBuffer(4, 32, &B.special, NULL, &B.specialU));
    D3D11_BUFFER_DESC d = { 16 * BROWS, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    TRY("slots", ID3D11Device3_CreateBuffer(g_dev, &d, NULL, &B.slots));
    d.ByteWidth = 32;
    for (int i = 0; i < 6; i++) TRY("jobs", ID3D11Device3_CreateBuffer(g_dev, &d, NULL, &B.jobG[i]));
    for (int i = 0; i < BGROUPS + BLAMPS; i++) TRY("jobs", ID3D11Device3_CreateBuffer(g_dev, &d, NULL, &B.jobT[i]));
    d = (D3D11_BUFFER_DESC){ 384, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
    TRY("read", ID3D11Device3_CreateBuffer(g_dev, &d, NULL, &B.read));
    D3D11_RASTERIZER_DESC rd = { D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, FALSE, FALSE, FALSE, FALSE };
    TRY("raster", ID3D11Device3_CreateRasterizerState(g_dev, &rd, &B.rs));
    D3D11_DEPTH_STENCIL_DESC dd = { .DepthEnable = FALSE };
    TRY("depth", ID3D11Device3_CreateDepthStencilState(g_dev, &dd, &B.ds));
    dd = (D3D11_DEPTH_STENCIL_DESC){ .DepthEnable = TRUE, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, .DepthFunc = D3D11_COMPARISON_ALWAYS };
    TRY("mark", ID3D11Device3_CreateDepthStencilState(g_dev, &dd, &B.dsMark));
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_LESS;     // the tiles are at 0.5: they pass at 1 (normal), not at 0 (special)
    TRY("fast", ID3D11Device3_CreateDepthStencilState(g_dev, &dd, &B.dsFast));
    dd.DepthFunc = D3D11_COMPARISON_GREATER;  // the game's light volumes: the other way round
    TRY("own", ID3D11Device3_CreateDepthStencilState(g_dev, &dd, &B.dsOwn));
    B.pick[0].lamp = B.pick[1].lamp = -1;
    B.ok = 1;
done:
#undef TRY
    logf_("Lights in one go: %s (%s, %08lx)", B.ok ? "ready" : "not available", step, r);
    return B.ok;
}

static int tiny(ID3D11ShaderResourceView *v) {  // a 1x1 placeholder?
    if (!v) return 0;
    ID3D11Resource *r = NULL;
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_TEXTURE2D_DESC t = { 0 };
    ID3D11ShaderResourceView_GetResource(v, &r);
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &t);
    ID3D11Resource_Release(r);
    return t.Width && t.Width <= 4 && t.Height <= 4 && t.SampleDesc.Count == 1;
}
static void drop(void) {
    for (int i = 0; i < B.n; i++) ID3D11Buffer_Release(B.cb[i]);
    if (B.view) ID3D11Buffer_Release(B.view);
    if (B.rt) ID3D11RenderTargetView_Release(B.rt);
    for (int i = 0; i < 9; i++) if (B.sv[i]) ID3D11ShaderResourceView_Release(B.sv[i]);
    if (B.smp) ID3D11SamplerState_Release(B.smp);
    if (B.blend) ID3D11BlendState_Release(B.blend);
    for (int i = 0; i < 2; i++) if (B.table[i]) ID3D11ShaderResourceView_Release(B.table[i]);
    if (B.smpTable) ID3D11SamplerState_Release(B.smpTable);
    B.table[0] = B.table[1] = NULL; B.smpTable = NULL;
    B.masked = B.lamps = 0;
    B.n = 0; B.view = NULL; B.rt = NULL; B.smp = NULL; B.blend = NULL;
    memset(B.sv, 0, sizeof B.sv);
}

#include "mask.h"

static void batchFlush(void) {
    if (!B.n) return;
    if (B.dev != (void *)g_dev) { B.n = 0; return; }
    if (D.lights) D.lights(B.cb, B.first, B.n);
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3DDeviceContextState *prev = NULL;
    ID3D11ShaderResourceView *noS[16] = { 0 };
    ID3D11UnorderedAccessView *noU[3] = { 0 };
    const int groups = BGROUPS;  // always all of them: too few leave lights out for some frames, and unused ones cost only about 0.01 ms each
    UINT tx = ((UINT)B.vp.Width + 15) / 16, ty = ((UINT)B.vp.Height + 15) / 16;
    // recorded as one job, with the light shader's name and the number of lights
    ownJob(&(OwnJob){ .type = DRAWINST, .a = (u32)B.n, .b = (u32)groups, .ps = g_light, .w = (u32)B.vp.Width, .h = (u32)B.vp.Height, .fmt = 26 });
    ID3D11DeviceContext4_SwapDeviceContextState(c, B.own, &prev);
    // 1. light settings into the lists
    ID3D11UnorderedAccessView *u3[3] = { B.rowsU, B.usedU, B.boundsU };
    ID3D11DeviceContext4_CSSetShader(c, B.gather, NULL, 0);
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 3, u3, NULL);
    ID3D11DeviceContext4_CSSetShaderResources(c, 8, 2, &B.sv[6]);
    for (int i = 0; i * 12 < B.n; i++) {
        int k = B.n - i * 12 > 12 ? 12 : B.n - i * 12;
        u32 job[8] = { (u32)i * 12, (u32)k, (u32)groups, (u32)B.ao };
        for (int q = 0; q < k; q++) job[4] |= (u32)B.isLamp[i * 12 + q] << q;
        ID3D11Buffer *b[14] = { B.jobG[i] };
        UINT f[14] = { 0 }, m[14];
        for (int q = 0; q < 14; q++) m[q] = 16;
        for (int q = 0; q < k; q++) { b[q + 1] = B.cb[i * 12 + q]; f[q + 1] = B.first[i * 12 + q]; m[q + 1] = B.count[i * 12 + q]; }
        b[13] = B.view; f[13] = B.viewFirst; m[13] = B.viewCount;
        ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)B.jobG[i], 0, NULL, job, 0, 0);
        ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 14, b, f, m);
        ID3D11DeviceContext4_Dispatch(c, 1, 1, 1);
    }
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 3, noU, NULL);
    ID3D11DeviceContext4_CopyResource(c, (ID3D11Resource *)B.slots, (ID3D11Resource *)B.rows);
    // 2. which lights reach which screen tile
    int along = -1;  // this lamp is drawn with the first group
    for (int i = 0; i < 2; i++) if (B.pick[i].w == tx && B.pick[i].h == ty && B.pick[i].lamp < B.lamps) along = B.pick[i].lamp;
    for (int g = 0; g < groups + B.lamps; g++) {
        u32 what = g >= groups ? 255u | (u32)(g - groups) << 8 : !g && along >= 0 ? (u32)along << 8 : (u32)g;  // see tile.hlsl
        struct { u32 t[2], n, g; float r[4]; } job = { { tx, ty }, (u32)groups, what, { B.vp.Width, B.vp.Height, 1 / B.vp.Width, 1 / B.vp.Height } };
        ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)B.jobT[g], 0, NULL, &job, 0, 0);
    }
    const UINT zero[4] = { 0 };
    ID3D11DeviceContext4_ClearUnorderedAccessViewUint(c, B.specialU, zero);
    ID3D11UnorderedAccessView *u2[2] = { B.tilesU, B.specialU };
    ID3D11ShaderResourceView *s5[5] = { B.boundsS, B.usedS, B.sv[0], B.sv[1], B.sv[2] };
    ID3D11Buffer *b2[2] = { B.view, B.jobT[0] };
    UINT f3[3] = { B.viewFirst, 0, 0 }, m3[3] = { B.viewCount, 16, 96 };
    ID3D11DeviceContext4_CSSetShader(c, B.cull, NULL, 0);
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, u2, NULL);
    ID3D11DeviceContext4_CSSetShaderResources(c, 0, 5, s5);
    ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 2, b2, f3, m3);
    ID3D11DeviceContext4_CSSetSamplers(c, 1, 1, &B.smp);
    ID3D11DeviceContext4_Dispatch(c, (tx + 7) / 8, (ty + 7) / 8, 1);
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 3, noU, NULL);
    ID3D11DeviceContext4_CSSetShaderResources(c, 0, 10, noS);
    // 3. all lights of each group, on the tiles they reach
    ID3D11DeviceContext4_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext4_VSSetShaderResources(c, 1, 1, &B.tilesS);
    ID3D11DeviceContext4_PSSetShaderResources(c, 2, 9, B.sv);
    ID3D11DeviceContext4_PSSetSamplers(c, 1, 1, &B.smp);
    if (B.lamps) { ID3D11DeviceContext4_PSSetShaderResources(c, 0, 2, B.table); ID3D11DeviceContext4_PSSetSamplers(c, 0, 1, &B.smpTable); }
    ID3D11DeviceContext4_RSSetState(c, B.rs);
    ID3D11DeviceContext4_RSSetViewports(c, 1, &B.vp);
    ID3D11DeviceContext4_OMSetDepthStencilState(c, B.masked ? B.dsFast : B.ds, 0);
    ID3D11DeviceContext4_OMSetBlendState(c, B.blend, B.factor, B.mask);
    ID3D11DeviceContext4_OMSetRenderTargets(c, 1, &B.rt, B.masked ? B.mask_ : NULL);
    int nAo = B.ao != 0;
    for (int g = 0; g < groups + B.lamps; g++) {
        int l = g >= groups ? g - groups : g ? -1 : along;  // the lamp in this pass
        if (g >= groups && l == along) continue;
        if (g <= 1 || g == groups || (g == groups + 1 && !along)) {
            ID3D11DeviceContext4_VSSetShader(c, l >= 0 ? B.tileLamp : B.tile, NULL, 0);
            ID3D11DeviceContext4_PSSetShader(c, g >= groups ? B.flat[nAo] : B.light[nAo + 2 * (l >= 0)], NULL, 0);
        }
        if (l >= 0) { UINT f = (UINT)groups * 96 + (UINT)l * 16, m = 16; ID3D11DeviceContext4_PSSetConstantBuffers1(c, 3, 1, &B.slots, &f, &m); }
        ID3D11Buffer *b3[3] = { B.view, B.jobT[g], B.slots };
        f3[2] = g < groups ? (UINT)g * 96 : 0;
        ID3D11DeviceContext4_PSSetConstantBuffers1(c, 0, 3, b3, f3, m3);
        ID3D11DeviceContext4_VSSetConstantBuffers(c, 1, 1, &B.jobT[g]);
        ID3D11DeviceContext4_DrawInstanced(c, 4, tx * ty, 0, 0);
    }
    ID3D11DeviceContext4_OMSetRenderTargets(c, 0, NULL, NULL);
    ID3D11DeviceContext4_VSSetShaderResources(c, 1, 1, noS);
    ID3D11DeviceContext4_PSSetShaderResources(c, 0, 11, noS);
    // 4. now and then: was there anything the fast program doesn't handle?
    if (!B.wait) {
        ID3D11DeviceContext4_CopySubresourceRegion(c, (ID3D11Resource *)B.read, 0, 0, 0, 0, (ID3D11Resource *)B.used, 0, NULL);
        ID3D11DeviceContext4_CopySubresourceRegion(c, (ID3D11Resource *)B.read, 0, 256, 0, 0, (ID3D11Resource *)B.special, 0, NULL);
        B.wait = 1; B.readPick.w = tx; B.readPick.h = ty; B.readPick.lamp = B.lamps;
    }
    ID3D11DeviceContext4_SwapDeviceContextState(c, prev, NULL);
    if (prev) ID3DDeviceContextState_Release(prev);
    ownEnd();
    // Very small batches aren't worth it. Many in a row mean the game works in a way that keeps splitting them.
    static int small;
    small = B.n < 3 ? small + 1 : small > 2 ? small - 3 : 0;
    if (small > 60) {
        small = 0;
        B.blocked = 3000;
        if (B.reasons++ < 20) logf_("Lights one by one for a while: only a few at a time");
    }
    if (B.special_ > 0) B.special_--;
    g_batches++;
    g_batched += (u64)(B.n - B.lamps);
    g_lampFast += (u64)B.lamps;
    drop();
    if (B.wait && ++B.wait > 5) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (ID3D11DeviceContext4_Map(c, (ID3D11Resource *)B.read, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) == S_OK) {
            const u32 *v = m.pData;
            u32 lost = v[9], odd = v[10], oddLamps = v[11], surf = v[64], most = 0;
            int best = -1;
            for (int i = 0; i < B.readPick.lamp; i++) if (v[68 + i] > most) { most = v[68 + i]; best = i; }
            ID3D11DeviceContext4_Unmap(c, (ID3D11Resource *)B.read, 0);
            B.wait = 0;
            B.checked = g_frame + 1;
            int at = B.pick[0].w == B.readPick.w && B.pick[0].h == B.readPick.h ? 0 : B.pick[1].w == B.readPick.w && B.pick[1].h == B.readPick.h ? 1 : B.pick[0].w ? 1 : 0;
            B.pick[at].w = B.readPick.w; B.pick[at].h = B.readPick.h; B.pick[at].lamp = best;
            if (oddLamps) {  // shadows of their own kinds, barn doors, ...: the quick single shader can do these
                if (!B.lampBlocked && B.reasons++ < 20) logf_("Fast light: lamps one by one for a while, %u with special settings", oddLamps);
                B.lampBlocked = 600;
            }
            if (surf && g_lightFix) {
                if (!B.special_ && B.turns++ < 20) logf_("Fast light: special surfaces in view, those pixels are drawn the game's own way");
                B.special_ = 200;
            }
            if (lost || odd || (surf && !g_lightFix)) {
                if (B.blocked < 600) B.blocked = 600;  // lights one by one for a while, then try again
                if (B.reasons++ < 20) logf_("Lights one by one for a while: %u without a place, %u special lights, special surfaces %u", lost, odd, surf);
            }
        }
    }
}

// Why a lamp can't go with the others, from the note its settings got when they were written (lampNote); NULL when it can.
static const char *lampSpecial(ID3D11Buffer *b, UINT first) {
    static u32 told;
    LampNote n = first ? (LampNote){ 0 } : lampNote(b);
    if (n.kind == LAMP_KNOWN) return NULL;
    if (!(told >> n.kind & 1)) {
        told |= 1u << n.kind;
        logf_("Lamp drawn by itself: %s%s%s%s%s (mask %g %g %g %g, contact %g, doors %g %g, falloff %g)", n.kind ? "" : "settings not known", n.kind & LAMP_STATIC ? "static shadow " : "",
              n.kind & LAMP_CONTACT ? "contact shadow " : "", n.kind & LAMP_DOORS ? "barn doors " : "", n.kind & LAMP_FALLOFF ? "falloff " : "", n.mask[0], n.mask[1], n.mask[2], n.mask[3], n.contact, n.angle, n.length, n.falloff);
    }
    return "special settings";
}

// A light draw of the game: 1 when it was put on the list, 0 when it has to be drawn now, 2 for both (maskOn).
static int batchAdd(int lamp) {
    if (!batchReady()) return 0;
    if (g_fixReset && !B.n) g_fixReset = B.blocked = B.lampBlocked = B.special_ = 0;
    if (B.blocked > 0) { B.blocked--; if (!lamp) g_single++; return 0; }
    if (lamp && B.lampBlocked > 0) { B.lampBlocked--; return 0; }
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11Buffer *cb[2] = { 0 };
    UINT f[2] = { 0 }, n[2] = { 0 }, nv = 1;
    ID3D11RenderTargetView *rt[2] = { 0 };
    ID3D11ShaderResourceView *sv[9] = { 0 }, *tb[2] = { 0 };
    ID3D11SamplerState *st = NULL;
    const char *no = NULL;
    ID3D11DeviceContext4_PSGetConstantBuffers1(c, 0, 2, cb, f, n);
    ID3D11DeviceContext4_OMGetRenderTargets(c, 2, rt, NULL);
    ID3D11DeviceContext4_PSGetShaderResources(c, lamp ? 4 : 2, 9, sv);
    if (lamp) { ID3D11DeviceContext4_PSGetShaderResources(c, 1, 2, tb); ID3D11DeviceContext4_PSGetSamplers(c, 0, 1, &st); }
    // Lights only add up, so the order doesn't matter: one drawn by itself needn't wait for the others.
    if (!cb[0] || !cb[1] || !rt[0] || rt[1] || !sv[0] || !sv[1] || !sv[2] || !sv[3] || !sv[6] || !sv[8] || (lamp && (!tb[0] || !tb[1] || !st))) no = "inputs missing";
    else if (!tiny(sv[7])) no = "has its own shadow picture";
    else if (lamp && lampSpecial(cb[1], f[1])) no = "";  // tells the log itself
    else if (!lamp && !f[1] && (lampNote(cb[1]).kind & LAMP_CONTACT)) no = "contact shadow";   // the fast light has none
    else if (B.n && (B.n == BMAX || rt[0] != B.rt || cb[0] != B.view || f[0] != B.viewFirst || memcmp(sv, B.sv, 4 * sizeof *sv) || sv[6] != B.sv[6] || sv[8] != B.sv[8] ||
                     (lamp && B.lamps && (B.lamps == BLAMPS || tb[0] != B.table[0] || tb[1] != B.table[1] || st != B.smpTable)))) batchFlush();
    if (!no && !B.n) {
        ID3D11DeviceContext4_RSGetViewports(c, &nv, &B.vp);
        if (nv != 1 || B.vp.TopLeftX != 0 || B.vp.TopLeftY != 0 || B.vp.Width < 16 || B.vp.Height < 16 || ((UINT)B.vp.Width + 15) / 16 * (((UINT)B.vp.Height + 15) / 16) > BTILES) no = "viewport";
        B.ao = !tiny(sv[6]);
    }
    if (no) {
        if (*no && B.alone++ < 5) logf_("%s drawn by itself: %s", lamp ? "Lamp" : "Light", no);
        if (!lamp) g_single++;
    } else {
        if (!B.n) {
            B.rt = rt[0]; B.view = cb[0]; B.viewFirst = f[0]; B.viewCount = n[0];
            memcpy(B.sv, sv, sizeof sv);
            ID3D11DeviceContext4_PSGetSamplers(c, lamp ? 2 : 1, 1, &B.smp);
            ID3D11DeviceContext4_OMGetBlendState(c, &B.blend, B.factor, &B.mask);
            rt[0] = NULL; cb[0] = NULL;
            memset(sv, 0, sizeof sv);
            B.masked = B.special_ > 0 && makeMask();
        }
        B.cb[B.n] = cb[1]; B.first[B.n] = f[1]; B.count[B.n] = n[1];
        cb[1] = NULL;
        B.isLamp[B.n] = (uint8_t)lamp;
        if (lamp && !B.lamps++) { B.table[0] = tb[0]; B.table[1] = tb[1]; B.smpTable = st; tb[0] = tb[1] = NULL; st = NULL; }
        B.n++;
    }
    for (int i = 0; i < 2; i++) { if (cb[i]) ID3D11Buffer_Release(cb[i]); if (rt[i]) ID3D11RenderTargetView_Release(rt[i]); }
    for (int i = 0; i < 9; i++) if (sv[i]) ID3D11ShaderResourceView_Release(sv[i]);
    for (int i = 0; i < 2; i++) if (tb[i]) ID3D11ShaderResourceView_Release(tb[i]);
    if (st) ID3D11SamplerState_Release(st);
    return no ? 0 : B.masked ? 2 : 1;
}

// A lamp that has to be drawn by itself (own shadow picture, special settings): the quick shader in the game's place, only while no special
// surfaces are in view. lampOff puts the game's shader back after the draw.
static ID3D11PixelShader *g_lampGame;
static void lampAlone(void) {
    if (B.dev != (void *)g_dev || !B.ok || !B.lone || B.special_ || !B.checked || g_frame + 1 - B.checked > 30) { g_lampOwn++; return; }
    ID3D11DeviceContext4_PSGetShader(g_ctx4, &g_lampGame, NULL, NULL);
    ID3D11DeviceContext4_PSSetShader(g_ctx4, B.lone, NULL, 0);
    g_lampQuick++;
}
static void lampOff(void) {
    ID3D11DeviceContext4_PSSetShader(g_ctx4, g_lampGame, NULL, 0);
    ID3D11PixelShader_Release(g_lampGame);
    g_lampGame = NULL;
}

// A draw between the game's lights that only adds to the same picture (other light shaders do that): the waiting lights
// can stay on the list, because the order of additions doesn't matter. Without this the game's mix splits them up.
static int batchMayWait(void) {
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11RenderTargetView *rt[2] = { 0 };
    ID3D11BlendState *bs = NULL;
    ID3D11DepthStencilState *ds = NULL;
    FLOAT f[4];
    UINT m = 0, ref;
    int ok = 0;
    if (B.dev != (void *)g_dev || g_nrt != 1 || !B.blend) return 0;
    ID3D11DeviceContext4_OMGetRenderTargets(c, 2, rt, NULL);
    ID3D11DeviceContext4_OMGetBlendState(c, &bs, f, &m);
    ID3D11DeviceContext4_OMGetDepthStencilState(c, &ds, &ref);
    if (rt[0] == B.rt && !rt[1] && bs == B.blend && m == B.mask) {
        D3D11_BLEND_DESC b;
        D3D11_DEPTH_STENCIL_DESC d = { .DepthEnable = TRUE, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL };  // the default without a state
        ID3D11BlendState_GetDesc(bs, &b);
        if (ds) ID3D11DepthStencilState_GetDesc(ds, &d);
        const D3D11_RENDER_TARGET_BLEND_DESC *t = &b.RenderTarget[0];
        ok = t->BlendEnable && t->SrcBlend == D3D11_BLEND_ONE && t->DestBlend == D3D11_BLEND_ONE && t->BlendOp == D3D11_BLEND_OP_ADD &&
             t->SrcBlendAlpha == D3D11_BLEND_ONE && t->DestBlendAlpha == D3D11_BLEND_ONE && t->BlendOpAlpha == D3D11_BLEND_OP_ADD &&
             (!d.DepthEnable || d.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ZERO);  // the waiting lights read the depth
    }
    for (int i = 0; i < 2; i++) if (rt[i]) ID3D11RenderTargetView_Release(rt[i]);
    if (bs) ID3D11BlendState_Release(bs);
    if (ds) ID3D11DepthStencilState_Release(ds);
    return ok;
}

// The game is about to change a buffer: draw the waiting lights first if they need its present content.
static void batchTouch(void *res) {
    if (!B.n) return;
    if (res == (void *)B.view) { batchFlush(); return; }
    for (int i = 0; i < B.n; i++) if (res == (void *)B.cb[i]) { batchFlush(); return; }
}
