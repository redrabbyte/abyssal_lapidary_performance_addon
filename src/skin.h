// Moving models (model_quick_animation=1). The game bends them with compute shaders into buffers of points, also the ones that aren't drawn afterwards.
// 1. A quicker shader with the same result (shaders\skin\fast.hlsl).
// 2. A model that hasn't been used in the last frames waits: its bones and settings are copied, and it is only bent when something is about to read
//    the points (as vertex buffer, through a view, or by a copy). A newer calculation for the same model replaces the waiting one.
//    Copying them on the chip costs as much as bending. So the game's writes to them are caught: it writes the bones into ordinary memory, which is only
//    sent to the chip when the model is bent, and the settings are noted as they pass by. Without those, the copies are made on the chip.
// Included by main.c.
#define SK_OUT 256
#define SK_SEC 24
#define SK_SLOT 256
#define SK_VIEW 1024
#define SK_BONE 512
#define SK_CB 32
#define SK_BONES 12288                           // 256 bones, more can't be addressed
typedef struct { int kind, slot, cpuCb, cpuBones; u32 groups; u64 frame; ID3D11ShaderResourceView *sv[5]; ID3D11UnorderedAccessView *uv[2]; void *res[5]; } SkSec;  // sv: the game's views, res: what they show
typedef struct { ID3D11Resource *pos, *tan; u64 read, wrote, stamp; int n; SkSec s[SK_SEC]; } SkOut;  // read, wrote: frame; one per buffer of points
typedef struct { ID3D11ShaderResourceView *key, *view; int how; u64 used; } SkView;
typedef struct { ID3D11Buffer *b; char *data; u32 size; int valid, dirty, mapped; u64 used, vs; } SkBone;  // a list of bones of the game's; valid: data is what the game wrote last, dirty: the buffer doesn't have it yet
static struct {
    void *dev;
    int ok, waiting, dirty;                      // calculations waiting
    u64 stamp, swept;
    ID3D11ComputeShader *cs[3];
    ID3D11Buffer *bones, *cb[SK_SLOT];
    ID3D11ShaderResourceView *bv[SK_SLOT];
    uint8_t taken[SK_SLOT];
    SkOut o[SK_OUT];
    uint16_t need[4096];                         // how many waiting calculations read something that may be this buffer
    uint8_t mark[4096];                          // 1 where a buffer of points or directions may be, for a quick no
    SkView v[SK_VIEW];
    SkBone b[SK_BONE];
    struct { ID3D11Buffer *b; int valid; u32 data[8]; } c[SK_CB];   // constant buffers the settings come in
    char *keep;                                  // SK_BONES bytes per slot
    u32 set[SK_SLOT][8];
    struct { ID3D11ComputeShader *cs; ID3D11ShaderResourceView *sv[5]; int n; } was;  // what the current quick calculation has replaced
} SK;
static int g_skLive, g_skBones, g_skCbs;         // models, lists of bones and settings buffers known
static int g_skinSet;                            // a quick calculation is set up, see skinOff
static u64 g_skFrame = 1;                       // goes up every time the game has drawn to its window, in menus too (g_frame doesn't); maybe more than once per frame
#define SKH(p) ((u32)(((size_t)(p) >> 4) * 2654435761u) >> 20 & 4095)
static u64 g_skNow, g_skLate, g_skLeft, g_skOwn, g_skGone, g_skViews, g_skGrp[4], g_skCopied, g_skCaught, g_skSent;
static const u64 kSkin[3] = { 0x1dfc4b0617825f71ull, 0x6923aea68b6892d2ull, 0x90f080ec91028443ull };
static int skinKind(u64 h) { for (int i = 0; i < 3; i++) if (h == kSkin[i]) return i; return -1; }

static void skinMarks(void) { memset(SK.mark, 0, sizeof SK.mark); for (int i = 0; i < g_skLive; i++) SK.mark[SKH(SK.o[i].pos)] = SK.mark[SKH(SK.o[i].tan)] = 1; for (int i = 0; i < g_skBones; i++) SK.mark[SKH(SK.b[i].b)] |= 2; for (int i = 0; i < g_skCbs; i++) SK.mark[SKH(SK.c[i].b)] |= 4; }
static SkBone *skinBone(void *res) { if (res && SK.mark[SKH(res)] & 2) for (int i = 0; i < g_skBones; i++) if ((void *)SK.b[i].b == res) return &SK.b[i]; return NULL; }
static void skinSend(SkBone *b) {                // the game's buffer gets what was written
    if (!b->dirty) return;
    D3D11_MAPPED_SUBRESOURCE m;
    b->dirty = 0; SK.dirty--;
    if (FAILED(ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)b->b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, b->data, b->size);
    ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)b->b, 0);
    g_skSent++;
}
// The game writes a list of bones: it gets ordinary memory. 0: not for us.
static int skinMap(ID3D11Resource *r, u32 sub, D3D11_MAP t, D3D11_MAPPED_SUBRESOURCE *m) {
    SkBone *b = skinBone(r);
    if (!b) { if (SK.mark[SKH(r)] & 4) for (int i = 0; i < g_skCbs; i++) if ((void *)SK.c[i].b == (void *)r) SK.c[i].valid = 0; return 0; }
    if (!g_skinOn || !m || sub || t != D3D11_MAP_WRITE_DISCARD || g_skFrame - b->vs <= 8) { if (t != D3D11_MAP_WRITE_DISCARD) skinSend(b); if (b->dirty) { b->dirty = 0; SK.dirty--; } b->valid = 0; return 0; }
    *m = (D3D11_MAPPED_SUBRESOURCE){ b->data, b->size, b->size };
    b->mapped = 1;
    return 1;
}
static int skinUnmap(ID3D11Resource *r) {
    SkBone *b = skinBone(r);
    if (!b || !b->mapped) return 0;
    b->mapped = 0; b->valid = 1; g_skCaught++;
    if (!b->dirty) { b->dirty = 1; SK.dirty++; }
    return 1;
}
static void skinUpdate(ID3D11Resource *r, const D3D11_BOX *x, const void *p) {  // settings on their way into a constant buffer
    if (!(SK.mark[SKH(r)] & 4)) return;
    for (int i = 0; i < g_skCbs; i++) if ((void *)SK.c[i].b == (void *)r) { if (x) SK.c[i].valid = 0; else { memcpy(SK.c[i].data, p, 32); SK.c[i].valid = 1; } }
}
static void skinDrop(SkOut *o, int i) {
    SkSec *s = &o->s[i];
    for (int k = 0; k < 5; k++) if (s->sv[k]) ID3D11ShaderResourceView_Release(s->sv[k]);
    for (int k = 0; k < 2; k++) if (s->uv[k]) ID3D11UnorderedAccessView_Release(s->uv[k]);
    for (int q = 1; q < 5; q++) if (s->res[q]) SK.need[SKH(s->res[q])]--;
    SK.taken[s->slot] = 0;
    memmove(s, s + 1, sizeof *s * (size_t)(o->n - i - 1));
    o->n--; SK.waiting--;
}
static void skinForget(SkOut *o) {
    while (o->n) skinDrop(o, o->n - 1);
    if (o->pos) ID3D11Resource_Release(o->pos);
    if (o->tan) ID3D11Resource_Release(o->tan);
    *o = SK.o[--g_skLive];
    memset(&SK.o[g_skLive], 0, sizeof *o);
    skinMarks();
}
static int skinReady(void) {
    if (SK.dev == (void *)g_dev) return SK.ok;
    if (SK.dev) while (g_skLive) skinForget(&SK.o[0]);
    if (SK.dev) for (int i = 0; i < SK_VIEW; i++) if (SK.v[i].key) { ID3D11ShaderResourceView_Release(SK.v[i].key); if (SK.v[i].view) ID3D11ShaderResourceView_Release(SK.v[i].view); }
    if (SK.dev) { for (int i = 0; i < g_skBones; i++) { ID3D11Buffer_Release(SK.b[i].b); free(SK.b[i].data); } for (int i = 0; i < g_skCbs; i++) ID3D11Buffer_Release(SK.c[i].b); }
    char *keep = SK.keep;
    memset(&SK, 0, sizeof SK); g_skLive = g_skBones = g_skCbs = 0;
    SK.dev = g_dev;
    SK.keep = keep ? keep : malloc(SK_SLOT * SK_BONES);
    static const char *name[3] = { "8", "4", "c" };
    int good = SK.keep != NULL;
    for (int i = 0; i < 3; i++) {
        char path[MAX_PATH + 60];
        snprintf(path, sizeof path, "%s\\skin-%s.cso", g_shaderDir, name[i]);
        FILE *f = fopen(path, "rb");
        void *p = f ? malloc(1 << 18) : NULL;
        size_t n = p ? fread(p, 1, 1 << 18, f) : 0;
        if (f) fclose(f);
        good &= n && SUCCEEDED(OD.CreateComputeShader(g_dev, p, n, NULL, &SK.cs[i]));
        free(p);
    }
    D3D11_BUFFER_DESC b = { SK_SLOT * SK_BONES, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0 };
    good = good && SUCCEEDED(OD.CreateBuffer(g_dev, &b, NULL, &SK.bones));
    for (int i = 0; i < SK_SLOT && good; i++) {
        D3D11_SHADER_RESOURCE_VIEW_DESC d = { .Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX };
        d.BufferEx.FirstElement = (UINT)i * SK_BONES / 4; d.BufferEx.NumElements = SK_BONES / 4; d.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        good &= SUCCEEDED(ID3D11Device3_CreateShaderResourceView(g_dev, (ID3D11Resource *)SK.bones, &d, &SK.bv[i]));
        D3D11_BUFFER_DESC q = { 32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
        good &= SUCCEEDED(OD.CreateBuffer(g_dev, &q, NULL, &SK.cb[i]));
    }
    SK.ok = good;
    logf_("Moving models: %s", good ? "ready" : "not available, files missing?");
    return SK.ok;
}
// Another view of the buffer behind a view of the game. how: 0 bones as raw memory, 1 bone list of 16 bytes, 2 bone list of 8 bytes.
static ID3D11ShaderResourceView *skinView(ID3D11ShaderResourceView *key, int how) {
    u32 h = (u32)(((size_t)key >> 4) * 2654435761u) >> 22;
    int spare = -1;
    for (int i = 0; i < 32; i++) {
        SkView *v = &SK.v[(h + (u32)i) % SK_VIEW];
        if (v->key == key && v->how == how) { v->used = g_skFrame; return v->view; }
        if (!v->key && spare < 0) spare = (int)((h + (u32)i) % SK_VIEW);
    }
    if (spare < 0) return NULL;
    static const struct { DXGI_FORMAT was, f; u32 in, out; } K[3] = { { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32_TYPELESS, 16, 4 }, 
                                                             { DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32G32B32A32_UINT, 4, 16 }, { DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32G32_UINT, 4, 8 } };
    D3D11_SHADER_RESOURCE_VIEW_DESC d, q = { .Format = K[how].f };
    ID3D11Resource *r = NULL;
    ID3D11ShaderResourceView *view = NULL;
    const char *no = NULL;
    ID3D11ShaderResourceView_GetDesc(key, &d);
    u32 first = 0, num = 0;
    if (d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER) { first = d.Buffer.FirstElement; num = d.Buffer.NumElements; }
    else if (d.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX && !d.BufferEx.Flags) { first = d.BufferEx.FirstElement; num = d.BufferEx.NumElements; }
    else no = "not a plain buffer";
    if (!no && d.Format != K[how].was) no = "another format";
    if (!no && first * K[how].in % K[how].out) no = "start doesn't fit";
    ID3D11ShaderResourceView_GetResource(key, &r);
    D3D11_BUFFER_DESC bd = { 0 };
    if (!no) {
        ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &bd);
        if (!how) {
            if (!(bd.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS)) no = "no raw memory";
            q.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            q.BufferEx.FirstElement = first * 4; q.BufferEx.NumElements = num * 4; q.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        } else {
            q.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            q.Buffer.FirstElement = first * K[how].in / K[how].out; q.Buffer.NumElements = num * K[how].in / K[how].out;
        }
        if (!no && FAILED(ID3D11Device3_CreateShaderResourceView(g_dev, r, &q, &view))) { view = NULL; no = "Windows refused"; }
    }
    static int told[3];
    if (told[how]++ < 3) logf_("Moving models: view %d, format %d, from %u, %u values, buffer of %u bytes, use %d, bind %x, misc %x: %s", how, d.Format, first, num, bd.ByteWidth, bd.Usage, bd.BindFlags, bd.MiscFlags, no ? no : "ok");
    if (r) ID3D11Resource_Release(r);
    ID3D11ShaderResourceView_AddRef(key);        // so its address stays unique
    SK.v[spare] = (SkView){ key, view, how, g_skFrame };
    g_skViews++;
    return view;
}
// The quick shader's inputs for the game's; bones may stay NULL (then they have to be copied). 0: not possible.
static int skinInputs(int kind, ID3D11ShaderResourceView **sv, ID3D11ShaderResourceView **to) {
    int w = kind == 2 ? 2 : 1;
    for (int i = 0; i < w + 3; i++) if (!sv[i]) return 0;
    to[0] = skinView(sv[0], 0);
    if (kind == 2) to[1] = sv[1];
    to[w] = skinView(sv[w], kind == 1 ? 2 : 1);
    to[w + 1] = sv[w + 1];
    to[w + 2] = sv[w + 2];
    return to[w] != NULL;
}
static int skinSlot(void) { static int at; for (int i = 0; i < SK_SLOT; i++) { int k = (at + i) % SK_SLOT; if (!SK.taken[k]) { at = k + 1; return k; } } return -1; }
static int skinCopyBones(ID3D11ShaderResourceView *v, int slot) {
    D3D11_SHADER_RESOURCE_VIEW_DESC d;
    ID3D11Resource *r = NULL;
    ID3D11ShaderResourceView_GetDesc(v, &d);
    if (d.Format != DXGI_FORMAT_R32G32B32A32_FLOAT || (d.ViewDimension != D3D11_SRV_DIMENSION_BUFFER && d.ViewDimension != D3D11_SRV_DIMENSION_BUFFEREX)) return 0;
    u32 first = d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER ? d.Buffer.FirstElement : d.BufferEx.FirstElement, num = d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER ? d.Buffer.NumElements : d.BufferEx.NumElements;
    if (num > SK_BONES / 16) num = SK_BONES / 16;
    D3D11_BOX b = { first * 16, 0, 0, (first + num) * 16, 1, 1 };
    ID3D11ShaderResourceView_GetResource(v, &r);
    ID3D11DeviceContext4_CopySubresourceRegion(g_ctx4, (ID3D11Resource *)SK.bones, 0, (UINT)slot * SK_BONES, 0, 0, r, 0, &b);
    ID3D11Resource_Release(r);
    g_skCopied++;
    return 1;
}
static void skinJob(int kind, u32 groups, u32 what) {  // recorded under the game's name; what: 1 kept for later, 2 done later
    ownJob(&(OwnJob){ .type = DISPATCH, .a = groups, .b = what, .cs = kSkin[kind] });
}
static SkOut *skinNewest(ID3D11Resource *tan) { SkOut *n = NULL; for (int i = 0; i < g_skLive; i++) if (SK.o[i].tan == tan && (!n || SK.o[i].stamp > n->stamp)) n = &SK.o[i]; return n; }
// Does the waiting calculations of one model now. Everything of the game's that is changed is put back.
static void skinRun(SkOut *o) {
    for (int i = o->n - 1; i >= 0; i--) if (o->s[i].frame != o->wrote) { skinDrop(o, i); g_skGone++; }  // the model was bent again since, without this part
    if (!o->n) return;
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11ComputeShader *cs = NULL;
    ID3D11ShaderResourceView *sv[5] = { 0 }, *none[5] = { 0 };
    ID3D11UnorderedAccessView *uv[2] = { 0 }, *noU[2] = { 0 };
    ID3D11Buffer *cb = NULL;
    UINT f = 0, n = 0, keep[2] = { ~0u, ~0u };
    // Two buffers of points can share one of directions. Then only the newest calculation may write that one.
    int newest = skinNewest(o->tan) == o;
    u32 groups = 0;
    for (int i = 0; i < o->n; i++) groups += o->s[i].groups;
    skinJob(o->s[0].kind, groups, 2);
    ID3D11DeviceContext4_CSGetShader(c, &cs, NULL, NULL);
    ID3D11DeviceContext4_CSGetShaderResources(c, 0, 5, sv);
    ID3D11DeviceContext4_CSGetUnorderedAccessViews(c, 0, 2, uv);
    ID3D11DeviceContext4_CSGetConstantBuffers1(c, 0, 1, &cb, &f, &n);
    for (int i = 0; i < o->n; i++) {
        SkSec *s = &o->s[i];
        ID3D11ShaderResourceView *in[5] = { 0 };
        ID3D11UnorderedAccessView *to[2] = { newest ? s->uv[0] : NULL, s->uv[1] };
        if (!skinInputs(s->kind, s->sv, in)) continue;  // can't happen: checked when it was kept
        in[0] = SK.bv[s->slot];
        D3D11_BOX x = { (UINT)s->slot * SK_BONES, 0, 0, (UINT)s->slot * SK_BONES + (UINT)s->cpuBones, 1, 1 };
        if (s->cpuBones) ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)SK.bones, 0, &x, SK.keep + s->slot * SK_BONES, 0, 0);
        if (s->cpuCb) ID3D11DeviceContext4_UpdateSubresource(c, (ID3D11Resource *)SK.cb[s->slot], 0, NULL, SK.set[s->slot], 0, 0);
        ID3D11DeviceContext4_CSSetShaderResources(c, 0, 5, none);
        ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, to, keep);
        ID3D11DeviceContext4_CSSetShaderResources(c, 0, 5, in);
        ID3D11DeviceContext4_CSSetConstantBuffers(c, 0, 1, &SK.cb[s->slot]);
        ID3D11DeviceContext4_CSSetShader(c, SK.cs[s->kind], NULL, 0);
        ID3D11DeviceContext4_Dispatch(c, s->groups, 1, 1);
        g_skLate++;
    }
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, noU, keep);
    ID3D11DeviceContext4_CSSetShaderResources(c, 0, 5, sv);
    ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 2, uv, keep);
    ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 1, &cb, cb ? &f : NULL, cb ? &n : NULL);
    ID3D11DeviceContext4_CSSetShader(c, cs, NULL, 0);
    ownEnd();
    if (cs) ID3D11ComputeShader_Release(cs);
    if (cb) ID3D11Buffer_Release(cb);
    for (int i = 0; i < 5; i++) if (sv[i]) ID3D11ShaderResourceView_Release(sv[i]);
    for (int i = 0; i < 2; i++) if (uv[i]) ID3D11UnorderedAccessView_Release(uv[i]);
    g_skGrp[2] += groups;
    while (o->n) skinDrop(o, o->n - 1);
}
// Something is about to read (or change) this resource.
static void skinUse(void *res) {
    if (!res || !SK.mark[SKH(res)]) return;
    if (SK.mark[SKH(res)] & 2) { SkBone *b = skinBone(res); if (b) skinSend(b); }
    for (int i = 0; i < g_skLive; i++) {
        SkOut *o = &SK.o[i];
        if ((void *)o->pos != res && ((void *)o->tan != res || skinNewest(o->tan) != o)) continue;
        o->read = g_skFrame;
        if (o->n) skinRun(o);
    }
}
static void skinUseVB(void *res) {               // the game's lists of bones may also be bound as points; while one is, it is written the usual way
    SkBone *b = skinBone(res);
    if (b) b->vs = g_skFrame;
    skinUse(res);
}
static void skinCopyTo(void *res) { SkBone *b = skinBone(res); if (b) { skinSend(b); b->valid = 0; } }
static void skinUseView(ID3D11View *v) {
    ID3D11Resource *r = NULL;
    if (!v) return;
    ID3D11View_GetResource(v, &r);
    if (r) { skinUse(r); ID3D11Resource_Release(r); }
}
static Note *viewNote(ID3D11View *v);
static void skinUseCS(ID3D11View *v) {           // bones are not looked at here: skinSee and skinOther do that when a calculation really uses them
    ID3D11Resource *r = NULL;
    if (!v) return;
    Note *k = viewNote(v);
    if (k) { if (SK.mark[SKH(k->res)] & 1 && !skinBone(k->res)) skinUse(k->res); return; }
    ID3D11View_GetResource(v, &r);
    if (r) { if (SK.mark[SKH(r)] & 1 && !skinBone(r)) skinUse(r); ID3D11Resource_Release(r); }
}
static void skinUseVS(ID3D11View *v) {           // a list of bones that a vertex shader reads could be written again while it is set: that goes the usual way
    ID3D11Resource *r = NULL;
    if (!v) return;
    Note *k = viewNote(v);
    if (k) { if (SK.mark[SKH(k->res)]) { SkBone *b = skinBone(k->res); if (b) b->vs = g_skFrame; skinUse(k->res); } return; }
    ID3D11View_GetResource(v, &r);
    if (!r) return;
    SkBone *b = skinBone(r);
    if (b) b->vs = g_skFrame;
    skinUse(r);
    ID3D11Resource_Release(r);
}
// The game changes a buffer: what waits for its old contents has to be done first. Bones and settings are copies, so they don't count.
static void skinTouch(void *res) {
    if (!SK.waiting || (!(SK.mark[SKH(res)] & 1) && !SK.need[SKH(res)])) return;
    for (int i = 0; i < g_skLive; i++) {
        SkOut *o = &SK.o[i];
        int hit = o->n && ((void *)o->pos == res || (void *)o->tan == res);
        for (int k = 0; k < o->n && !hit; k++) for (int q = 1; q < 5; q++) hit |= o->s[k].res[q] == res;
        if (hit) skinRun(o);
    }
}
static void skinSweep(void) {
    if (SK.swept == g_skFrame) return;
    SK.swept = g_skFrame;
    for (int i = g_skLive - 1; i >= 0; i--) {
        SkOut *o = &SK.o[i];
        if (g_skFrame - o->wrote > 1200 && g_skFrame - o->read > 1200) { skinRun(o); skinForget(&SK.o[i]); }  // left alone for long: finish it and let go
    }
    for (int i = g_skBones - 1; i >= 0; i--) if (g_skFrame - SK.b[i].used > 1200 && !SK.b[i].mapped) {
        skinSend(&SK.b[i]);
        ID3D11Buffer_Release(SK.b[i].b); free(SK.b[i].data);
        SK.b[i] = SK.b[--g_skBones];
        skinMarks();
    }
    for (int i = 0; i < 16; i++) {               // views nobody asked for in a while, a few per frame
        SkView *v = &SK.v[(g_skFrame * 16 + (u64)i) % SK_VIEW];
        if (v->key && g_skFrame - v->used > 600) { ID3D11ShaderResourceView_Release(v->key); if (v->view) ID3D11ShaderResourceView_Release(v->view); *v = (SkView){ 0 }; }
    }
}
// The game's list of bones behind a view, if it is one whose contents can be caught. Known from its first use on.
static SkBone *skinKnow(ID3D11ShaderResourceView *v) {
    ID3D11Resource *r = NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC d;
    if (!v) return NULL;
    ID3D11ShaderResourceView_GetDesc(v, &d);
    ID3D11ShaderResourceView_GetResource(v, &r);
    SkBone *b = skinBone(r);
    if (!b && r && d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER && !d.Buffer.FirstElement && g_skBones < SK_BONE) {
        D3D11_BUFFER_DESC q;
        char *data;
        ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &q);
        if (q.Usage == D3D11_USAGE_DYNAMIC && (q.BindFlags & ~(UINT)D3D11_BIND_VERTEX_BUFFER) == D3D11_BIND_SHADER_RESOURCE && q.ByteWidth <= 65536 && (data = calloc(1, q.ByteWidth))) {
            b = &SK.b[g_skBones++];
            Note *k = noteFind(r);               // only as much as the game wanted
            *b = (SkBone){ .b = (ID3D11Buffer *)r, .data = data, .size = k && k->asked ? k->asked : q.ByteWidth };
            ID3D11Resource_AddRef(r);
            skinMarks();
        }
    }
    if (b) b->used = g_skFrame;
    if (r) ID3D11Resource_Release(r);
    return b;
}
static u32 *skinSettings(ID3D11Buffer *cb, u32 first) {  // what the game wrote into it last, or NULL
    for (int i = 0; i < g_skCbs; i++) if (SK.c[i].b == cb) return SK.c[i].valid && !first ? SK.c[i].data : NULL;
    if (g_skCbs < SK_CB) { SK.c[g_skCbs].valid = 0; SK.c[g_skCbs++].b = cb; ID3D11Buffer_AddRef(cb); skinMarks(); }
    return NULL;
}
// A calculation of the game's. 0: goes ahead (maybe with the quick shader, see skinOff), 1: it waits.
static int skinSee(int kind, u32 groups, u32 y, u32 z) {
    if (!skinReady()) return 0;
    if (!g_skinOn && !g_skLive) return 0;
    skinSweep();
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11ShaderResourceView *sv[5] = { 0 }, *in[5] = { 0 };
    ID3D11UnorderedAccessView *uv[2] = { 0 };
    ID3D11Buffer *cb = NULL;
    ID3D11Resource *tan = NULL, *pos = NULL;
    UINT f = 0, n = 0;
    SkOut *o = NULL;
    int res = 0, slot = -1;
    ID3D11DeviceContext4_CSGetShaderResources(c, 0, kind == 2 ? 5 : 4, sv);
    ID3D11DeviceContext4_CSGetUnorderedAccessViews(c, 0, 2, uv);
    if (uv[0]) ID3D11UnorderedAccessView_GetResource(uv[0], &tan);
    if (uv[1]) ID3D11UnorderedAccessView_GetResource(uv[1], &pos);
    SkBone *bone = skinKnow(sv[0]);
    int good = tan && pos && y == 1 && z == 1 && skinInputs(kind, sv, in);
    if (tan && pos) {
        for (int i = 0; i < g_skLive && !o; i++) if (SK.o[i].pos == pos && SK.o[i].tan == tan) o = &SK.o[i];
        if (!o && g_skLive < SK_OUT) {
            o = &SK.o[g_skLive++];
            *o = (SkOut){ .pos = pos, .tan = tan, .read = g_skFrame };  // counts as used, so it is bent at once the first times
            ID3D11Resource_AddRef(pos); ID3D11Resource_AddRef(tan);
            skinMarks();
        }
    }
    if (o) {
        o->wrote = g_skFrame; o->stamp = ++SK.stamp;
        for (int i = 0; i < o->n; i++) {         // replaces a waiting calculation of the same part from an earlier frame
            SkSec *s = &o->s[i];
            if (s->frame == g_skFrame || s->kind != kind || s->groups != groups || memcmp(s->sv + 1, sv + 1, sizeof *sv * 4)) continue;
            skinDrop(o, i); g_skGone++;
            break;
        }
    }
    if (o && good && g_skinOn && g_skFrame - o->read > 8 && o->n < SK_SEC && (slot = skinSlot()) >= 0) {
        ID3D11DeviceContext4_CSGetConstantBuffers1(c, 0, 1, &cb, &f, &n);
        D3D11_BUFFER_DESC bd = { 0 };
        if (cb) ID3D11Buffer_GetDesc(cb, &bd);
        if (cb && f * 16 + 32 <= bd.ByteWidth) {
            u32 *set = skinSettings(cb, f);
            int cpu = bone && bone->valid ? (int)(bone->size < SK_BONES ? bone->size : SK_BONES) : 0, chip = !set || !cpu;
            if (chip) skinJob(kind, 0, 1);
            D3D11_BOX x = { f * 16, 0, 0, f * 16 + 32, 1, 1 };
            if (set) memcpy(SK.set[slot], set, 32);
            else ID3D11DeviceContext4_CopySubresourceRegion(c, (ID3D11Resource *)SK.cb[slot], 0, 0, 0, 0, (ID3D11Resource *)cb, 0, &x);
            if (cpu) memcpy(SK.keep + slot * SK_BONES, bone->data, (size_t)cpu); else if (bone) skinSend(bone);
            if (cpu || skinCopyBones(sv[0], slot)) {
                SkSec *s = &o->s[o->n++];
                *s = (SkSec){ .kind = kind, .slot = slot, .cpuCb = set != NULL, .cpuBones = cpu, .groups = groups, .frame = g_skFrame };
                for (int i = 0; i < 5; i++) if ((s->sv[i] = i < (kind == 2 ? 5 : 4) ? sv[i] : NULL)) { ID3D11Resource *r = NULL; ID3D11ShaderResourceView_AddRef(s->sv[i]); ID3D11ShaderResourceView_GetResource(s->sv[i], &r); s->res[i] = r; if (i) SK.need[SKH(r)]++; ID3D11Resource_Release(r); }
                for (int i = 0; i < 2; i++) { s->uv[i] = uv[i]; ID3D11UnorderedAccessView_AddRef(uv[i]); }
                SK.taken[slot] = 1; SK.waiting++;
                res = 1;
                g_skLeft++; g_skGrp[1] += groups;
            }
            if (chip) ownEnd();
        }
        if (cb) ID3D11Buffer_Release(cb);
    }
    if (!res && bone) skinSend(bone);
    if (!res && good && g_skinOn) {              // now, with the quick shader
        if (!in[0] && (slot = skinSlot()) >= 0 && skinCopyBones(sv[0], slot)) in[0] = SK.bv[slot];  // the slot isn't kept: the chip works in order
        if (in[0]) {
            SK.was.n = kind == 2 ? 5 : 4;
            for (int i = 0; i < 5; i++) { SK.was.sv[i] = sv[i]; if (sv[i]) ID3D11ShaderResourceView_AddRef(sv[i]); }
            ID3D11DeviceContext4_CSGetShader(c, &SK.was.cs, NULL, NULL);
            ID3D11DeviceContext4_CSSetShaderResources(c, 0, (UINT)SK.was.n, in);
            ID3D11DeviceContext4_CSSetShader(c, SK.cs[kind], NULL, 0);
            g_skinSet = 1;
            g_skNow++; g_skGrp[0] += groups;
        }
    }
    if (!res && !g_skinSet) { g_skOwn++; g_skGrp[3] += groups; }
    if (tan) ID3D11Resource_Release(tan);
    if (pos) ID3D11Resource_Release(pos);
    for (int i = 0; i < 5; i++) if (sv[i]) ID3D11ShaderResourceView_Release(sv[i]);
    for (int i = 0; i < 2; i++) if (uv[i]) ID3D11UnorderedAccessView_Release(uv[i]);
    return res;
}
static void skinOff(void) {                      // after the quick calculation
    ID3D11DeviceContext4_CSSetShaderResources(g_ctx4, 0, (UINT)SK.was.n, SK.was.sv);
    ID3D11DeviceContext4_CSSetShader(g_ctx4, SK.was.cs, NULL, 0);
    for (int i = 0; i < 5; i++) { if (SK.was.sv[i]) ID3D11ShaderResourceView_Release(SK.was.sv[i]); SK.was.sv[i] = NULL; }
    if (SK.was.cs) ID3D11ComputeShader_Release(SK.was.cs);
    SK.was.cs = NULL;
    g_skinSet = 0;
}
// Any other calculation: it might use the points of a waiting model.
static void skinOther(void) {
    if (SK.dirty) {                              // or the bones
        ID3D11ShaderResourceView *sv[16] = { 0 };
        ID3D11DeviceContext4_CSGetShaderResources(g_ctx4, 0, 16, sv);
        for (int i = 0; i < 16; i++) if (sv[i]) { ID3D11Resource *r = NULL; ID3D11ShaderResourceView_GetResource(sv[i], &r); SkBone *b = skinBone(r); if (b) skinSend(b); if (r) ID3D11Resource_Release(r); ID3D11ShaderResourceView_Release(sv[i]); }
    }
    if (!SK.waiting) return;
    ID3D11UnorderedAccessView *uv[8] = { 0 };
    ID3D11DeviceContext4_CSGetUnorderedAccessViews(g_ctx4, 0, 8, uv);
    for (int i = 0; i < 8; i++) if (uv[i]) { skinUseView((ID3D11View *)uv[i]); ID3D11UnorderedAccessView_Release(uv[i]); }
}
