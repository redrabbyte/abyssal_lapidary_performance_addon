// Cut stones (shader_quick_cut_gems=1): draws them with a quicker pixel shader that gives the same picture (recipes\gem). It needs the stone's facets as constants, which a
// small calculation copies from the game's picture of them. Included by main.c.
// The driver doesn't let a draw see constants that were copied on the chip in the same batch of commands: it gets the content from before. So every stone
// has constants of its own, and after a copy for a new or changed stone the commands are sent off (Flush) before it is drawn.
#define GEM_PS 0x7ee6a108060c794dull     // the game's shader
#define STONE_ROWS 580
#define STONES 32
typedef struct { ID3D11Resource *pic; ID3D11Buffer *facets; u64 used, checked; int fresh; } Stone;   // pic: the game's picture (held, so its address stays taken); fresh: 1 until copied
static struct {
    void *dev;
    int ok, bad;
    ID3D11PixelShader *ps, *game;         // game: its shader while ours is set
    ID3D11ComputeShader *cs;
    ID3D11Buffer *list, *slot;            // slot: what the game had in constant place 2
    UINT first, num;
    ID3D11UnorderedAccessView *listU;
    Stone s[STONES]; int n; u64 stamp;
} ST;

static int stoneReady(void) {
    if (ST.dev == (void *)g_dev) return ST.ok;
    for (int i = 0; i < ST.n; i++) { ID3D11Resource_Release(ST.s[i].pic); ID3D11Buffer_Release(ST.s[i].facets); }
    memset(&ST, 0, sizeof ST);
    ST.dev = g_dev;
    char path[MAX_PATH + 60];
    snprintf(path, sizeof path, "%s\\gem-facets.cso", g_shaderDir);
    u32 n;
    void *p = rcFile(path, &n);
    if (p && FAILED(OD.CreateComputeShader(g_dev, p, n, NULL, &ST.cs))) ST.cs = NULL;
    free(p);
    ST.ok = ST.cs && SUCCEEDED(listBuffer(16, STONE_ROWS, &ST.list, NULL, &ST.listU));
    logf_("Quick cut stones: %s", ST.ok ? "ready" : "not available, file missing?");
    return ST.ok;
}
// Is the shader there? It is made from the game's (recipes.h), which takes about 20 seconds the first time.
static int stoneShader(void) {
    u32 n;
    const void *p = ST.ps || ST.bad ? NULL : rcGet(RI_STONE, &n);
    if (p) { if (FAILED(OD.CreatePixelShader(g_dev, p, n, NULL, &ST.ps))) { ST.ps = NULL; ST.bad = 1; } logf_("Quick cut stones: shader %s", ST.ps ? "ready" : "not usable"); }
    return ST.ps != NULL;
}
// The place for a stone; the one not used for the longest time makes room.
static Stone *stoneFind(ID3D11ShaderResourceView *sv) {
    ID3D11Resource *r = NULL;
    Stone *old = NULL;
    ID3D11ShaderResourceView_GetResource(sv, &r);
    if (!r) return NULL;
    for (int i = 0; i < ST.n; i++) {
        Stone *s = &ST.s[i];
        if (s->pic == r) { ID3D11Resource_Release(r); s->used = ++ST.stamp; return s; }
        if (!old || s->used < old->used) old = s;
    }
    if (ST.n < STONES) {
        D3D11_BUFFER_DESC d = { STONE_ROWS * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
        ID3D11Buffer *b = NULL;
        if (FAILED(ID3D11Device3_CreateBuffer(g_dev, &d, NULL, &b))) { ID3D11Resource_Release(r); return NULL; }
        old = &ST.s[ST.n++];
        *old = (Stone){ .facets = b };
    } else ID3D11Resource_Release(old->pic);
    old->pic = r; old->fresh = 1; old->used = ++ST.stamp;
    return old;
}
// The game writes to a resource: if it is a picture of facets, that stone has to be copied again.
static void stoneWrote(ID3D11Resource *r) { for (int i = 0; i < ST.n; i++) if (ST.s[i].pic == r) ST.s[i].fresh = 1; }
#define STONEWROTE(c, r) if (ST.n && mine(c)) stoneWrote(r);
// Before a draw of the game with GEM_PS.
static void stoneOn(void) {
    ID3D11DeviceContext4 *c = g_ctx4;
    ID3D11Buffer *cb = NULL, *cs0 = NULL;
    ID3D11ShaderResourceView *sv = NULL, *csv = NULL;
    ID3D11ComputeShader *cs = NULL;
    ID3D11UnorderedAccessView *cu = NULL, *none = NULL;
    UINT f = 0, n = 0, cf = 0, cn = 0;
    if (!stoneReady() || !stoneShader()) { g_stoneOwn++; return; }
    ID3D11DeviceContext4_PSGetConstantBuffers1(c, 1, 1, &cb, &f, &n);
    ID3D11DeviceContext4_PSGetShaderResources(c, 1, 1, &sv);
    Stone *k = cb && sv ? stoneFind(sv) : NULL;
    if (k) {
        if (k->fresh || g_skFrame - k->checked >= 8) {   // now and then without being told too, that one may be seen a frame later
            ownJob(&(OwnJob){ .type = DISPATCH, .a = 1, .b = 1, .c = 1, .cs = GEM_PS });   // under the game's name
            ID3D11DeviceContext4_CSGetShader(c, &cs, NULL, NULL);
            ID3D11DeviceContext4_CSGetConstantBuffers1(c, 0, 1, &cs0, &cf, &cn);
            ID3D11DeviceContext4_CSGetShaderResources(c, 0, 1, &csv);
            ID3D11DeviceContext4_CSGetUnorderedAccessViews(c, 0, 1, &cu);
            ID3D11DeviceContext4_CSSetShader(c, ST.cs, NULL, 0);
            ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 1, &cb, &f, &n);
            ID3D11DeviceContext4_CSSetShaderResources(c, 0, 1, &sv);
            ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 1, &ST.listU, NULL);
            ID3D11DeviceContext4_Dispatch(c, 1, 1, 1);
            ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 1, &none, NULL);
            ID3D11DeviceContext4_CopyResource(c, (ID3D11Resource *)k->facets, (ID3D11Resource *)ST.list);
            ID3D11DeviceContext4_CSSetShader(c, cs, NULL, 0);
            ID3D11DeviceContext4_CSSetConstantBuffers1(c, 0, 1, &cs0, &cf, &cn);
            ID3D11DeviceContext4_CSSetShaderResources(c, 0, 1, &csv);
            if (cu) { const UINT keep = ~0u; ID3D11DeviceContext4_CSSetUnorderedAccessViews(c, 0, 1, &cu, &keep); }
            if (k->fresh) { ID3D11DeviceContext4_Flush(c); g_stoneNew++; }
            ownEnd();
            k->fresh = 0; k->checked = g_skFrame;
        }
        ID3D11DeviceContext4_PSGetShader(c, &ST.game, NULL, NULL);
        ID3D11DeviceContext4_PSGetConstantBuffers1(c, 2, 1, &ST.slot, &ST.first, &ST.num);
        ID3D11DeviceContext4_PSSetShader(c, ST.ps, NULL, 0);
        ID3D11DeviceContext4_PSSetConstantBuffers(c, 2, 1, &k->facets);
        g_stoneQuick++;
    } else g_stoneOwn++;
    if (cb) ID3D11Buffer_Release(cb);
    if (cs0) ID3D11Buffer_Release(cs0);
    if (sv) ID3D11ShaderResourceView_Release(sv);
    if (csv) ID3D11ShaderResourceView_Release(csv);
    if (cs) ID3D11ComputeShader_Release(cs);
    if (cu) ID3D11UnorderedAccessView_Release(cu);
}
static void stoneOff(void) {
    ID3D11DeviceContext4_PSSetShader(g_ctx4, ST.game, NULL, 0);
    ID3D11DeviceContext4_PSSetConstantBuffers1(g_ctx4, 2, 1, &ST.slot, &ST.first, &ST.num);
    ID3D11PixelShader_Release(ST.game);
    if (ST.slot) ID3D11Buffer_Release(ST.slot);
    ST.game = NULL; ST.slot = NULL;
}
