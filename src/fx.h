// Picture effects that can be switched off: each one reads the picture, changes it and writes it to a new texture.
// Off means the picture is copied unchanged instead. Included by main.c.
static void *g_rtRes, *g_lastRt;  // current colour target, and that of the previous draw; only compared, never used
static ID3D11RenderTargetView *g_backView;

static int isFx(u64 h) {
    for (int i = 0; i < g_fxCount; i++) if (h && g_fx[i] == h) return 1;
    return 0;
}

// Copies the previous draw's target to the current one, but only when the effect really reads that texture.
static int copyInstead(void) {
    ID3D11RenderTargetView *rv = NULL;
    ID3D11ShaderResourceView *sv[16] = { 0 };
    ID3D11Resource *dst = NULL;
    int done = 0;
    ID3D11DeviceContext4_OMGetRenderTargets(g_ctx4, 1, &rv, NULL);
    if (!rv) return 0;
    ID3D11RenderTargetView_GetResource(rv, &dst);
    ID3D11DeviceContext4_PSGetShaderResources(g_ctx4, 0, 16, sv);
    for (int i = 0; i < 16; i++) {
        if (!sv[i]) continue;
        ID3D11Resource *src = NULL;
        ID3D11ShaderResourceView_GetResource(sv[i], &src);
        if (!done && src && src == g_lastRt && src != dst) {
            D3D11_RESOURCE_DIMENSION a, b;
            D3D11_TEXTURE2D_DESC x, y;
            ID3D11Resource_GetType(src, &a);
            ID3D11Resource_GetType(dst, &b);
            if (a == D3D11_RESOURCE_DIMENSION_TEXTURE2D && b == a) {
                ID3D11Texture2D_GetDesc((ID3D11Texture2D *)src, &x);
                ID3D11Texture2D_GetDesc((ID3D11Texture2D *)dst, &y);
                if (x.Width == y.Width && x.Height == y.Height && x.Format == y.Format && x.MipLevels == y.MipLevels &&
                    x.ArraySize == y.ArraySize && x.SampleDesc.Count == y.SampleDesc.Count) {
                    if (g_xOn[XO_STRAIGHT] && xAlias(sv[i])) {} else { if (g_xOn[XO_STRAIGHT]) xCopy(dst, src); ID3D11DeviceContext4_CopyResource(g_ctx4, dst, src); }
                    done = 1;
                }
            }
        }
        if (src) ID3D11Resource_Release(src);
        ID3D11ShaderResourceView_Release(sv[i]);
    }
    ID3D11Resource_Release(dst);
    ID3D11RenderTargetView_Release(rv);
    static int logged;
    if (!done && logged++ < 10) logf_("Effect %016llx could not be replaced by a copy, drawn normally", (unsigned long long)g_ps);
    return done;
}
