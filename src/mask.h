// Special surfaces (thin, skin, hair, ...) and the fast light: a depth picture marks their pixels. The fast light leaves them out, and the
// game's own light draws go through maskOn/maskOff, so they only draw those. Included by batch.h.
static u64 g_maskFrame;  // frame the mask was made in, plus 1
static int makeMask(void) {
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11Resource *r = NULL;
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_TEXTURE2D_DESC t = { 0 };
    ID3D11RenderTargetView_GetResource(B.rt, &r);
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &t);
    ID3D11Resource_Release(r);
    if (!t.Width || t.SampleDesc.Count != 1 || t.ArraySize != 1 || t.MipLevels != 1) return 0;
    if (!B.mask_ || B.maskW != t.Width || B.maskH != t.Height) {
        if (B.mask_) ID3D11DepthStencilView_Release(B.mask_);
        B.mask_ = NULL;
        D3D11_TEXTURE2D_DESC d = { t.Width, t.Height, 1, 1, DXGI_FORMAT_D32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0 };
        ID3D11Texture2D *z = NULL;
        if (FAILED(ID3D11Device3_CreateTexture2D(g_dev, &d, NULL, &z))) return 0;
        HRESULT h = ID3D11Device3_CreateDepthStencilView(g_dev, (ID3D11Resource *)z, NULL, &B.mask_);
        ID3D11Texture2D_Release(z);
        if (FAILED(h)) { B.mask_ = NULL; return 0; }
        B.maskW = t.Width; B.maskH = t.Height;
    }
    ID3DDeviceContextState *prev = NULL;
    ID3D11ShaderResourceView *none = NULL;
    struct { u32 t[4]; float r[4]; } job = { { 0 }, { B.vp.Width, B.vp.Height, 1 / B.vp.Width, 1 / B.vp.Height } };
    ID3D11Buffer *b[2] = { B.view, B.jobT[0] };
    UINT f[2] = { B.viewFirst, 0 }, m[2] = { B.viewCount, 16 };
    ID3D11DeviceContext4_SwapDeviceContextState(c, B.own, &prev);
    ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)B.jobT[0], 0, NULL, &job, 0, 0);
    ID3D11DeviceContext4_ClearDepthStencilView(c, B.mask_, D3D11_CLEAR_DEPTH, 1, 0);
    ID3D11DeviceContext4_OMSetRenderTargets(c, 0, NULL, B.mask_);
    ID3D11DeviceContext4_OMSetDepthStencilState(c, B.dsMark, 0);
    ID3D11DeviceContext4_RSSetState(c, B.rs);
    ID3D11DeviceContext4_RSSetViewports(c, 1, &B.vp);
    ID3D11DeviceContext4_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext4_VSSetShader(c, B.maskV, NULL, 0);
    ID3D11DeviceContext4_PSSetShader(c, B.maskP, NULL, 0);
    ID3D11DeviceContext4_PSSetConstantBuffers1(c, 0, 2, b, f, m);
    ID3D11DeviceContext4_PSSetShaderResources(c, 4, 1, &B.sv[2]);
    ID3D11DeviceContext4_PSSetSamplers(c, 1, 1, &B.smp);
    ID3D11DeviceContext4_Draw(c, 3, 0);
    ID3D11DeviceContext4_PSSetShaderResources(c, 4, 1, &none);
    ID3D11DeviceContext4_OMSetRenderTargets(c, 0, NULL, NULL);
    ID3D11DeviceContext4_SwapDeviceContextState(c, prev, NULL);
    if (prev) ID3DDeviceContextState_Release(prev);
    g_maskFrame = g_frame + 1;
    return 1;
}
static struct { ID3D11RenderTargetView *rt; ID3D11DepthStencilView *z; ID3D11DepthStencilState *ds; UINT ref; } MK;
static int g_maskOn;
static void maskOnWith(ID3D11DepthStencilState *how) {
    ID3D11DeviceContext4_OMGetRenderTargets(g_ctx4, 1, &MK.rt, &MK.z);
    ID3D11DeviceContext4_OMGetDepthStencilState(g_ctx4, &MK.ds, &MK.ref);
    ID3D11DeviceContext4_OMSetRenderTargets(g_ctx4, 1, &MK.rt, B.mask_);
    ID3D11DeviceContext4_OMSetDepthStencilState(g_ctx4, how, 0);
    g_maskOn = 1;
}
static void maskOn(void) { maskOnWith(B.dsOwn); }
static void maskOff(void) {
    ID3D11DeviceContext4_OMSetRenderTargets(g_ctx4, 1, &MK.rt, MK.z);
    ID3D11DeviceContext4_OMSetDepthStencilState(g_ctx4, MK.ds, MK.ref);
    if (MK.rt) ID3D11RenderTargetView_Release(MK.rt);
    if (MK.z) ID3D11DepthStencilView_Release(MK.z);
    if (MK.ds) ID3D11DepthStencilState_Release(MK.ds);
    memset(&MK, 0, sizeof MK);
    g_maskOn = 0;
}
