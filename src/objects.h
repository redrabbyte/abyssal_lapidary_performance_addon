// Objects (model_place_once=1).
// 1. The game's vertex shaders work out where an object stands again for every single point. Here that is done once per copy, for the whole list of copies
//    at a time (recipes\objects\place.hlsl), and quicker vertex shaders get it as a second stream of points. The steps are the same, so every point lands
//    on the same spot to the last bit, and draws with and without this can be mixed (a depth that is off by a hair would leave holes).
//    Which entry a draw starts with stands in a small list the game sends each frame; it is noted as it passes by (objUpdate).
//    The cutting plane, which the game has off, is left out when its value is known to be 0 (objPlane).
// 2. Water: about 50,000 triangles, drawn twice per frame by the game even when all of it is hidden. A box round it is tested against the finished depth
//    picture in every frame; when three tests in a row saw nothing, it is left out until one sees something.
// Included by main.c.
#define OB_MAX 16384                             // places in the list of copies
#define OB_SIZE 80                               // bytes each
#define OB_STREAM 15                             // stream for them, not used by the game
#define OB_LISTS 8
#define OB_HEAVY 8
#define OB_GROW 60.f                             // added to the box on all sides (cm): waves, and to notice it a bit early
#define OB_PLACE 0x0b1ec70000000001ull           // names in the log
#define OB_BOX 0x0b1ec70000000002ull
typedef struct { ID3D11Buffer *b; u32 *v, valid, size; u64 used; } ObList;   // v: what the game wrote, NULL: not such a list; valid: entries known
typedef struct { ID3D11Buffer *vb; u32 n, start; int hide, zeros, have, busy, head, drop; u64 seen, asked; float lo[3], hi[3]; ID3D11Buffer *read; ID3D11Query *q[4]; } ObHeavy;
static struct {
    void *dev;
    int ok, bad, kind, myVs, myIl, bound, dirty, clip, runs, lists, heavies;
    u64 frame;
    u32 placed, top, want;                       // entries placed, needed in this frame, to be placed next time
    ID3D11ComputeShader *place;
    ID3D11VertexShader *vs[12], *box, *gvs;      // gvs, gil: what the game has set
    ID3D11InputLayout *il[6], *boxIl, *gil;
    ID3D11Buffer *inst, *cnt, *boxCb;
    ID3D11UnorderedAccessView *uav;
    ID3D11DepthStencilState *dss;
    ID3D11RasterizerState *rs;
    struct { void *b; UINT first, num; } cb[2], pcb[2];  // set by the game; as of the last placing. Only compared
    void *sv[3], *psv[3], *res[5];
    void *vb, *vb0;
    UINT off, stride, off0, stride0;
    ObList l[OB_LISTS];
    ObHeavy h[OB_HEAVY];
    struct { ID3D11Buffer *b; u32 *v, n; u64 frame; double next; } chk;  // from time to time: is the noted list what the chip has?
} OB = { .kind = -1 };
static int g_obSet; static u32 g_obAt;           // the current draw uses the quick shader and starts at this entry
static u64 g_obQuick, g_obOwn, g_obRuns, g_obLen, g_obClip, g_obHid, g_obSeen, g_obChecks, g_obWrong;
static const u64 kObj[8] = { 0x777e70b29eede5f5ull, 0xd48308306039047aull, 0x43a87e63ed813201ull, 0x335d2e1256aba8c5ull, 0x08c93b9a7907ba69ull, 0x70eee4cec666b888ull,
                             0xd3596ed288658c90ull, 0x6f384af3a1a0d9b3ull };  // the last two: water, motion and material pass
#define FREE(T, x) do { if (x) { T##_Release(x); x = NULL; } } while (0)

// ---------- what the game sets ----------
static void objVS(ID3D11VertexShader *s) {
    if (s) ID3D11VertexShader_AddRef(s);
    FREE(ID3D11VertexShader, OB.gvs);
    OB.gvs = s; OB.myVs = 0; OB.kind = -1;
    for (int i = 0; i < 8 && s; i++) if (g_vs == kObj[i]) OB.kind = i;
}
static void objIL(ID3D11InputLayout *l) { if (l) ID3D11InputLayout_AddRef(l); FREE(ID3D11InputLayout, OB.gil); OB.gil = l; OB.myIl = 0; }
static void objVB(UINT s, UINT n, ID3D11Buffer *const *b, const UINT *st, const UINT *o) {
    if (!b || !st || !o) { if (s <= 1) OB.vb = OB.vb0 = NULL; return; }
    if (!s && n) { OB.vb0 = b[0]; OB.stride0 = st[0]; OB.off0 = o[0]; }
    if (s <= 1 && s + n > 1) { OB.vb = b[1 - s]; OB.stride = st[1 - s]; OB.off = o[1 - s]; }
    if (s + n > OB_STREAM) OB.bound = 0;
}
static void objSRV(UINT s, UINT n, ID3D11ShaderResourceView *const *v) { for (UINT i = s; v && i < 3 && i < s + n; i++) OB.sv[i] = v[i - s]; }
static void objCB(UINT s, UINT n, ID3D11Buffer *const *b, const UINT *f, const UINT *m) {
    for (UINT i = s; b && i < 2 && i < s + n; i++) { OB.cb[i].b = b[i - s]; OB.cb[i].first = f ? f[i - s] : 0; OB.cb[i].num = m ? m[i - s] : 0; }
}
static void objClear(void) {
    FREE(ID3D11VertexShader, OB.gvs); FREE(ID3D11InputLayout, OB.gil);
    OB.kind = -1; OB.myVs = OB.myIl = OB.bound = 0; OB.vb = OB.vb0 = NULL; OB.dirty = 1;
    memset(OB.sv, 0, sizeof OB.sv); memset(OB.cb, 0, sizeof OB.cb);
}
// The game changes a buffer.
static void objTouch(void *r) { for (int i = 0; i < 5; i++) if (r && OB.res[i] == r) OB.dirty = 1; }
static void objSpoil(void *r) { objTouch(r); for (int i = 0; i < OB.lists; i++) if ((void *)OB.l[i].b == r) OB.l[i].valid = 0; }  // in a way that isn't followed
static void objUpdate(void *r, const D3D11_BOX *x, const void *p) {
    objTouch(r);
    for (int i = 0; i < OB.lists; i++) {
        ObList *l = &OB.l[i];
        if ((void *)l->b != r || !l->v) continue;
        u32 a = x ? x->left : 0, e = x ? x->right : l->size;
        if (e > l->size) e = l->size;
        if (a & 3 || a >= e || a / 4 > l->valid) { if (a < e && a / 4 < l->valid) l->valid = a / 4; return; }
        memcpy((char *)l->v + a, p, e - a);
        if (e / 4 > l->valid) l->valid = e / 4;
    }
}
// ---------- setting up ----------
static void objForget(ObHeavy *h) { FREE(ID3D11Buffer, h->vb); FREE(ID3D11Buffer, h->read); for (int i = 0; i < 4; i++) FREE(ID3D11Query, h->q[i]); *h = OB.h[--OB.heavies]; memset(&OB.h[OB.heavies], 0, sizeof *h); }
static void objDropList(ObList *l) { FREE(ID3D11Buffer, l->b); free(l->v); *l = OB.l[--OB.lists]; memset(&OB.l[OB.lists], 0, sizeof *l); }
static int objReady(void) {
    if (OB.dev == (void *)g_dev) return OB.ok;
    while (OB.heavies) objForget(&OB.h[0]);
    while (OB.lists) objDropList(&OB.l[0]);
    FREE(ID3D11ComputeShader, OB.place); FREE(ID3D11VertexShader, OB.box); FREE(ID3D11InputLayout, OB.boxIl);
    for (int i = 0; i < 12; i++) FREE(ID3D11VertexShader, OB.vs[i]);
    for (int i = 0; i < 6; i++) FREE(ID3D11InputLayout, OB.il[i]);
    FREE(ID3D11Buffer, OB.inst); FREE(ID3D11Buffer, OB.cnt); FREE(ID3D11Buffer, OB.boxCb); FREE(ID3D11UnorderedAccessView, OB.uav);
    FREE(ID3D11DepthStencilState, OB.dss); FREE(ID3D11RasterizerState, OB.rs); FREE(ID3D11Buffer, OB.chk.b);
    OB.dev = g_dev; OB.bound = 0; OB.dirty = 1; OB.placed = 0;
    OB.bad = 0;
    char path[MAX_PATH + 60];
    snprintf(path, sizeof path, "%s\\objects-box.cso", g_shaderDir);
    u32 n;
    void *p = rcFile(path, &n);
    D3D11_INPUT_ELEMENT_DESC e[4];
    for (UINT k = 0; k < 4; k++) e[k] = (D3D11_INPUT_ELEMENT_DESC){ "INST", k, DXGI_FORMAT_R32G32B32A32_FLOAT, OB_STREAM, k * 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 };
    int good = p && SUCCEEDED(OD.CreateVertexShader(g_dev, p, n, NULL, &OB.box)) && SUCCEEDED(ID3D11Device3_CreateInputLayout(g_dev, e, 4, p, n, &OB.boxIl));
    free(p);
    D3D11_BUFFER_DESC b = { OB_MAX * OB_SIZE, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_VERTEX_BUFFER, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0 };
    D3D11_UNORDERED_ACCESS_VIEW_DESC u = { .Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER, .Buffer = { 0, OB_MAX * OB_SIZE / 4, D3D11_BUFFER_UAV_FLAG_RAW } };
    good = good && SUCCEEDED(OD.CreateBuffer(g_dev, &b, NULL, &OB.inst)) && SUCCEEDED(ID3D11Device3_CreateUnorderedAccessView(g_dev, (ID3D11Resource *)OB.inst, &u, &OB.uav));
    b = (D3D11_BUFFER_DESC){ 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    good = good && SUCCEEDED(OD.CreateBuffer(g_dev, &b, NULL, &OB.cnt));
    b.ByteWidth = 32;
    good = good && SUCCEEDED(OD.CreateBuffer(g_dev, &b, NULL, &OB.boxCb));
    D3D11_DEPTH_STENCIL_DESC dd = { .DepthEnable = TRUE, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D11_COMPARISON_GREATER_EQUAL };
    D3D11_RASTERIZER_DESC rd = { .FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE };  // also when the camera is inside the box
    good = good && SUCCEEDED(ID3D11Device3_CreateDepthStencilState(g_dev, &dd, &OB.dss)) && SUCCEEDED(ID3D11Device3_CreateRasterizerState(g_dev, &rd, &OB.rs));
    OB.ok = good;
    logf_("Objects: %s", good ? "ready" : "not available, file missing?");
    return good;
}
// Are the shaders for this kind of draw there? They are made from the game's (recipes.h), which takes a moment the first time. Water only needs the places.
static int objShaders(int kind) {
    int i = kind < 6 ? kind : 6;
    if (OB.bad >> i & 1) return 0;
    if (OB.place && (i == 6 || OB.il[i])) return 1;
    u32 n[3];
    const void *p[3] = { rcGet(RI_PLACE, &n[0]), i < 6 ? rcGet(RI_QUICK + i * 2, &n[1]) : NULL, i < 6 ? rcGet(RI_QUICK + i * 2 + 1, &n[2]) : NULL };
    if (!p[0] || (i < 6 && (!p[1] || !p[2]))) return 0;
    int good = OB.place || SUCCEEDED(OD.CreateComputeShader(g_dev, p[0], n[0], NULL, &OB.place));
    if (good && i < 6) {
        D3D11_INPUT_ELEMENT_DESC e[6] = { { "ATTRIBUTE", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
        for (UINT k = 0; k < 5; k++) e[1 + k] = (D3D11_INPUT_ELEMENT_DESC){ "INST", k, DXGI_FORMAT_R32G32B32A32_FLOAT, OB_STREAM, k * 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 };
        good = SUCCEEDED(OD.CreateVertexShader(g_dev, p[1], n[1], NULL, &OB.vs[i * 2])) && SUCCEEDED(OD.CreateVertexShader(g_dev, p[2], n[2], NULL, &OB.vs[i * 2 + 1]))
            && SUCCEEDED(ID3D11Device3_CreateInputLayout(g_dev, e, i < 3 ? 5 : 6, p[1], n[1], &OB.il[i]));
    }
    if (!good) OB.bad |= 1 << i;
    logf_("Objects: shaders for kind %d %s", i, good ? "ready" : "not usable");
    return good;
}
static void objJob(u32 type, u32 a, u64 name) {
    ownJob(&(OwnJob){ .type = type, .a = a, .cs = name });
}

// ---------- placing ----------
// Entry in the list of copies the current draw starts with.
static int objAt(u32 inst, u32 *at) {
    ObList *l = NULL;
    if (!OB.vb || OB.stride & 3 || OB.off & 3) return 0;
    for (int i = 0; i < OB.lists && !l; i++) if ((void *)OB.l[i].b == OB.vb) l = &OB.l[i];
    if (!l) {                                    // it is still set, so it exists
        for (int i = OB.lists - 1; i >= 0; i--) if (OB.frame - OB.l[i].used > 300) objDropList(&OB.l[i]);
        if (OB.lists == OB_LISTS) return 0;
        D3D11_BUFFER_DESC d;
        ID3D11Buffer_GetDesc((ID3D11Buffer *)OB.vb, &d);
        l = &OB.l[OB.lists++];
        *l = (ObList){ .b = (ID3D11Buffer *)OB.vb, .size = d.ByteWidth & ~3u };
        ID3D11Buffer_AddRef(l->b);
        if (d.Usage == D3D11_USAGE_DEFAULT && d.BindFlags & D3D11_BIND_UNORDERED_ACCESS && d.ByteWidth <= 1 << 20) l->v = calloc(1, d.ByteWidth);
        logf_("Objects: list of starts %d, %u bytes, use %d, bind %x: %s", OB.lists, d.ByteWidth, d.Usage, d.BindFlags, l->v ? "followed from now on" : "not for us");
    }
    l->used = OB.frame;
    u32 k = (OB.off + g_drawFirstInst * OB.stride) / 4;
    if (!l->v || k >= l->valid) return 0;
    *at = l->v[k];
    return *at < OB_MAX && inst <= OB_MAX - *at;
}
static void objCheck(void) {                     // compares a noted list with the chip's
    double t = now();
    if (OB.chk.b && OB.frame > OB.chk.frame + 5) {
        D3D11_MAPPED_SUBRESOURCE m;
        HRESULT r = ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)OB.chk.b, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (r == DXGI_ERROR_WAS_STILL_DRAWING) return;
        if (SUCCEEDED(r)) {
            int same = !memcmp(m.pData, OB.chk.v, OB.chk.n * 4);
            ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)OB.chk.b, 0);
            g_obChecks++;
            if (!same) { g_obWrong++; OB.ok = 0; logf_("Objects: SWITCHED OFF, the noted list is not what the chip has"); }
        }
        FREE(ID3D11Buffer, OB.chk.b); free(OB.chk.v); OB.chk.v = NULL;
    } else if (!OB.chk.b && t > OB.chk.next) {
        OB.chk.next = t + 3;
        for (int i = 0; i < OB.lists; i++) {
            ObList *l = &OB.l[i];
            if ((void *)l->b != OB.vb || !l->v || !l->valid) continue;
            D3D11_BUFFER_DESC d = { l->size, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
            if (!(OB.chk.v = malloc(l->size)) || FAILED(OD.CreateBuffer(g_dev, &d, NULL, &OB.chk.b))) { free(OB.chk.v); OB.chk.v = NULL; OB.chk.b = NULL; return; }
            memcpy(OB.chk.v, l->v, l->size);
            OB.chk.n = l->valid; OB.chk.frame = OB.frame;
            D3D11_BOX x = { 0, 0, 0, l->size, 1, 1 };
            ID3D11DeviceContext4_CopySubresourceRegion(g_ctx4, (ID3D11Resource *)OB.chk.b, 0, 0, 0, 0, (ID3D11Resource *)l->b, 0, &x);
        }
    }
}
// Makes sure the first `need` copies are placed with what the game has set now.
static int objPlace(u32 need) {
    if (need > OB.top) OB.top = need;
    if (!OB.dirty && need <= OB.placed && !memcmp(OB.sv, OB.psv, sizeof OB.sv) && OB.cb[0].b == OB.pcb[0].b && OB.cb[0].first == OB.pcb[0].first && OB.cb[1].b == OB.pcb[1].b && OB.cb[1].first == OB.pcb[1].first) return 1;
    if (OB.runs >= 12) return 0;                 // views take turns; not worth it
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11ShaderResourceView *in[3] = { 0 }, *sv[3] = { 0 }, *none[3] = { 0 };
    ID3D11Buffer *cb[2] = { 0 }, *was[3] = { 0 }, *noB = NULL;
    UINT f[2] = { 0 }, m[2] = { 0 }, wf[3] = { 0 }, wm[3] = { 0 }, zero = 0, stride = OB_SIZE, keep = ~0u;
    ID3D11ComputeShader *cs = NULL;
    ID3D11UnorderedAccessView *uv = NULL, *noU = NULL;
    ID3D11DeviceContext4_VSGetShaderResources(c, 0, 3, in);
    ID3D11DeviceContext4_VSGetConstantBuffers1(c, 0, 2, cb, f, m);
    int good = in[0] && in[1] && in[2] && cb[0] && cb[1];
    if (good) {
        u32 n = OB.want > need ? OB.want : need, off = 0, num[4] = { 0 };
        if (!OB.dirty && need > OB.placed) n = need + need / 2;
        n = (n + 255) & ~255u;
        num[0] = n = n > OB_MAX ? OB_MAX : n;
        objJob(DISPATCH, n / 64, OB_PLACE);
        ID3D11DeviceContext4_CSGetShader(c, &cs, NULL, NULL);
        ID3D11DeviceContext4_CSGetShaderResources(c, 0, 3, sv);
        ID3D11DeviceContext4_CSGetUnorderedAccessViews(c, 0, 1, &uv);
        ID3D11DeviceContext4_CSGetConstantBuffers1(c, 0, 3, was, wf, wm);
        ID3D11DeviceContext4_IASetVertexBuffers(c, OB_STREAM, 1, &noB, &zero, &zero);
        ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)OB.cnt, 0, NULL, num, 0, 0);
        ID3D11DeviceContext4_CSSetShader(c, OB.place, NULL, 0);
        ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 1, &OB.uav, &keep);
        ID3D11DeviceContext4_CSSetShaderResources(c, 0, 3, in);
        ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 2, cb, f, m);
        ID3D11DeviceContext4_CSSetConstantBuffers(c, 2, 1, &OB.cnt);
        ID3D11DeviceContext4_Dispatch(c, n / 64, 1, 1);
        ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 1, &noU, &keep);
        ID3D11DeviceContext4_CSSetShaderResources(c, 0, 3, none);
        ID3D11DeviceContext4_CSSetShaderResources(c, 0, 3, sv);
        ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 1, &uv, &keep);
        for (UINT i = 0; i < 3; i++) if (was[i]) ID3D11DeviceContext4_CSSetConstantBuffers1(c, i, 1, &was[i], &wf[i], &wm[i]); else ID3D11DeviceContext4_CSSetConstantBuffers(c, i, 1, &noB);
        ID3D11DeviceContext4_CSSetShader(c, cs, NULL, 0);
        ID3D11DeviceContext4_IASetVertexBuffers(c, OB_STREAM, 1, &OB.inst, &stride, &zero);
        OB.bound = 1;
        ownEnd();
        for (int i = 0; i < 3; i++) { ID3D11Resource *r = NULL; ID3D11ShaderResourceView_GetResource(in[i], &r); OB.res[i] = r; if (r) ID3D11Resource_Release(r); }  // only compared
        OB.res[3] = cb[0]; OB.res[4] = cb[1];
        { Note *k = noteFind(cb[0]); off = !f[0] && k && k->plane; }
        OB.clip = !off;
        memcpy(OB.psv, OB.sv, sizeof OB.sv); memcpy(OB.pcb, OB.cb, sizeof OB.cb);
        OB.placed = n; OB.dirty = 0; OB.runs++;
        g_obRuns++; g_obLen += n; g_obClip += (u64)OB.clip;
        objCheck();
    }
    if (cs) ID3D11ComputeShader_Release(cs);
    if (uv) ID3D11UnorderedAccessView_Release(uv);
    for (int i = 0; i < 3; i++) { if (in[i]) ID3D11ShaderResourceView_Release(in[i]); if (sv[i]) ID3D11ShaderResourceView_Release(sv[i]); if (was[i]) ID3D11Buffer_Release(was[i]); }
    for (int i = 0; i < 2; i++) if (cb[i]) ID3D11Buffer_Release(cb[i]);
    return good && OB.ok;
}
static ID3D11Buffer *mgStream(void);
static void objStream(void) {                    // bound: 1 all copies, 2 those of merged draws (merge.h)
    UINT s = OB_SIZE, o = 0; int want = g_mgNow ? 2 : 1; if (OB.bound == want) return;
    ID3D11Buffer *b = g_mgNow ? mgStream() : OB.inst; ID3D11DeviceContext4_IASetVertexBuffers(g_ctx4, OB_STREAM, 1, &b, &s, &o); OB.bound = want;
}
static void objOff(void) {                       // the game's own shader again
    if (OB.myVs) { ID3D11DeviceContext4_VSSetShader(g_ctx4, OB.gvs, NULL, 0); OB.myVs = 0; }
    if (OB.myIl) { ID3D11DeviceContext4_IASetInputLayout(g_ctx4, OB.gil); OB.myIl = 0; }
}

// ---------- water ----------
static void objBox(ObHeavy *h, u32 inst, u32 at) {   // draws nothing, only counts what would be seen of the box
    ID3D11DeviceContext4 *c = g_ctx4;
    if (!h->q[h->head]) { D3D11_QUERY_DESC d = { D3D11_QUERY_OCCLUSION, 0 }; if (FAILED(OD.CreateQuery(g_dev, &d, &h->q[h->head]))) { h->q[h->head] = NULL; return; } }
    float v[8] = { h->lo[0] - OB_GROW, h->lo[1] - OB_GROW, h->lo[2] - OB_GROW, 0, h->hi[0] + OB_GROW, h->hi[1] + OB_GROW, h->hi[2] + OB_GROW, 0 };
    ID3D11PixelShader *ps = NULL;
    ID3D11DepthStencilState *ds = NULL;
    ID3D11RasterizerState *rs = NULL;
    ID3D11Buffer *cb = NULL;
    UINT ref = 0, f = 0, n = 0;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    objJob(DRAWINST, 36, OB_BOX);
    ID3D11DeviceContext4_PSGetShader(c, &ps, NULL, NULL);
    ID3D11DeviceContext4_OMGetDepthStencilState(c, &ds, &ref);
    ID3D11DeviceContext4_RSGetState(c, &rs);
    ID3D11DeviceContext4_VSGetConstantBuffers1(c, 13, 1, &cb, &f, &n);
    ID3D11DeviceContext4_IAGetPrimitiveTopology(c, &topo);
    ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)OB.boxCb, 0, NULL, v, 0, 0);
    objStream();
    ID3D11DeviceContext4_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext4_IASetInputLayout(c, OB.boxIl);
    ID3D11DeviceContext4_VSSetShader(c, OB.box, NULL, 0);
    ID3D11DeviceContext4_VSSetConstantBuffers(c, 13, 1, &OB.boxCb);
    ID3D11DeviceContext4_PSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext4_OMSetDepthStencilState(c, OB.dss, 0);
    ID3D11DeviceContext4_RSSetState(c, OB.rs);
    ID3D11DeviceContext4_Begin(c, (ID3D11Asynchronous *)h->q[h->head]);
    ID3D11DeviceContext4_DrawInstanced(c, 36, inst, 0, at);
    ID3D11DeviceContext4_End(c, (ID3D11Asynchronous *)h->q[h->head]);
    ID3D11DeviceContext4_RSSetState(c, rs);
    ID3D11DeviceContext4_OMSetDepthStencilState(c, ds, ref);
    ID3D11DeviceContext4_PSSetShader(c, ps, NULL, 0);
    if (cb) ID3D11DeviceContext4_VSSetConstantBuffers1(c, 13, 1, &cb, &f, &n); else ID3D11DeviceContext4_VSSetConstantBuffers(c, 13, 1, &cb);
    ID3D11DeviceContext4_IASetPrimitiveTopology(c, topo);
    OB.myVs = OB.myIl = 1;
    objOff();
    ownEnd();
    h->head = (h->head + 1) & 3; h->busy++;
    if (ps) ID3D11PixelShader_Release(ps);
    if (ds) ID3D11DepthStencilState_Release(ds);
    if (rs) ID3D11RasterizerState_Release(rs);
    if (cb) ID3D11Buffer_Release(cb);
}
static void objBounds(ObHeavy *h) {              // the size of the model: its points are fetched once, without waiting
    if (!h->read && !h->asked) {
        D3D11_BUFFER_DESC d;
        ID3D11Buffer_GetDesc(h->vb, &d);
        h->asked = OB.frame;
        d = (D3D11_BUFFER_DESC){ d.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
        if (d.ByteWidth > 32u << 20 || OB.stride0 != 12 || OB.off0 || FAILED(OD.CreateBuffer(g_dev, &d, NULL, &h->read))) { h->read = NULL; return; }
        ID3D11DeviceContext4_CopyResource(g_ctx4, (ID3D11Resource *)h->read, (ID3D11Resource *)h->vb);
    } else if (h->read && OB.frame > h->asked + 5) {
        D3D11_MAPPED_SUBRESOURCE m;
        D3D11_BUFFER_DESC d;
        HRESULT r = ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)h->read, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (r == DXGI_ERROR_WAS_STILL_DRAWING) return;
        if (SUCCEEDED(r)) {
            const float *p = m.pData;
            ID3D11Buffer_GetDesc(h->read, &d);
            for (int k = 0; k < 3; k++) { h->lo[k] = 1e30f; h->hi[k] = -1e30f; }
            for (u32 i = 0; i + 2 < d.ByteWidth / 4; i += 3) for (u32 k = 0; k < 3; k++) { if (p[i + k] < h->lo[k]) h->lo[k] = p[i + k]; if (p[i + k] > h->hi[k]) h->hi[k] = p[i + k]; }
            h->have = 1;
            for (int k = 0; k < 3; k++) h->have &= h->lo[k] <= h->hi[k] && h->lo[k] > -1e7f && h->hi[k] < 1e7f;
            ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)h->read, 0);
            logf_("Objects: water with %u triangles, box %.0f x %.0f x %.0f%s", h->n / 3, h->hi[0] - h->lo[0], h->hi[1] - h->lo[1], h->hi[2] - h->lo[2], h->have ? "" : ", not usable");
        }
        FREE(ID3D11Buffer, h->read);
    }
}
// Returns 1 when the draw can be left out.
static int objHeavy(int material, u32 n, u32 inst, u32 start) {
    ObHeavy *h = NULL;
    if (!OB.vb0 || n < 30000) return 0;
    for (int i = 0; i < OB.heavies && !h; i++) if ((void *)OB.h[i].vb == OB.vb0 && OB.h[i].n == n && OB.h[i].start == start) h = &OB.h[i];
    if (!h) {
        for (int i = OB.heavies - 1; i >= 0; i--) if (OB.frame - OB.h[i].seen > 1200) objForget(&OB.h[i]);
        if (OB.heavies == OB_HEAVY) return 0;
        h = &OB.h[OB.heavies++];
        *h = (ObHeavy){ .vb = (ID3D11Buffer *)OB.vb0, .n = n, .start = start };
        ID3D11Buffer_AddRef(h->vb);
    }
    if (OB.frame > h->seen + 3) { h->hide = h->zeros = 0; h->drop = h->busy; }  // it was away: draw it first
    if (h->seen != OB.frame) {                   // decided once per frame, so that both passes agree
        h->seen = OB.frame;
        while (h->busy) {
            UINT64 px = 0;
            HRESULT r = ID3D11DeviceContext4_GetData(g_ctx4, (ID3D11Asynchronous *)h->q[(h->head - h->busy) & 3], &px, sizeof px, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (r == S_FALSE) break;
            h->busy--;
            if (h->drop) { h->drop--; continue; }
            if (FAILED(r) || px) h->zeros = 0; else h->zeros++;
        }
        h->hide = h->zeros >= 3;
        if (!h->have) objBounds(h);
    }
    u32 at;
    if (material) {
        if (h->have && h->busy < 4 && objAt(inst, &at) && objPlace(at + inst)) objBox(h, inst, at);
        else if (h->busy < 4) h->hide = h->zeros = 0;  // no test possible: draw it from the next frame on
    }
    if (h->hide) g_obHid++; else g_obSeen++;
    return h->hide;
}

// Called for every draw. Returns 1 when it is left out.
static int objDraw(u32 type, u32 n, u32 inst, u32 start) {
    g_obSet = 0;
    if (type != DRAWIDXINST) { start = inst; inst = 1; }
    if (g_mgNow) inst = 1;                       // merged draws: the first copy stands for all of them
    if (OB.kind < 0 || !g_obOn || (type != DRAWIDXINST && type != DRAWIDX) || !objReady() || !objShaders(OB.kind)) { objOff(); return 0; }
    if (OB.frame != g_skFrame) {
        OB.frame = g_skFrame; OB.dirty = 1; OB.runs = 0;
        OB.want = OB.top + OB.top / 4 + 64; OB.top = 0;
    }
    if (OB.kind >= 6) { objOff(); return objHeavy(OB.kind == 7, n, inst, start); }
    u32 at;
    if (OB.stride0 != 12 || g_gs || !objAt(inst, &at) || !objPlace(at + inst)) { objOff(); g_obOwn++; return 0; }
    objStream();
    int v = 1 + OB.kind * 2 + !OB.clip;
    if (OB.myVs != v) { ID3D11DeviceContext4_VSSetShader(g_ctx4, OB.vs[v - 1], NULL, 0); OB.myVs = v; }
    if (OB.myIl != OB.kind + 1) { ID3D11DeviceContext4_IASetInputLayout(g_ctx4, OB.il[OB.kind]); OB.myIl = OB.kind + 1; }
    g_obSet = 1; g_obAt = at;
    g_obQuick++;
    return 0;
}
