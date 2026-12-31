// Quicker reflections and sky light (light_quick_reflections=1): draws the game's full-screen pass with a shorter shader (recipes\reflect\fast.hlsl) that knows only
// ordinary surfaces. When the fast light has seen special ones, its mask splits the picture and the game's own shader draws those pixels.
// Anything unexpected is left to the game. Included by main.c, after batch.h.
#define REFLECT_PS 0x8e2d98df0f20f391ull
static struct {
    void *dev;
    int ok, all, told;
    ID3D11VertexShader *v;
    ID3D11PixelShader *p[4];             // bit 0: ambient occlusion picture, bit 1: screen reflections picture
    ID3D11Buffer *sh;
    ID3D11SamplerState *smp;
    ID3D11RasterizerState *rs;
    ID3D11DepthStencilState *fast, *own;
} RF;
static int reflectReady(void) {
    if (RF.dev == (void *)g_dev) return RF.ok;
    memset(&RF, 0, sizeof RF);
    RF.dev = g_dev;
    int good = 1;
    D3D11_BUFFER_DESC b = { 128, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    good &= SUCCEEDED(ID3D11Device3_CreateBuffer(g_dev, &b, NULL, &RF.sh));
    D3D11_SAMPLER_DESC s = { D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, { 0 }, 0, D3D11_FLOAT32_MAX };
    good &= SUCCEEDED(ID3D11Device3_CreateSamplerState(g_dev, &s, &RF.smp));
    D3D11_RASTERIZER_DESC r = { D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, FALSE, FALSE, FALSE, FALSE };
    good &= SUCCEEDED(ID3D11Device3_CreateRasterizerState(g_dev, &r, &RF.rs));
    D3D11_DEPTH_STENCIL_DESC d = { .DepthEnable = TRUE, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D11_COMPARISON_LESS };
    good &= SUCCEEDED(ID3D11Device3_CreateDepthStencilState(g_dev, &d, &RF.fast));   // the quick pass is at 0.5: passes at 1 (ordinary)
    d.DepthFunc = D3D11_COMPARISON_EQUAL;
    good &= SUCCEEDED(ID3D11Device3_CreateDepthStencilState(g_dev, &d, &RF.own));    // the game's pass is at 0: passes at 0 (special)
    RF.ok = good;
    logf_("Quick reflections: %s", good ? "ready" : "not available");
    return RF.ok;
}
// Are the shaders there? They are made from the game's (recipes.h), which takes a moment the first time.
static int reflectShaders(void) {
    if (RF.all) return RF.all > 0;
    const void *p[5]; u32 n[5]; int have = 1, good = 1;
    for (int i = 0; i < 5; i++) have &= (p[i] = rcGet(RI_REFLECT_V + i, &n[i])) != NULL;
    if (!have) return 0;
    for (int i = 0; i < 5; i++) good &= SUCCEEDED(i ? OD.CreatePixelShader(g_dev, p[i], n[i], NULL, &RF.p[i - 1]) : OD.CreateVertexShader(g_dev, p[i], n[i], NULL, &RF.v));
    RF.all = good ? 1 : -1;
    logf_("Quick reflections: shaders %s", good ? "ready" : "not usable");
    return good;
}
// Makes the mask from this pass's own inputs, when the lights didn't make one in this frame.
static int reflectMask(ID3D11RenderTargetView *rt, ID3D11Buffer *view, UINT first, UINT count, ID3D11ShaderResourceView *mat, const D3D11_VIEWPORT *vp) {
    if (B.n || !batchReady()) return 0;
    ID3D11DeviceContext4_PSGetSamplers(g_ctx4, 0, 1, &B.smp);
    B.rt = rt; B.view = view; B.viewFirst = first; B.viewCount = count; B.sv[2] = mat; B.vp = *vp;
    int ok = makeMask();
    if (B.smp) ID3D11SamplerState_Release(B.smp);
    B.rt = NULL; B.view = NULL; B.sv[2] = NULL; B.smp = NULL;
    return ok;
}
// 1: drawn completely, 2: only the special surfaces are left for the game's shader (the mask is set), 0: the game draws all.
static int reflectDraw(void) {
    ID3D11DeviceContext4 *c = g_ctx4;
    if (!reflectReady() || !reflectShaders()) { g_rfOwn++; return 0; }
    ID3D11RenderTargetView *rt[2] = { 0 };
    ID3D11DepthStencilView *dv = NULL;
    ID3D11ShaderResourceView *sv[15] = { 0 };
    ID3D11Buffer *cb[6] = { 0 };
    UINT f[6] = { 0 }, n[6] = { 0 }, nv = 1;
    D3D11_VIEWPORT vp = { 0 };
    const char *no = NULL;
    int res = 0;
    ID3D11DeviceContext4_OMGetRenderTargets(c, 2, rt, &dv);
    ID3D11DeviceContext4_PSGetShaderResources(c, 0, 15, sv);
    ID3D11DeviceContext4_PSGetConstantBuffers1(c, 0, 6, cb, f, n);
    ID3D11DeviceContext4_RSGetViewports(c, &nv, &vp);
    static const int need[] = { 0, 1, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14 };
    for (size_t i = 0; i < sizeof need / sizeof *need; i++) if (!sv[need[i]]) no = "inputs missing";
    for (int i = 0; i < 5; i++) if (!cb[i]) no = "settings missing";
    if (!rt[0] || rt[1] || dv) no = "other targets";
    if (!g_lightOn) no = "the fast light is off";  // it is what finds special surfaces
    // The quick pass covers the whole viewport; the game's must do the same.
    if (nv != 1 || vp.TopLeftX != 0 || vp.TopLeftY != 0 || (u32)vp.Width != g_rtw || (u32)vp.Height != g_rth) no = "viewport";
    if (!no && !tiny(sv[11])) no = "directional highlights in use";
    UINT first = 0;
    ID3D11Resource *shRes = NULL;
    if (!no) {
        D3D11_SHADER_RESOURCE_VIEW_DESC d;
        ID3D11ShaderResourceView_GetDesc(sv[0], &d);
        ID3D11ShaderResourceView_GetResource(sv[0], &shRes);
        D3D11_RESOURCE_DIMENSION dim;
        ID3D11Resource_GetType(shRes, &dim);
        if (dim != D3D11_RESOURCE_DIMENSION_BUFFER || (d.ViewDimension != D3D11_SRV_DIMENSION_BUFFER && d.ViewDimension != D3D11_SRV_DIMENSION_BUFFEREX)) no = "sky light in another form";
        else {
            D3D11_BUFFER_DESC bd;
            ID3D11Buffer_GetDesc((ID3D11Buffer *)shRes, &bd);
            first = d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER ? d.Buffer.FirstElement : d.BufferEx.FirstElement;
            if (bd.StructureByteStride != 16 || (first + 8) * 16 > bd.ByteWidth) no = "sky light in another form";
        }
    }
    int special = g_rfSpecial || (B.dev == (void *)g_dev && B.special_ > 0);
    if (!no && special && g_maskFrame != g_frame + 1) reflectMask(rt[0], cb[1], f[1], n[1], sv[8], &vp);
    int masked = special && g_maskFrame == g_frame + 1 && B.mask_ && B.maskW == g_rtw && B.maskH == g_rth;
    if (!no && special && !masked) no = "special surfaces without a mask";
    if (!no) {
        // recorded as one job under the game's name
        ownJob(&(OwnJob){ .type = DRAWINST, .a = 3, .b = (u32)masked, .ps = REFLECT_PS, .w = g_rtw, .h = g_rth, .fmt = g_rtfmt });
        D3D11_BOX x = { first * 16, 0, 0, first * 16 + 128, 1, 1 };
        ID3D11DeviceContext4_CopySubresourceRegion(c, (ID3D11Resource *)RF.sh, 0, 0, 0, 0, shRes, 0, &x);
        // What is changed here is put back below.
        ID3D11VertexShader *vs = NULL; ID3D11PixelShader *ps = NULL; ID3D11SamplerState *s7 = NULL; ID3D11RasterizerState *rs = NULL; ID3D11DepthStencilState *ds = NULL;
        ID3D11Buffer *v1 = NULL; ID3D11ShaderResourceView *v13[2] = { 0 }; D3D11_PRIMITIVE_TOPOLOGY topo; UINT vf = 0, vn = 0, ref = 0;
        ID3D11DeviceContext4_VSGetShader(c, &vs, NULL, NULL);
        ID3D11DeviceContext4_PSGetShader(c, &ps, NULL, NULL);
        ID3D11DeviceContext4_PSGetSamplers(c, 7, 1, &s7);
        ID3D11DeviceContext4_RSGetState(c, &rs);
        ID3D11DeviceContext4_OMGetDepthStencilState(c, &ds, &ref);
        ID3D11DeviceContext4_VSGetConstantBuffers1(c, 1, 1, &v1, &vf, &vn);
        ID3D11DeviceContext4_VSGetShaderResources(c, 13, 2, v13);
        ID3D11DeviceContext4_IAGetPrimitiveTopology(c, &topo);
        ID3D11DeviceContext4_VSSetShader(c, RF.v, NULL, 0);
        ID3D11DeviceContext4_VSSetConstantBuffers1(c, 1, 1, &cb[1], &f[1], &n[1]);
        ID3D11DeviceContext4_VSSetShaderResources(c, 13, 2, &sv[13]);
        ID3D11DeviceContext4_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext4_PSSetShader(c, RF.p[!tiny(sv[14]) + 2 * !tiny(sv[13])], NULL, 0);
        ID3D11DeviceContext4_PSSetConstantBuffers(c, 5, 1, &RF.sh);
        ID3D11DeviceContext4_PSSetSamplers(c, 7, 1, &RF.smp);
        ID3D11DeviceContext4_RSSetState(c, RF.rs);
        if (masked) { ID3D11DeviceContext4_OMSetRenderTargets(c, 1, rt, B.mask_); ID3D11DeviceContext4_OMSetDepthStencilState(c, RF.fast, 0); }
        ID3D11DeviceContext4_Draw(c, 3, 0);
        ID3D11DeviceContext4_VSSetShader(c, vs, NULL, 0);
        ID3D11DeviceContext4_VSSetConstantBuffers1(c, 1, 1, &v1, &vf, &vn);
        ID3D11DeviceContext4_VSSetShaderResources(c, 13, 2, v13);
        ID3D11DeviceContext4_IASetPrimitiveTopology(c, topo);
        ID3D11DeviceContext4_PSSetShader(c, ps, NULL, 0);
        ID3D11DeviceContext4_PSSetConstantBuffers1(c, 5, 1, &cb[5], &f[5], &n[5]);
        ID3D11DeviceContext4_PSSetSamplers(c, 7, 1, &s7);
        ID3D11DeviceContext4_RSSetState(c, rs);
        ID3D11DeviceContext4_OMSetDepthStencilState(c, ds, ref);
        if (masked) ID3D11DeviceContext4_OMSetRenderTargets(c, 1, rt, NULL);
        ownEnd();
        if (vs) ID3D11VertexShader_Release(vs);
        if (ps) ID3D11PixelShader_Release(ps);
        if (s7) ID3D11SamplerState_Release(s7);
        if (rs) ID3D11RasterizerState_Release(rs);
        if (ds) ID3D11DepthStencilState_Release(ds);
        if (v1) ID3D11Buffer_Release(v1);
        for (int i = 0; i < 2; i++) if (v13[i]) ID3D11ShaderResourceView_Release(v13[i]);
        res = masked ? 2 : 1;
        g_rfFast++;
        static int kinds;
        int kind = 1 << (!tiny(sv[14]) + 2 * !tiny(sv[13]) + 4 * masked);
        if (!(kinds & kind)) { kinds |= kind; logf_("Quick reflections in use: ambient occlusion %s, screen reflections %s, special surfaces %s", tiny(sv[14]) ? "off" : "on", tiny(sv[13]) ? "off" : "on", masked ? "in view" : "none"); }
    } else {
        g_rfOwn++;
        if (RF.told++ < 10) logf_("Reflections drawn by the game: %s", no);
    }
    if (shRes) ID3D11Resource_Release(shRes);
    for (int i = 0; i < 2; i++) if (rt[i]) ID3D11RenderTargetView_Release(rt[i]);
    if (dv) ID3D11DepthStencilView_Release(dv);
    for (int i = 0; i < 15; i++) if (sv[i]) ID3D11ShaderResourceView_Release(sv[i]);
    for (int i = 0; i < 6; i++) if (cb[i]) ID3D11Buffer_Release(cb[i]);
    return res;
}
