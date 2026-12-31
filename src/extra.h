// Work that changes nothing in the picture, left out or done a cheaper way. Included by main.c.
// data_quick_clear=1  clears buffers to 0 by copying zeros into them: the driver's own clear takes 34 microseconds per 64 KB.
// pass_skip_copies=1     full-screen passes that only hand the picture on: the outline pass with nothing marked, the composition with an empty transparency layer and
//                a multiplication with white. They aren't drawn; whoever reads their result in this frame gets the picture they would have copied.
#define X_OUTLINE 0x8c76b8d80724027bull
#define X_COMPOSE 0x32d2cbce8ff0aaa2ull
#define X_AO      0xd577394a1f1449f2ull

static struct {
    void *dev;
    ID3D11Buffer *zero;
    struct { ID3D11Resource *r; int state; ID3D11Resource *read; u64 asked; } white[32]; int whites;     // 1x1 pictures: 0 asked, 1 white, 2 something else
    struct { void *dst; ID3D11Resource *src, *keep; } alias[4]; int nAlias;                               // dst was not drawn: it would hold what src holds
    void *empty;                                                                                         // target that was cleared to "nothing in front" and not drawn to since
    struct { ID3D11Resource *r; ID3D11ShaderResourceView *v; DXGI_FORMAT f; } view[8]; int views;
    ID3D11ShaderResourceView *was[16]; u32 changed; int cs;                                               // inputs to put back after the job
} XT;
#define X_ZERO (1u << 20)

static void xForget(void) {
    for (int i = 0; i < XT.whites; i++) { ID3D11Resource_Release(XT.white[i].r); if (XT.white[i].read) ID3D11Resource_Release(XT.white[i].read); }
    for (int i = 0; i < XT.nAlias; i++) { ID3D11Resource_Release(XT.alias[i].src); ID3D11Resource_Release(XT.alias[i].keep); }
    for (int i = 0; i < XT.views; i++) ID3D11ShaderResourceView_Release(XT.view[i].v);
    if (XT.zero) ID3D11Buffer_Release(XT.zero);
    memset(&XT, 0, sizeof XT); XT.dev = g_dev;
}
static void xReady(void) { if (XT.dev != (void *)g_dev) xForget(); }

// ---------- clearing ----------
static int xClear(ID3D11UnorderedAccessView *v, const UINT *f) {   // 1: done
    if (!v || f[0] | f[1] | f[2] | f[3]) return 0;
    xReady();
    D3D11_UNORDERED_ACCESS_VIEW_DESC d; ID3D11Resource *r = NULL; D3D11_BUFFER_DESC b; int done = 0;
    ID3D11UnorderedAccessView_GetDesc(v, &d);
    if (d.ViewDimension != D3D11_UAV_DIMENSION_BUFFER || d.Buffer.FirstElement) return 0;
    ID3D11UnorderedAccessView_GetResource(v, &r);
    ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &b);
    u32 size = d.Format == DXGI_FORMAT_UNKNOWN ? b.StructureByteStride : d.Format == DXGI_FORMAT_R32_TYPELESS || d.Format == DXGI_FORMAT_R32_UINT || d.Format == DXGI_FORMAT_R32_FLOAT || d.Format == DXGI_FORMAT_R32_SINT ? 4 : 0;
    if (size && d.Buffer.NumElements * size == b.ByteWidth && b.ByteWidth <= X_ZERO && !(d.Buffer.Flags & (D3D11_BUFFER_UAV_FLAG_APPEND | D3D11_BUFFER_UAV_FLAG_COUNTER))) {
        if (!XT.zero) { D3D11_BUFFER_DESC z = { X_ZERO, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 }; void *p = calloc(1, X_ZERO); D3D11_SUBRESOURCE_DATA s = { p, 0, 0 }; if (!p || FAILED(OD.CreateBuffer(g_dev, &z, &s, &XT.zero))) XT.zero = NULL; free(p); }
        D3D11_BOX x = { 0, 0, 0, b.ByteWidth, 1, 1 };
        if (XT.zero) { ID3D11DeviceContext4_CopySubresourceRegion(g_ctx4, r, 0, 0, 0, 0, (ID3D11Resource *)XT.zero, 0, &x); done = 1; g_xClears++; }
    }
    ID3D11Resource_Release(r);
    return done;
}

// ---------- passes that change nothing ----------
static int xTex(ID3D11ShaderResourceView *v, D3D11_TEXTURE2D_DESC *t, ID3D11Resource **res) {  // 1: a simple 2D picture; res isn't kept alive
    ID3D11Resource *r = NULL; D3D11_RESOURCE_DIMENSION dim;
    if (!v) return 0;
    ID3D11ShaderResourceView_GetResource(v, &r); ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, t);
    if (res) *res = r;
    ID3D11Resource_Release(r);
    return dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D && t->SampleDesc.Count == 1;
}
// Is it a 1x1 picture that is white? (Drawing to it makes it forgotten, see xJob.) Asked once, answered a few frames later.
static int xWhite(ID3D11ShaderResourceView *v) {
    D3D11_TEXTURE2D_DESC t; ID3D11Resource *r;
    if (!xTex(v, &t, &r) || t.Width != 1 || t.Height != 1 || t.BindFlags & D3D11_BIND_UNORDERED_ACCESS) return 0;
    for (int i = 0; i < XT.whites; i++) if (XT.white[i].r == r) {
        if (XT.white[i].read && g_frame > XT.white[i].asked + 4) {
            D3D11_MAPPED_SUBRESOURCE m; HRESULT h = ID3D11DeviceContext4_Map(g_ctx4, XT.white[i].read, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
            if (h == DXGI_ERROR_WAS_STILL_DRAWING) return 0;
            if (SUCCEEDED(h)) { u32 c = *(u32 *)m.pData; XT.white[i].state = c == 0xffffffff ? 1 : 2; ID3D11DeviceContext4_Unmap(g_ctx4, XT.white[i].read, 0); logf_("Placeholder picture %d: %08x", i, c); }
            ID3D11Resource_Release(XT.white[i].read); XT.white[i].read = NULL;
        }
        return XT.white[i].state == 1;
    }
    if (XT.whites == 32 || (t.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS && t.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS && t.Format != DXGI_FORMAT_R8G8B8A8_UNORM && t.Format != DXGI_FORMAT_B8G8R8A8_UNORM)) return 0;
    ID3D11Resource *s = NULL; D3D11_TEXTURE2D_DESC q = t; q.Usage = D3D11_USAGE_STAGING; q.BindFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; q.MiscFlags = 0;
    if (FAILED(ID3D11Device3_CreateTexture2D(g_dev, &q, NULL, (ID3D11Texture2D **)&s))) return 0;
    ID3D11DeviceContext4_CopyResource(g_ctx4, s, r);
    ID3D11Resource_AddRef(r);
    XT.white[XT.whites].r = r; XT.white[XT.whites].read = s; XT.white[XT.whites].asked = g_frame; XT.white[XT.whites++].state = 0;
    return 0;
}
static void xDrop(int i) { ID3D11Resource_Release(XT.alias[i].src); ID3D11Resource_Release(XT.alias[i].keep); XT.alias[i] = XT.alias[--XT.nAlias]; }
static void idFrame(void);
static void xFrame(void) { idFrame(); while (XT.nAlias) xDrop(0); XT.empty = NULL; }          // nobody has asked for them any more
static ID3D11Resource *xSource(void *r) { for (int i = 0; i < XT.nAlias; i++) if (XT.alias[i].dst == r) return XT.alias[i].src; return NULL; }
// Something else needs the picture itself, or its source is about to change: now it is copied after all.
static void xMake(void *r, int source) {
    for (int i = 0; i < XT.nAlias; i++) if (source ? (void *)XT.alias[i].src == r : XT.alias[i].dst == r) {
        ID3D11DeviceContext4_CopyResource(g_ctx4, XT.alias[i].keep, XT.alias[i].src);
        g_xCopied++; xDrop(i--);
    }
}
static void xWritten(void *r) { for (int i = 0; i < XT.nAlias; i++) if (XT.alias[i].dst == r) xDrop(i--); xMake(r, 1); if (XT.empty == r) XT.empty = NULL; }
// The picture the target of this draw would get is the one behind `v`. Returns 1 when the draw can be left out.
static int xAlias(ID3D11ShaderResourceView *v) {
    D3D11_TEXTURE2D_DESC a, b; ID3D11Resource *src, *dst = NULL; ID3D11RenderTargetView *rt[2] = { 0 }; UINT nv = 1; D3D11_VIEWPORT vp = { 0 }; int ok = 0;
    ID3D11DeviceContext4_OMGetRenderTargets(g_ctx4, 2, rt, NULL); ID3D11DeviceContext4_RSGetViewports(g_ctx4, &nv, &vp);
    if (rt[0] && !rt[1] && xTex(v, &a, &src)) {
        D3D11_RESOURCE_DIMENSION dim;
        ID3D11RenderTargetView_GetResource(rt[0], &dst); ID3D11Resource_GetType(dst, &dim);
        if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
            ID3D11Texture2D_GetDesc((ID3D11Texture2D *)dst, &b);
            ID3D11Resource *first = xSource(src); if (first) src = first;            // a chain: what counts is the picture at its start
            ok = src != dst && a.Width == b.Width && a.Height == b.Height && a.Format == b.Format && a.MipLevels == 1 && b.MipLevels == 1 && a.ArraySize == 1 && b.ArraySize == 1 && b.SampleDesc.Count == 1 &&
                 (a.Format == DXGI_FORMAT_R11G11B10_FLOAT) && vp.TopLeftX == 0 && vp.TopLeftY == 0 && (u32)vp.Width == b.Width && (u32)vp.Height == b.Height && XT.nAlias < 4;
            if (ok) { xWritten(dst); XT.alias[XT.nAlias].dst = dst; XT.alias[XT.nAlias].keep = dst; XT.alias[XT.nAlias++].src = src; ID3D11Resource_AddRef(src); ID3D11Resource_AddRef(dst); g_xPassed++; }
        }
        ID3D11Resource_Release(dst);
    }
    for (int i = 0; i < 2; i++) if (rt[i]) ID3D11RenderTargetView_Release(rt[i]);
    return ok;
}
static ID3D11ShaderResourceView *xView(ID3D11Resource *r, ID3D11ShaderResourceView *like) {
    D3D11_SHADER_RESOURCE_VIEW_DESC d; ID3D11ShaderResourceView_GetDesc(like, &d);
    for (int i = 0; i < XT.views; i++) if (XT.view[i].r == r && XT.view[i].f == d.Format) return XT.view[i].v;
    if (XT.views == 8) { for (int i = 0; i < 8; i++) ID3D11ShaderResourceView_Release(XT.view[i].v); XT.views = 0; }
    ID3D11ShaderResourceView *v = NULL;
    if (FAILED(ID3D11Device3_CreateShaderResourceView(g_dev, r, &d, &v))) return NULL;
    XT.view[XT.views].r = r; XT.view[XT.views].f = d.Format; XT.view[XT.views++].v = v;   // the view keeps the picture alive
    return v;
}
static void idBack(void);
static void xBack(void) {      // after the job: the game's own inputs again
    idBack();
    for (UINT i = 0; i < 16; i++) if (XT.changed >> i & 1) { if (XT.cs) ID3D11DeviceContext4_CSSetShaderResources(g_ctx4, i, 1, &XT.was[i]); else ID3D11DeviceContext4_PSSetShaderResources(g_ctx4, i, 1, &XT.was[i]); ID3D11ShaderResourceView_Release(XT.was[i]); }
    XT.changed = 0;
}
static int g_xSet;
// Called before every job. Returns 1 when it is left out.
static int xJob(u32 type, u32 n) {
    int draw = type <= DRAWIND, compute = type == DISPATCH || type == DISPATCHIND;
    xReady();
    if (type == CLEARRTV) return 0;                      // see xCleared
    if (draw && XT.empty && (g_rtRes == XT.empty || g_nrt > 1)) XT.empty = NULL;
    if (draw && g_rtw == 1 && g_rth == 1) for (int i = 0; i < XT.whites; i++) if ((void *)XT.white[i].r == g_rtRes) XT.white[i].state = 2;
    if (draw && XT.nAlias && g_rtRes) xWritten(g_rtRes);
    ID3D11ShaderResourceView *sv[16] = { 0 }; int res = 0;
    if (draw && (g_ps == X_AO || g_ps == X_OUTLINE || g_ps == X_COMPOSE)) {
        D3D11_TEXTURE2D_DESC t; ID3D11Resource *r = NULL;
        ID3D11DeviceContext4_PSGetShaderResources(g_ctx4, 0, 16, sv);
        if (g_ps == X_AO) res = xWhite(sv[1]);
        else if (g_ps == X_OUTLINE) { int all = 1; float fade[1][4]; ID3D11Buffer *cb = NULL; for (int i = 0; i < 9 && all; i++) all = tiny(sv[i]);   // no picture of marked objects
            ID3D11DeviceContext4_PSGetConstantBuffers(g_ctx4, 2, 1, &cb);
            if (all && cbPeek(cb, 27, 1, fade) && fade[0][0] == 0) res = xAlias(sv[9]);        // the same shader can fade the picture to a colour
            if (cb) ID3D11Buffer_Release(cb); }
        else if (xTex(sv[1], &t, &r) && XT.empty == (void *)r && tiny(sv[3]) && xWhite(sv[2])) {
            float s[6][4]; ID3D11Buffer *cb = NULL; ID3D11DeviceContext4_PSGetConstantBuffers(g_ctx4, 0, 1, &cb);
            if (cbPeek(cb, 0, 6, s) && s[5][2] == 0 && s[0][2] == 0 && s[0][3] == 0 && fabsf(s[0][0] * (float)g_rtw - 1) < 1e-4f && fabsf(s[0][1] * (float)g_rth - 1) < 1e-4f) res = xAlias(sv[0]);   // pixel for pixel
            if (cb) ID3D11Buffer_Release(cb); }
        for (int i = 0; i < 16; i++) if (sv[i]) ID3D11ShaderResourceView_Release(sv[i]);
        if (res) { if (g_ps == X_AO) g_xPassed++; return 1; }
    }
    if (!XT.nAlias || !(compute || (draw && (n <= 6 || type == DRAW || type == DRAWINST)))) return 0;
    if (compute) {
        ID3D11UnorderedAccessView *u[8] = { 0 }; ID3D11DeviceContext4_CSGetUnorderedAccessViews(g_ctx4, 0, 8, u);
        for (int i = 0; i < 8; i++) if (u[i]) { ID3D11Resource *r; ID3D11UnorderedAccessView_GetResource(u[i], &r); xWritten(r); ID3D11Resource_Release(r); ID3D11UnorderedAccessView_Release(u[i]); }
        ID3D11DeviceContext4_CSGetShaderResources(g_ctx4, 0, 16, sv);
    } else ID3D11DeviceContext4_PSGetShaderResources(g_ctx4, 0, 16, sv);
    XT.cs = compute; XT.changed = 0;
    for (UINT i = 0; i < 16; i++) if (sv[i]) {
        ID3D11Resource *r; ID3D11ShaderResourceView_GetResource(sv[i], &r); ID3D11Resource *s = xSource(r); ID3D11Resource_Release(r);
        ID3D11ShaderResourceView *v = s && (compute || g_rtRes != (void *)s) ? xView(s, sv[i]) : NULL;
        if (s && !v) xMake(r, 0);
        if (v) { if (compute) ID3D11DeviceContext4_CSSetShaderResources(g_ctx4, i, 1, &v); else ID3D11DeviceContext4_PSSetShaderResources(g_ctx4, i, 1, &v); XT.was[i] = sv[i]; XT.changed |= 1u << i; g_xSet = 1; } else ID3D11ShaderResourceView_Release(sv[i]);
    }
    return 0;
}
static void xCleared(ID3D11RenderTargetView *v, const FLOAT *f) {
    ID3D11Resource *r = NULL; if (!v) return;
    ID3D11RenderTargetView_GetResource(v, &r);
    xReady(); if (XT.nAlias) xWritten(r);
    if (f[0] == 0 && f[1] == 0 && f[2] == 0 && f[3] == 1) { D3D11_RENDER_TARGET_VIEW_DESC d; ID3D11RenderTargetView_GetDesc(v, &d); if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) XT.empty = r; } else if (XT.empty == (void *)r) XT.empty = NULL;
    ID3D11Resource_Release(r);
}
static void xCopy(ID3D11Resource *d, ID3D11Resource *s) { if (s) xMake(s, 0); if (d) xWritten(d); }
