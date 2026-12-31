// model_merge_equal_stones=1: equal small models drawn in one go. The game draws each loose rough stone by itself, twice per frame (depth and material): 300 stones, 600 draws, but only 4 models and few materials.
// It can't combine them itself because each stone has a settings buffer of its own; what the shader reads from it is the same for most of them.
// Here a run of such draws is held back until the game does something else. Then they are sorted by model, pictures and settings (only the numbers the pixel shader really reads, found in
// its program, mgReads), the places of the copies are put one behind the other (shaders\merge\gather.hlsl, from the list objects.h makes), and every group is one draw with many copies.
// The order changes: that is only allowed because these draws are solid and the depth test decides (checked, mgOrder). Same shaders and same numbers, so the same picture.
// Only for the pixel shaders in model_merge_equal_stones_shaders=, and only with model_place_once=1. Anything unexpected ends the run, and the draws are sent as the game wanted them. Included by main.c after boxes.h.
//
// While draws are held back the context has another table of functions (g_mgVt), like boxes.h: the calls that set what differs between the stones are only noted, every other one sends the run off first.
#define MG_MAX 1024                              // draws in a run
#define MG_GROUPS 96
#define MG_PS 8
#define MG_VSRV 8
#define MG_VCB 8
#define MG_PSRV 32
#define MG_PCB 14
#define MG_SEEN 4
#define MG_MODELS 64
#define MG_FRESH 6                               // so many new models in a row: these are pieces of rock, not loose stones (5 models), and can't be combined
#define MG_GATHER 0x0b1ec70000000003ull          // name in the log
typedef struct { u64 hash; int ok; uint8_t row[MG_PCB][64]; uint8_t whole[MG_PCB], used[MG_PCB]; u32 srv; } MgReads;   // which numbers of which settings (4 bits a row), whole: more than can be noted; which pictures
typedef struct { ID3D11Buffer *b; UINT first, num; } MgCb;
typedef struct { ID3D11Buffer *b; UINT stride, off; } MgVb;
typedef struct { UINT n, s; INT b; MgVb vb[2]; ID3D11Buffer *ib; DXGI_FORMAT fmt; UINT ibOff; ID3D11ShaderResourceView *vs[MG_VSRV], *ps[MG_PSRV]; MgCb vc[MG_VCB], pc[MG_PCB]; } MgState;
static struct {
    Ctx *c; void *dev; int ok;
    MgReads r[MG_PS]; int rs;
    ID3D11ComputeShader *gather; ID3D11Buffer *list, *out; ID3D11UnorderedAccessView *uav;
    u64 vs, ps; int same;                        // the last draws had one of the triangle counts in `seen` so many times
    struct { UINT n, s; INT b; } seen[MG_SEEN]; int seens;
    u64 model[MG_MODELS]; int models, fresh;     // models of the run; the last draws each brought a new one so many times
    int sending;                                 // a run is being sent off: none of its draws may be held back again
    int fails, wait;                             // runs in a row that were too short; so many draws are left alone after that
    const MgReads *use;
    MgState now, real;                           // what the game has set, what the chip has
    u64 kModel, kPic, kSet[MG_PCB]; int stale;   // keys of `now`; stale: settings (bits) whose key is out of date
    struct { u64 key; MgState st; int count, first; } g[MG_GROUPS]; int groups;
    struct { u32 at, off; uint16_t g; } d[MG_MAX]; int count;
} MG;
static u64 g_mgHeld, g_mgDraws, g_mgRuns, g_mgPlain, g_mgT;
static void *g_mgVt[SLOTS];

// ---------- what a pixel shader reads ----------
static const u32 *mgOperand(const u32 *p, const u32 *e, MgReads *r, int slotOnly) {
    if (p >= e) return NULL;
    u32 t = *p++, type = t >> 12 & 255, dims = t >> 20 & 3, comps = t & 3, idx[3] = { 0 }; int rel = 0;
    for (u32 x = t; x >> 31; ) { if (p >= e) return NULL; x = *p++; }
    if (type == 4) return p + (comps == 2 ? 4 : 1);
    if (type == 5) return p + (comps == 2 ? 8 : 2);
    for (u32 i = 0; i < dims; i++) {
        u32 how = t >> (22 + 3 * i) & 7;
        if (how == 0 || how == 3) { if (p >= e) return NULL; idx[i] = *p++; }
        else if (how == 1 || how == 4) { if (p + 1 >= e) return NULL; idx[i] = p[1]; p += 2; }
        if (how >= 2) { rel |= 1 << i; if (!(p = mgOperand(p, e, r, 0))) return NULL; }
    }
    if (type == 7 && slotOnly) { if (idx[0] < 32) r->srv |= 1u << idx[0]; else r->ok = 0; }
    if (type == 8 && !slotOnly) {
        if (dims != 2 || rel & 1 || idx[0] >= MG_PCB) { r->ok = 0; return p; }
        r->used[idx[0]] = 1;
        if (rel || idx[1] >= 64) { r->whole[idx[0]] = 1; return p; }
        u32 how = t >> 2 & 3, m = 0;
        if (how == 0) m = t >> 4 & 15; else if (how == 1) for (int i = 0; i < 4; i++) m |= 1u << (t >> (4 + 2 * i) & 3); else m = 1u << (t >> 4 & 3);
        r->row[idx[0]][idx[1]] |= (uint8_t)m;
    }
    return p;
}
static void mgReads(const void *code, SIZE_T len, MgReads *r) {
    const char *b = code; const u32 *h = code; r->ok = 0;
    if (len < 32 || memcmp(b, "DXBC", 4) || 32 + 4 * (SIZE_T)h[7] > len) return;
    for (u32 i = 0; i < h[7]; i++) {
        u32 at = h[8 + i];
        if (at + 16 > len || at & 3 || (memcmp(b + at, "SHEX", 4) && memcmp(b + at, "SHDR", 4))) continue;
        const u32 *p = (const u32 *)(b + at + 8), *e = p + p[1];
        if ((const char *)e > b + len) return;
        r->ok = 1;
        for (p += 2; p < e && r->ok; ) {
            u32 op = *p & 0x7ff, n = op == 53 ? (p + 1 < e ? p[1] : 0) : *p >> 24 & 127; const u32 *q = p + 1, *z = p + n;
            if (!n || z > e) { r->ok = 0; return; }
            if (op == 88 || op == 161 || op == 162) { for (u32 x = *p; x >> 31; ) x = *q++; if (!mgOperand(q, z, r, 1)) r->ok = 0; }
            else if (op != 53 && !(op >= 88 && op <= 106) && !(op >= 113 && op <= 116) && !(op >= 143 && op <= 162)) {
                for (u32 x = *p; x >> 31; ) x = *q++;
                while (q && q < z) q = mgOperand(q, z, r, 0);
                if (!q || q != z) r->ok = 0;
            }
            p = z;
        }
        return;
    }
}
static void mgShader(u64 h, const void *code, SIZE_T len) {     // a pixel shader is being created
    for (int i = 0; i < MG.rs; i++) if (MG.r[i].hash == h && !MG.r[i].ok) {
        MgReads t = { .hash = h }; mgReads(code, len, &t);
        if (!t.ok) { logf_("Merging: shader %016llx can't be read", (unsigned long long)h); return; }
        int n = 0; for (int s = 0; s < MG_PCB; s++) for (int k = 0; k < 64; k++) n += t.row[s][k] != 0;
        t.ok = 0; MG.r[i] = t; MemoryBarrier(); MG.r[i].ok = 1;
        logf_("Merging: shader %016llx reads %d rows of settings, pictures %x", (unsigned long long)h, n, t.srv);
    }
}
static void mgSetup(const u64 *h, int n) { while (MG.rs < n) { MG.r[MG.rs].hash = h[MG.rs]; MG.rs++; } }   // the shaders that can be merged
static const MgReads *mgKnown(u64 h) { for (int i = 0; i < MG.rs; i++) if (MG.r[i].hash == h) return MG.r[i].ok ? &MG.r[i] : NULL; return NULL; }

static int mgKnownPs(u64 h) { return mgKnown(h) != NULL; }
static int mgWaits(void) { return MG.c != NULL; }
static ID3D11Buffer *mgStream(void) { return MG.out; }

// ---------- keys ----------
static inline u64 mgMix(u64 h, u64 v) { h = (h ^ v) * 0x9fb21c651e98df25ull; return h ^ h >> 32; }
static u64 mgModel(const MgState *s) {
    u64 h = mgMix(mgMix(0x51ull, (u64)s->n << 32 | s->s), (u32)s->b); h = mgMix(h, (u64)s->vb[0].b); h = mgMix(h, (u64)s->vb[0].stride << 32 | s->vb[0].off); h = mgMix(h, (u64)s->ib); h = mgMix(h, (u64)s->fmt << 32 | s->ibOff);
    h = mgMix(h, (u64)s->vb[1].b); h = mgMix(h, s->vb[1].stride);
    for (int i = 3; i < MG_VSRV; i++) h = mgMix(h, (u64)s->vs[i]);
    for (int i = 2; i < MG_VCB; i++) { h = mgMix(h, (u64)s->vc[i].b); h = mgMix(h, (u64)s->vc[i].first << 32 | s->vc[i].num); }
    return h;
}
static u64 mgPics(const MgState *s) { u64 h = 0x52; for (u32 m = MG.use->srv; m; m &= m - 1) h = mgMix(h, (u64)s->ps[__builtin_ctz(m)]); return h; }
static u64 mgSettings(const MgCb *b, int slot) {  // the numbers the shader reads; if they aren't known, or there are too many: which buffer it is
    const MgReads *r = MG.use; if (!r->used[slot]) return 0;
    Note *n = b->b && !b->first && !r->whole[slot] ? noteFind(b->b) : NULL;
    if (!n || !n->valid || n->kind != NOTE_BUFFER) return mgMix(mgMix(0x53, (u64)b->b), (u64)b->first << 32 | b->num);
    u64 h = 0x54; const u32 *v = (const u32 *)n->data; u32 rows = n->valid / 16;
    for (u32 k = 0; k < 64; k++) { u32 m = r->row[slot][k]; if (m) for (u32 x = 0; x < 4; x++) if (m >> x & 1) h = mgMix(h, k < rows ? v[k * 4 + x] : 0); }
    return h;
}

// ---------- the run ----------
static int mgReady(void) {
    if (MG.dev == (void *)g_dev) return MG.ok;
    FREE(ID3D11ComputeShader, MG.gather); FREE(ID3D11Buffer, MG.list); FREE(ID3D11Buffer, MG.out); FREE(ID3D11UnorderedAccessView, MG.uav);
    MG.dev = g_dev;
    char path[MAX_PATH + 60]; snprintf(path, sizeof path, "%s\\merge.cso", g_shaderDir);
    FILE *f = fopen(path, "rb"); void *p = f ? malloc(1 << 16) : NULL; size_t n = p ? fread(p, 1, 1 << 16, f) : 0;
    D3D11_BUFFER_DESC b = { MG_MAX * OB_SIZE, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_VERTEX_BUFFER, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0 }, l = { 16 + MG_MAX * 4, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
    D3D11_UNORDERED_ACCESS_VIEW_DESC u = { .Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER, .Buffer = { 0, MG_MAX * OB_SIZE / 4, D3D11_BUFFER_UAV_FLAG_RAW } };
    MG.ok = n && SUCCEEDED(OD.CreateComputeShader(g_dev, p, n, NULL, &MG.gather)) && SUCCEEDED(OD.CreateBuffer(g_dev, &l, NULL, &MG.list)) && SUCCEEDED(OD.CreateBuffer(g_dev, &b, NULL, &MG.out)) && SUCCEEDED(ID3D11Device3_CreateUnorderedAccessView(g_dev, (ID3D11Resource *)MG.out, &u, &MG.uav));
    if (f) fclose(f);
    free(p); logf_("Merging equal models: %s", MG.ok ? "ready" : "not available, file missing?");
    return MG.ok;
}
static void mgRef(MgState *s, int add) {         // the game may let go of something before the group is drawn
    IUnknown *x[3 + MG_VSRV + MG_PSRV + MG_VCB + MG_PCB]; int n = 0;
    x[n++] = (IUnknown *)s->vb[0].b; x[n++] = (IUnknown *)s->vb[1].b; x[n++] = (IUnknown *)s->ib;
    for (int i = 0; i < MG_VSRV; i++) x[n++] = (IUnknown *)s->vs[i];
    for (int i = 0; i < MG_PSRV; i++) x[n++] = (IUnknown *)s->ps[i];
    for (int i = 0; i < MG_VCB; i++) x[n++] = (IUnknown *)s->vc[i].b;
    for (int i = 0; i < MG_PCB; i++) x[n++] = (IUnknown *)s->pc[i].b;
    for (int i = 0; i < n; i++) if (x[i]) { if (add) x[i]->lpVtbl->AddRef(x[i]); else x[i]->lpVtbl->Release(x[i]); }
}
// Is it all the same in which order these draws come? Solid, and what is in front wins.
static int mgOrder(void) {
    ID3D11DepthStencilState *ds = NULL; ID3D11BlendState *bs = NULL; UINT ref, m; FLOAT f[4]; int ok = 0;
    ID3D11DeviceContext4_OMGetDepthStencilState(g_ctx4, &ds, &ref);
    if (ds) {
        D3D11_DEPTH_STENCIL_DESC d; ID3D11DepthStencilState_GetDesc(ds, &d);
        ok = g_hasDs && d.DepthEnable && (d.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL || d.DepthFunc == D3D11_COMPARISON_EQUAL || (d.DepthFunc == D3D11_COMPARISON_GREATER && d.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL));
        if (d.StencilEnable) ok &= d.FrontFace.StencilFunc == D3D11_COMPARISON_ALWAYS && d.BackFace.StencilFunc == D3D11_COMPARISON_ALWAYS;
        ID3D11DepthStencilState_Release(ds);
    }
    ID3D11DeviceContext4_OMGetBlendState(g_ctx4, &bs, f, &m);
    if (bs) { D3D11_BLEND_DESC b; ID3D11BlendState_GetDesc(bs, &b); for (int i = 0; i < (b.IndependentBlendEnable ? 8 : 1); i++) if (b.RenderTarget[i].BlendEnable && b.RenderTarget[i].RenderTargetWriteMask && i < (int)g_nrt) ok = 0; ID3D11BlendState_Release(bs); }
    return ok;
}
static void mgRead(MgState *s) {                 // what is set now. Being set keeps it alive
    memset(s, 0, sizeof *s);
    ID3D11Buffer *b[14] = { 0 }; UINT f[14] = { 0 }, n[14] = { 0 }, st[2] = { 0 }, of[2] = { 0 };
    ID3D11DeviceContext4_IAGetVertexBuffers(g_ctx4, 0, 2, b, st, of);
    for (int i = 0; i < 2; i++) { s->vb[i] = (MgVb){ b[i], st[i], of[i] }; if (b[i]) ID3D11Buffer_Release(b[i]); b[i] = NULL; }
    ID3D11DeviceContext4_IAGetIndexBuffer(g_ctx4, &s->ib, &s->fmt, &s->ibOff); if (s->ib) ID3D11Buffer_Release(s->ib);
    ID3D11DeviceContext4_VSGetShaderResources(g_ctx4, 0, MG_VSRV, s->vs); for (int i = 0; i < MG_VSRV; i++) if (s->vs[i]) ID3D11ShaderResourceView_Release(s->vs[i]);
    ID3D11DeviceContext4_PSGetShaderResources(g_ctx4, 0, MG_PSRV, s->ps); for (int i = 0; i < MG_PSRV; i++) if (s->ps[i]) ID3D11ShaderResourceView_Release(s->ps[i]);
    ID3D11DeviceContext4_VSGetConstantBuffers1(g_ctx4, 0, MG_VCB, b, f, n); for (int i = 0; i < MG_VCB; i++) { s->vc[i] = (MgCb){ b[i], f[i], n[i] }; if (b[i]) ID3D11Buffer_Release(b[i]); }
    memset(b, 0, sizeof b); memset(f, 0, sizeof f); memset(n, 0, sizeof n);
    ID3D11DeviceContext4_PSGetConstantBuffers1(g_ctx4, 0, MG_PCB, b, f, n); for (int i = 0; i < MG_PCB; i++) { s->pc[i] = (MgCb){ b[i], f[i], n[i] };   // these keep the reference: the game may let go of a stone's settings right after its draw
    }
}
static void mgSetCb(Ctx *c, int ps, UINT i, const MgCb *b) {
    if (!b->b || (!b->first && (!b->num || b->num == 4096))) { if (ps) hPSSetCB(c, i, 1, &b->b); else hVSSetCB(c, i, 1, &b->b); }
    else if (ps) hPSSetCB1(c, i, 1, &b->b, &b->first, &b->num); else hVSSetCB1(c, i, 1, &b->b, &b->first, &b->num);
}
static int mgCbSame(const MgCb *a, const MgCb *b) { return a->b == b->b && a->first == b->first && a->num == b->num; }
static void mgApply(Ctx *c, const MgState *t) {  // sets only what differs, through the add-on's own functions
    MgState *r = &MG.real;
    for (UINT i = 0; i < 2; i++) if (r->vb[i].b != t->vb[i].b || r->vb[i].stride != t->vb[i].stride || r->vb[i].off != t->vb[i].off) hIASetVB(c, i, 1, &t->vb[i].b, &t->vb[i].stride, &t->vb[i].off);
    if (r->ib != t->ib || r->fmt != t->fmt || r->ibOff != t->ibOff) RV(c)->IASetIndexBuffer(RC(c), t->ib, t->fmt, t->ibOff);
    for (UINT i = 3; i < MG_VSRV; i++) if (r->vs[i] != t->vs[i]) hVSSetSRV(c, i, 1, &t->vs[i]);
    for (UINT i = 0; i < MG_PSRV; i++) if (r->ps[i] != t->ps[i]) RV(c)->PSSetShaderResources(RC(c), i, 1, &t->ps[i]);
    for (UINT i = 2; i < MG_VCB; i++) if (!mgCbSame(&r->vc[i], &t->vc[i])) mgSetCb(c, 0, i, &t->vc[i]);
    for (UINT i = 0; i < MG_PCB; i++) if (!mgCbSame(&r->pc[i], &t->pc[i])) mgSetCb(c, 1, i, &t->pc[i]);
    *r = *t;
}
// Puts the copies of all groups one behind the other. 0: not possible.
static int mgGather(void) {
    static u32 l[4 + MG_MAX]; int pos[MG_GROUPS], k = 0; u32 top = 0;
    for (int i = 0; i < MG.groups; i++) { MG.g[i].first = pos[i] = k; k += MG.g[i].count; }
    for (int i = 0; i < MG.count; i++) { l[4 + pos[MG.d[i].g]++] = MG.d[i].at; if (MG.d[i].at > top) top = MG.d[i].at; }
    if (!objPlace(top + 1)) return 0;
    D3D11_MAPPED_SUBRESOURCE w;
    if (FAILED(ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)MG.list, 0, D3D11_MAP_WRITE_DISCARD, 0, &w))) return 0;
    l[0] = (u32)MG.count; memcpy(w.pData, l, 16 + (size_t)MG.count * 4); ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)MG.list, 0);   // UpdateSubresource of all 4 KB took 25-45 microseconds
    ID3D11DeviceContext4 *c = g_ctx4; ID3D11ComputeShader *cs = NULL; ID3D11UnorderedAccessView *was[2] = { 0 }, *set[2] = { OB.uav, MG.uav }, *none[2] = { 0 }; ID3D11Buffer *cb = NULL, *no = NULL; UINT f = 0, m = 0, zero = 0, keep[2] = { ~0u, ~0u };
    objJob(DISPATCH, (l[0] + 15) / 16, MG_GATHER);
    ID3D11DeviceContext4_CSGetShader(c, &cs, NULL, NULL); ID3D11DeviceContext4_CSGetUnorderedAccessViews(c, 0, 2, was); ID3D11DeviceContext4_CSGetConstantBuffers1(c, 0, 1, &cb, &f, &m);
    ID3D11DeviceContext4_IASetVertexBuffers(c, OB_STREAM, 1, &no, &zero, &zero); OB.bound = 0;
    ID3D11DeviceContext4_CSSetShader(c, MG.gather, NULL, 0); ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, set, keep); ID3D11DeviceContext4_CSSetConstantBuffers(c, 0, 1, &MG.list);
    ID3D11DeviceContext4_Dispatch(c, (l[0] + 15) / 16, 1, 1);
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, none, keep); ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, was, keep);
    if (cb) ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 1, &cb, &f, &m); else ID3D11DeviceContext4_CSSetConstantBuffers(c, 0, 1, &no);
    ID3D11DeviceContext4_CSSetShader(c, cs, NULL, 0);
    ownEnd();
    if (cs) ID3D11ComputeShader_Release(cs);
    if (cb) ID3D11Buffer_Release(cb);
    for (int i = 0; i < 2; i++) if (was[i]) ID3D11UnorderedAccessView_Release(was[i]);
    return 1;
}
static void mgSingle(Ctx *c, int g) {            // the quick vertex shader isn't available after all: the game's, copy by copy
    for (int i = 0; i < MG.count; i++) if (MG.d[i].g == g) { RV(c)->IASetVertexBuffers(RC(c), 1, 1, &MG.g[g].st.vb[1].b, &MG.g[g].st.vb[1].stride, &MG.d[i].off); RV(c)->DrawIndexed(RC(c), MG.g[g].st.n, MG.g[g].st.s, MG.g[g].st.b); }
    RV(c)->IASetVertexBuffers(RC(c), 1, 1, &MG.g[g].st.vb[1].b, &MG.g[g].st.vb[1].stride, &MG.g[g].st.vb[1].off);
}
static void mgDraw(Ctx *c, int g) {              // a group, like hDrawIndexedInstanced
    const MgState *t = &MG.g[g].st;
    g_drawBase = t->b; g_drawFirstInst = 0; g_mgNow = 1;
    JOB(c, DRAWIDXINST, t->n, MG.g[g].count, t->s, if (g_obSet) RV(c)->DrawIndexedInstanced(RC(c), t->n, (UINT)MG.g[g].count, t->s, t->b, (UINT)MG.g[g].first); else mgSingle(c, g));
}
static void mgFail(void) { if (MG.fails < 9) MG.fails++; MG.wait = 4 << MG.fails; }   // 8 to 2048: something interrupts the runs all the time, and holding back costs about 20 microseconds
static void mgFlush(void) {
    Ctx *c = MG.c;
    if (!c) return;
    LONG64 t0 = tick();
    ((Wrap *)c)->vt = g_wrapVt; MG.c = NULL; MG.sending = 1;   // from here on everything goes the normal way
    // objects.h has followed the places of the held draws (objAt); the first ones are sent from what the chip has, so it goes back to that.
    { ID3D11Buffer *b[2] = { MG.real.vb[0].b, MG.real.vb[1].b }; UINT st[2] = { MG.real.vb[0].stride, MG.real.vb[1].stride }, of[2] = { MG.real.vb[0].off, MG.real.vb[1].off }; objVB(0, 2, b, st, of); }
    MgState end = MG.now; int own = MG.count < g_mgMin || MG.groups * 2 > MG.count || !mgGather();
    if (own) for (int i = 0; i < MG.count; i++) {  // one by one, in the game's order
        MgState *t = &MG.g[MG.d[i].g].st; t->vb[1].off = MG.d[i].off; mgApply(c, t); hDrawIndexed(c, t->n, t->s, t->b); g_mgPlain++;
    } else for (int i = 0; i < MG.groups; i++) { mgApply(c, &MG.g[i].st); mgDraw(c, i); g_mgNow = 0; g_mgDraws++; }
    mgApply(c, &end);                            // as the game left it
    for (int i = 0; i < MG.groups; i++) mgRef(&MG.g[i].st, 0);
    for (int i = 0; i < MG_PCB; i++) if (end.pc[i].b) ID3D11Buffer_Release(end.pc[i].b);
    if (!own) { g_mgHeld += (u64)MG.count; g_mgRuns++; }
    MG.count = MG.groups = MG.models = MG.fresh = 0; MG.same = 0;
    if (own) mgFail(); else MG.fails = 0;
    MG.sending = 0;
    g_mgT += (u64)(tick() - t0);
}
static int mgHold(void) {                        // 1: the draw waits
    u32 at; int g;
    g_drawFirstInst = 0;
    if (MG.count >= MG_MAX || !objAt(1, &at)) return 0;
    int moved = MG.stale >> 30 & 1;
    for (int m = MG.stale; m; m &= m - 1) { int i = __builtin_ctz(m); if (i < MG_PCB) MG.kSet[i] = mgSettings(&MG.now.pc[i], i); else if (i == 30) MG.kModel = mgModel(&MG.now); else if (i == 29) MG.kPic = mgPics(&MG.now); }
    MG.stale = 0;
    if (moved) {
        int i = MG.models - 1; while (i >= 0 && MG.model[i] != MG.kModel) i--;
        if (i >= 0) MG.fresh = 0; else { if (MG.models == MG_MODELS || ++MG.fresh > MG_FRESH) return 0; MG.model[MG.models++] = MG.kModel; }
    } else MG.fresh = 0;
    u64 k = mgMix(MG.kModel, MG.kPic); for (int i = 0; i < MG_PCB; i++) k = mgMix(k, MG.kSet[i]);
    for (g = MG.groups - 1; g >= 0; g--) if (MG.g[g].key == k) break;
    if (g < 0) { if (MG.groups == MG_GROUPS) return 0; g = MG.groups++; MG.g[g].key = k; MG.g[g].st = MG.now; MG.g[g].count = 0; mgRef(&MG.g[g].st, 1); }
    MG.g[g].count++; MG.d[MG.count].at = at; MG.d[MG.count].off = MG.now.vb[1].off; MG.d[MG.count++].g = (uint16_t)g;
    return 1;
}
// Every DrawIndexed of the game with a shader from the list. 1: held back.
static int mgStart(Ctx *c, UINT n, UINT s, INT b) {
    if (MG.sending) return 0;
    if (g_vs != MG.vs || g_ps != MG.ps) { MG.vs = g_vs; MG.ps = g_ps; MG.same = MG.seens = 0; }
    int i = 0, m = MG.seens < MG_SEEN ? MG.seens : MG_SEEN; while (i < m && (MG.seen[i].n != n || MG.seen[i].s != s || MG.seen[i].b != b)) i++;
    if (i == m) { i = MG.seens++ % MG_SEEN; MG.seen[i].n = n; MG.seen[i].s = s; MG.seen[i].b = b; MG.same = 0; return 0; }   // stones of several models come mixed
    if (MG.wait) { MG.wait--; return 0; }
    if (++MG.same < 3) return 0;                 // the first three set everything up in the normal way
    if (OB.kind < 0 || OB.kind > 5 || OB.frame != g_skFrame || !OB.ok || !g_obOn || !objShaders(OB.kind) || OB.stride0 != 12 || g_gs || g_recording || g_look & 2 || g_skVS || g_skPS || ((Wrap *)c)->vt != g_wrapVt || !(MG.use = mgKnown(g_ps)) || !mgReady() || !mgOrder()) { mgFail(); return 0; }
    mgRead(&MG.now); MG.now.n = n; MG.now.s = s; MG.now.b = b; MG.models = MG.fresh = 0; MG.real = MG.now; MG.stale = 1 << 30 | 1 << 29 | ((1 << MG_PCB) - 1);
    if (!mgHold()) { for (int i = 0; i < MG_PCB; i++) if (MG.now.pc[i].b) ID3D11Buffer_Release(MG.now.pc[i].b); mgFail(); return 0; }
    MG.c = c; ((Wrap *)c)->vt = g_mgVt;
    return 1;
}
// ---------- the calls that are only noted ----------
static void STDMETHODCALLTYPE mIASetVB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *st, const UINT *o) {
    if (s + n > 2 || !b || !st || !o) { mgFlush(); hIASetVB(c, s, n, b, st, o); return; }
    for (UINT i = 0; i < n; i++) { MgVb v = { b[i], st[i], o[i] }, *w = &MG.now.vb[s + i]; if (v.b != w->b || v.stride != w->stride || (v.off != w->off && !(s + i))) MG.stale |= 1 << 30; *w = v; }
    objVB(s, n, b, st, o);                       // objAt needs it
}
static void STDMETHODCALLTYPE mIASetIB(Ctx *c, ID3D11Buffer *b, DXGI_FORMAT f, UINT o) { (void)c; MG.now.ib = b; MG.now.fmt = f; MG.now.ibOff = o; MG.stale |= 1 << 30; }
static void STDMETHODCALLTYPE mVSSetSRV(Ctx *c, UINT s, UINT n, ID3D11ShaderResourceView *const *v) {
    if (s < 3 || s + n > MG_VSRV || !v) { mgFlush(); hVSSetSRV(c, s, n, v); return; }
    memcpy(&MG.now.vs[s], v, n * sizeof *v); MG.stale |= 1 << 30;
}
static void STDMETHODCALLTYPE mPSSetSRV(Ctx *c, UINT s, UINT n, ID3D11ShaderResourceView *const *v) {
    if (s + n > MG_PSRV || !v) { mgFlush(); RV(c)->PSSetShaderResources(RC(c), s, n, v); return; }
    memcpy(&MG.now.ps[s], v, n * sizeof *v); MG.stale |= 1 << 29;
}
static void mgKeep(UINT s, UINT n, ID3D11Buffer *const *b) { for (UINT i = 0; i < n; i++) { if (b[i]) ID3D11Buffer_AddRef(b[i]); if (MG.now.pc[s + i].b) ID3D11Buffer_Release(MG.now.pc[s + i].b); } }
static void mgCb(MgCb *to, UINT n, ID3D11Buffer *const *b, const UINT *f, const UINT *m) { for (UINT i = 0; i < n; i++) to[i] = (MgCb){ b[i], b[i] && f ? f[i] : 0, b[i] ? (m ? m[i] : 4096) : 0 }; }
static void STDMETHODCALLTYPE mVSSetCB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b) { if (s < 2 || s + n > MG_VCB || !b) { mgFlush(); hVSSetCB(c, s, n, b); return; } mgCb(&MG.now.vc[s], n, b, NULL, NULL); MG.stale |= 1 << 30; }
static void STDMETHODCALLTYPE mPSSetCB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b) { if (s + n > MG_PCB || !b) { mgFlush(); hPSSetCB(c, s, n, b); return; } mgKeep(s, n, b); mgCb(&MG.now.pc[s], n, b, NULL, NULL); MG.stale |= ((1 << n) - 1) << s; }
static void STDMETHODCALLTYPE mVSSetCB1(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *f, const UINT *m) { if (s < 2 || s + n > MG_VCB || !b) { mgFlush(); hVSSetCB1(c, s, n, b, f, m); return; } mgCb(&MG.now.vc[s], n, b, f, m); MG.stale |= 1 << 30; }
static void STDMETHODCALLTYPE mPSSetCB1(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *f, const UINT *m) { if (s + n > MG_PCB || !b) { mgFlush(); hPSSetCB1(c, s, n, b, f, m); return; } mgKeep(s, n, b); mgCb(&MG.now.pc[s], n, b, f, m); MG.stale |= ((1 << n) - 1) << s; }
static void STDMETHODCALLTYPE mDrawIndexed(Ctx *c, UINT n, UINT s, INT b) {
    MgState *t = &MG.now;
    if (n != t->n || s != t->s || b != t->b) { t->n = n; t->s = s; t->b = b; MG.stale |= 1 << 30; }
    if (mgHold()) return;
    mgFlush(); hDrawIndexed(c, n, s, b);
}
static void mgInstall(void) {
    for (int i = 0; i < SLOTS; i++) g_mgVt[i] = box_away + 10 * i;   // boxAway sends off whatever waits
#define MS(T, m, f) g_mgVt[offsetof(T, m) / sizeof(void *)] = (void *)f
    MS(ID3D11DeviceContextVtbl, IASetVertexBuffers, mIASetVB); MS(ID3D11DeviceContextVtbl, IASetIndexBuffer, mIASetIB); MS(ID3D11DeviceContextVtbl, VSSetShaderResources, mVSSetSRV); MS(ID3D11DeviceContextVtbl, PSSetShaderResources, mPSSetSRV);
    MS(ID3D11DeviceContextVtbl, VSSetConstantBuffers, mVSSetCB); MS(ID3D11DeviceContextVtbl, PSSetConstantBuffers, mPSSetCB); MS(ID3D11DeviceContextVtbl, DrawIndexed, mDrawIndexed);
    MS(ID3D11DeviceContext1Vtbl, VSSetConstantBuffers1, mVSSetCB1); MS(ID3D11DeviceContext1Vtbl, PSSetConstantBuffers1, mPSSetCB1);
#undef MS
}
