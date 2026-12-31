// hidden_fewer_tests_group_size=N: tests for hidden objects in groups. The engine draws a box per object and asks the chip whether any of it is visible (engine_skip_hidden_objects=1), up to 650 per frame here, nearly all one by one:
// question, buffer, draw, end of question. It only groups fixed objects that were hidden before, never movable ones, and nearly everything in this game is movable.
// Here the boxes of a run are held back until the game does something else. Those hidden for hidden_fewer_tests_wait frames are drawn N at a time with one question of our own:
// - nothing visible: exactly the answer each of them would have got;
// - something visible: all of the group count as barely visible (1 pixel), are drawn by the game for one frame, and are tested one by one in the next. Nothing appears later than without groups.
// hidden_fewer_tests_every_nth_frame=N: a box that was visible hidden_fewer_tests_wait times in a row is asked about only in every Nth frame; in between the game gets the last answer again. So something that has just been hidden is
// drawn up to N-1 frames longer; nothing is ever missing. Many movable things (the rough stones) are in full view and tested in every frame all the same.
// Which box is which: the game writes their corners relative to the camera, so a box is found again by its size and place after taking off the way the camera went (boxMatch).
// Anything unusual (other shader, unknown contents, other pattern of corners) is passed on unchanged. No address in the game is needed. Included by main.c.
//
// While boxes are held back the context has another table of functions (g_boxVt): every entry sends them off first and then goes on to the normal one, except the four calls a box test consists of.
#define BX_MAX 2048
#define BX_SETS 4                                // frames remembered
#define BX_ASKS 1024                             // questions of our own, used in turn
#define BX_STRIDE 12
#define BX_KEPT 0xffffffffu                      // Note.bxAsk: the answer is in bxVal
static void STDMETHODCALLTYPE hBegin(Ctx *c, ID3D11Asynchronous *a);
static void STDMETHODCALLTYPE hDrawIndexed(Ctx *c, UINT n, UINT s, INT b);
static void STDMETHODCALLTYPE hIASetVB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *st, const UINT *o);
typedef struct { ID3D11Asynchronous *q; ID3D11Buffer *vb; u32 off, n, start; int base; u32 stride; } BxTest;
typedef struct { float lo[3], sz[3]; uint8_t known, hidden, rest; uint16_t age; u32 px; } BxBox;      // age: the same answer so many times in a row; rest: frames since it was asked; px: how much of it is visible
typedef struct { u32 gen; int n, answers, kept, last; u64 frame; BxBox b[BX_MAX]; } BxSet;
typedef struct { u32 key; int at; u64 used; BxSet s[BX_SETS]; } BxView;             // one per size of the depth picture
static struct {
    Ctx *c; void *dev; int bad;
    BxTest t[BX_MAX]; int n;
    ID3D11Asynchronous *open; int drawn, vbSet; BxTest o;                           // the question that is open, its draw
    ID3D11Buffer *vb; u32 stride, off;                                              // set last while holding back
    struct { void *res; char *data; int valid; u64 used; } buf[8]; int nBuf; u32 size; u64 clock;   // what the game wrote into the corner buffers
    ID3D11Buffer *ibSeen; int ibOk, ibReads; uint16_t pat[36];
    ID3D11Buffer *ib; u32 ibAt;
    struct { ID3D11Query *q; u32 gen; int state, n; u64 val, frame; } a[BX_ASKS]; u32 nextAsk, asks, askGen, gen;
    BxView *v[2];
} BX = { .size = 65536 };
static u32 g_bxEnd[SLOTS];                       // which call ended a run, by its place in the table of functions
static u64 g_bxKept, g_bxRuns, g_bxAll, g_bxSingle, g_bxIn, g_bxDraws, g_bxOpened, g_bxExtra, g_bxNew, g_bxPlain, g_bxT;
static void *g_boxVt[SLOTS];

static void boxSpoil(void *r) { for (int i = 0; i < BX.nBuf; i++) if (BX.buf[i].res == r) BX.buf[i].valid = 0; }
static void boxWrote(void *r, const D3D11_BOX *b, const void *p) {     // a buffer of the size the corners are in
    int at = -1;
    for (int i = 0; i < BX.nBuf; i++) if (BX.buf[i].res == r) at = i;
    if (at < 0) {
        if (b && (b->left || b->right < BX.size)) return;
        if (BX.nBuf < 8) { if (!(BX.buf[BX.nBuf].data = malloc(BX.size))) return; at = BX.nBuf++; }
        else { at = 0; for (int i = 1; i < 8; i++) if (BX.buf[i].used < BX.buf[at].used) at = i; }
        BX.buf[at].res = r; BX.buf[at].valid = 0;
    }
    u32 from = b ? b->left : 0, to = b ? b->right : BX.size;
    if (from > to || to > BX.size) { BX.buf[at].valid = 0; return; }
    memcpy(BX.buf[at].data + from, p, to - from);
    if (!from && to == BX.size) BX.buf[at].valid = 1;
    BX.buf[at].used = ++BX.clock;
}
static const float *boxCorners(ID3D11Buffer *vb, u32 off) {
    for (int i = 0; i < BX.nBuf; i++) if (BX.buf[i].res == (void *)vb) return BX.buf[i].valid && off + 96 <= BX.size ? (const float *)(BX.buf[i].data + off) : NULL;
    return NULL;
}

// The game's list of corners must be the same 36 numbers over and over, 8 further each time. Read back once.
static int boxPattern(ID3D11Buffer *ib) {
    if (ib == BX.ibSeen) return BX.ibOk;
    if (BX.ibReads >= 8) return 0;
    D3D11_BUFFER_DESC d; ID3D11Buffer *s = NULL; D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Buffer_GetDesc(ib, &d);
    if (BX.ibSeen) ID3D11Buffer_Release(BX.ibSeen);
    ID3D11Buffer_AddRef(ib); BX.ibSeen = ib; BX.ibOk = 0; BX.ibReads++;
    if (d.ByteWidth < 72 || d.ByteWidth > 65536 || d.Usage == D3D11_USAGE_DYNAMIC) return 0;
    D3D11_BUFFER_DESC sd = { d.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
    if (FAILED(OD.CreateBuffer(g_dev, &sd, NULL, &s))) return 0;
    ID3D11DeviceContext4_CopyResource(g_ctx4, (ID3D11Resource *)s, (ID3D11Resource *)ib);
    if (SUCCEEDED(ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m))) {
        const uint16_t *x = m.pData; int ok = 1;
        memcpy(BX.pat, x, 72);
        for (int i = 0; i < 36; i++) ok &= x[i] < 8;
        for (u32 i = 36; i < d.ByteWidth / 72 * 36; i++) ok &= x[i] == x[i % 36] + 8 * (i / 36);
        BX.ibOk = ok;
        ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)s, 0);
    }
    ID3D11Buffer_Release(s);
    logf_("Box tests: list of corners %s", BX.ibOk ? "as expected, groups are possible" : "unknown, no groups");
    return BX.ibOk;
}

static int bxNear(float a, float b) { float d = fabsf(a - b); return d < 0.03f + 5e-7f * fabsf(b); }
static int bxSize(const BxBox *a, const BxBox *b) {   // rounding goes with the distance from the camera
    float t = 0.02f + 5e-7f * (fabsf(b->lo[0]) + fabsf(b->lo[1]) + fabsf(b->lo[2]));
    return fabsf(a->sz[0] - b->sz[0]) < t && fabsf(a->sz[1] - b->sz[1]) < t && fabsf(a->sz[2] - b->sz[2]) < t;
}
// Finds the boxes of the new set `b` in the older one `a`: at[i] is the place there, or -1. Both are in the game's own order, with some missing or added. Only from box `from` on:
// when something else came in between, a frame has several runs. Returns the place after the last one found.
static int boxMatch(const BxSet *a, const BxSet *b, int from, int start, int *at) {
    float c[128][3]; int nc = 0, best = -1, most = 0;
    int cnt = b->n - from;
    for (int i = from; i < b->n; i++) at[i] = -1;
    if (!a->n || cnt < 1) return start;
    // How far the camera went: 24 boxes all over the list, each with those of the same size nearby; the difference most of them agree on.
    for (int k = 0; k < 24 && nc < 128; k++) {
        int i = from + (int)((long long)k * cnt / 24), mid = start + (int)((long long)(i - from) * (a->n - start) / cnt), got = 0;
        for (int s = 0; s < 192 && got < 5 && nc < 128; s++) {
            int j = mid + (s & 1 ? -(s + 1) / 2 : s / 2);
            if (j < 0 || j >= a->n || !bxSize(&a->b[j], &b->b[i])) continue;
            for (int x = 0; x < 3; x++) c[nc][x] = b->b[i].lo[x] - a->b[j].lo[x];
            nc++; got++;
        }
    }
    for (int i = 0; i < nc; i++) {
        int n = 0;
        for (int j = 0; j < nc; j++) n += fabsf(c[i][0] - c[j][0]) < .05f && fabsf(c[i][1] - c[j][1]) < .05f && fabsf(c[i][2] - c[j][2]) < .05f;
        if (n > most) { most = n; best = i; }
    }
    if (best < 0 || (most < 3 && cnt > 8)) return start;
    const float *d = c[best];
    int j = start;
    for (int i = from; i < b->n; i++) {
        const BxBox *y = &b->b[i]; float w[3] = { y->lo[0] - d[0], y->lo[1] - d[1], y->lo[2] - d[2] };
        for (int s = 0; s < 80; s++) {
            int k = s < 64 ? j + s : j - (s - 63);
            if (k < 0 || k >= a->n) continue;
            const BxBox *x = &a->b[k];
            if (bxNear(x->lo[0], w[0]) && bxNear(x->lo[1], w[1]) && bxNear(x->lo[2], w[2]) && bxSize(x, y)) { at[i] = k; if (k >= j) j = k + 1; break; }
        }
    }
    return j;
}

static BxView *boxView(void) {
    u32 key = g_rtw << 16 ^ g_rth; int at = 0;
    for (int i = 0; i < 2; i++) if (BX.v[i] && BX.v[i]->key == key) { BX.v[i]->used = ++BX.clock; return BX.v[i]; }
    for (int i = 0; i < 2; i++) { if (!BX.v[i]) { if (!(BX.v[i] = calloc(1, sizeof(BxView)))) return NULL; at = i; break; } if (BX.v[i]->used < BX.v[at]->used) at = i; }
    BxView *v = BX.v[at];
    for (int i = 0; i < BX_SETS; i++) v->s[i].gen = 0, v->s[i].n = v->s[i].answers = 0;
    v->key = key; v->at = 0; v->used = ++BX.clock;
    return v;
}
static void boxDevice(void) {                    // a new device: everything of the old one goes
    for (int i = 0; i < BX_ASKS; i++) { if (BX.a[i].q) ID3D11Query_Release(BX.a[i].q); BX.a[i].q = NULL; BX.a[i].gen = 0; }
    BX.asks = BX.nextAsk = 0;
    if (BX.ib) ID3D11Buffer_Release(BX.ib);
    if (BX.ibSeen) ID3D11Buffer_Release(BX.ibSeen);
    BX.ib = BX.ibSeen = NULL; BX.ibReads = 0; BX.bad = 0;
    for (int i = 0; i < BX.nBuf; i++) BX.buf[i].valid = 0;
    for (int i = 0; i < 2; i++) if (BX.v[i]) BX.v[i]->key = 0;
    D3D11_BUFFER_DESC d = { 1u << 20, D3D11_USAGE_DYNAMIC, D3D11_BIND_INDEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
    if (FAILED(OD.CreateBuffer(g_dev, &d, NULL, &BX.ib))) { BX.ib = NULL; BX.bad = 1; }
    BX.ibAt = d.ByteWidth; BX.dev = g_dev;
}

// A question of our own that nobody waits for any more (asked at least 4 frames ago); a new one costs the driver 20-50 microseconds.
static u32 boxNextAsk(void) {
    if (BX.nextAsk >= BX.asks) BX.nextAsk = 0;
    if (BX.asks < BX_ASKS && (!BX.asks || BX.a[BX.nextAsk].frame + 4 > g_skFrame)) return BX.asks++;
    return BX.nextAsk++;
}
static void boxVb(Ctx *c, ID3D11Buffer *vb, u32 stride, u32 off) { hIASetVB(c, 0, 1, &vb, &stride, &off); }
static void boxPlain(Ctx *c, const BxTest *t) {  // exactly as the game wanted it
    RV(c)->Begin(RC(c), t->q); boxVb(c, t->vb, t->stride, t->off); hDrawIndexed(c, t->n, t->start, t->base); RV(c)->End(RC(c), t->q);
}
// Sends off what was held back.
static void boxRun(Ctx *c) {
    static int at[BX_MAX]; static short set[BX_MAX], grp[BX_MAX]; static uint8_t in[BX_MAX];
    int n = BX.n, hid = 0, ns = 0; BxSet *s = NULL; BxView *v = NULL;
    ID3D11Buffer *vbs[4]; int nv = 0, ok = n >= 4 && !BX.bad;
    ID3D11Buffer *ib = NULL; DXGI_FORMAT f = 0; UINT io = 0;
    if (ok && BX.dev != (void *)g_dev) { boxDevice(); ok = !BX.bad; }
    if (ok) {
        D3D11_PRIMITIVE_TOPOLOGY tp;
        ID3D11DeviceContext4_IAGetPrimitiveTopology(g_ctx4, &tp); ID3D11DeviceContext4_IAGetIndexBuffer(g_ctx4, &ib, &f, &io);
        ok = ib && f == DXGI_FORMAT_R16_UINT && !io && tp == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && boxPattern(ib);
    }
    if (ok) {                                    // the corner buffers
        for (int i = 0; ok && i < n; i++) { int k = nv - 1; while (k >= 0 && vbs[k] != BX.t[i].vb) k--; if (k < 0) { if (nv == 4) ok = 0; else vbs[nv++] = BX.t[i].vb; } }
        Note *k = noteRes((ID3D11Resource *)vbs[0]);
        if (k && k->size != BX.size && k->size >= 96 && k->size <= 1u << 20) { for (int i = 0; i < BX.nBuf; i++) free(BX.buf[i].data); memset(BX.buf, 0, sizeof BX.buf); BX.nBuf = 0; BX.size = k->size; }
    }
    if (ok && !(v = boxView())) ok = 0;
    if (!ok) {
        for (int i = 0; i < n; i++) boxPlain(c, &BX.t[i]);
        g_bxPlain += (u64)n;
        if (ib) ID3D11Buffer_Release(ib);
        return;
    }
    // Which boxes are these, and which of them were hidden?
    s = &v->s[v->at];
    if (!s->gen || s->frame != g_skFrame || s->n + n > BX_MAX) { v->at = (v->at + 1) % BX_SETS; s = &v->s[v->at]; s->n = s->answers = s->kept = s->last = 0; if (!++BX.gen) BX.gen = 1; s->gen = BX.gen; s->frame = g_skFrame; }
    int from = s->n;
    for (int i = 0; i < n; i++) {
        const BxTest *t = &BX.t[i]; const float *p = t->n == 36 ? boxCorners(t->vb, t->off) : NULL;
        set[i] = -1; in[i] = 0;               // in: 1 in a group, 2 not asked this time
        if (t->n == 36 && !p) g_bxPlain++;
        if (!p) continue;
        BxBox *b = &s->b[s->n];
        for (int x = 0; x < 3; x++) { b->lo[x] = p[x]; b->sz[x] = p[21 + x] - p[x]; }
        b->known = b->hidden = b->rest = 0; b->age = 0; b->px = 0; set[i] = (short)s->n++;
    }
    BxSet *old = NULL;
    for (int k = 1; k < BX_SETS && !old; k++) { BxSet *q = &v->s[(v->at + BX_SETS - k) % BX_SETS]; if (q->gen && q->n && q->answers * 2 >= q->n - q->kept) old = q; }   // the newest whose answers are there
    if (old) {
        s->last = boxMatch(old, s, from, s->last < old->n ? s->last : 0, at);
        for (int i = 0; i < n; i++) if (set[i] >= 0) {
            const BxBox *o = at[set[i]] >= 0 ? &old->b[at[set[i]]] : NULL;
            if (!o) { g_bxNew++; continue; }
            BxBox *b = &s->b[set[i]];
            if (!o->known) continue;
            b->age = o->age; b->hidden = o->hidden;  // the answer before, until there is a new one
            if (o->hidden) { if (g_bxWant > 1 && o->age >= g_bxWait) { in[i] = 1; hid++; } }
            else if (g_bxEvery > 1 && o->age >= g_bxWait) {
                b->rest = o->age == g_bxWait && !o->rest ? (uint8_t)(1 + i % g_bxEvery) : (uint8_t)(o->rest + 1);   // not all in the same frame
                if (b->rest >= g_bxEvery) { b->rest = 0; b->age++; continue; }
                Note *q = noteFind(BX.t[i].q);
                if (!q) { b->rest = 0; continue; }
                in[i] = 2; b->known = 1; b->px = o->px; s->kept++; q->bxAsk = BX_KEPT; q->bxVal = o->px; g_bxKept++;
            }
        }
    }
    int size = g_bxWant > 64 ? 64 : g_bxWant;
    // One by one, with the game's own questions and list of corners.
    for (int k = 0; k < nv; k++) {
        int first = 1;
        for (int i = 0; i < n; i++) {
            const BxTest *t = &BX.t[i];
            if (t->vb != vbs[k] || in[i] == 2 || (in[i] && hid >= 2)) continue;
            if (first) { boxVb(c, t->vb, BX_STRIDE, 0); first = 0; }
            RV(c)->Begin(RC(c), t->q); hDrawIndexed(c, t->n, 0, (INT)(t->off / BX_STRIDE)); RV(c)->End(RC(c), t->q);
            Note *q = noteFind(t->q);
            if (q) { q->bxAsk = 0; q->bxGen = set[i] >= 0 ? s->gen : 0; q->bxAt = (u32)(v == BX.v[1]) << 31 | (u32)v->at << 16 | (u32)(set[i] < 0 ? 0 : set[i]); }
            g_bxSingle++;
        }
    }
    // In groups, with our own.
    if (hid >= 2) {
        D3D11_MAPPED_SUBRESOURCE m; u32 bytes = (u32)hid * 72, first = 0; D3D11_MAP how = D3D11_MAP_WRITE_NO_OVERWRITE;
        if (BX.ibAt + bytes > 1u << 20) { BX.ibAt = 0; how = D3D11_MAP_WRITE_DISCARD; }
        for (int k = 0; k < nv; k++) for (int i = 0; i < n; i++) if (in[i] == 1 && BX.t[i].vb == vbs[k]) grp[ns++] = (short)i;   // buffer by buffer
        if (FAILED(ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)BX.ib, 0, how, 0, &m))) {
            BX.bad = 1;
            for (int i = 0; i < ns; i++) { boxPlain(c, &BX.t[grp[i]]); Note *q = noteFind(BX.t[grp[i]].q); if (q) q->bxAsk = q->bxGen = 0; }
        } else {
            uint16_t *x = (uint16_t *)((char *)m.pData + BX.ibAt);
            for (int i = 0; i < ns; i++, x += 36) {
                u32 base = BX.t[grp[i]].off / BX_STRIDE; __m128i b = _mm_set1_epi16((short)base);
                for (int j = 0; j < 32; j += 8) _mm_storeu_si128((__m128i *)(x + j), _mm_add_epi16(_mm_loadu_si128((const __m128i *)(BX.pat + j)), b));
                for (int j = 32; j < 36; j++) x[j] = (uint16_t)(BX.pat[j] + base);
            }
            ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)BX.ib, 0);
            first = BX.ibAt / 2; BX.ibAt += bytes;
            RV(c)->IASetIndexBuffer(RC(c), BX.ib, DXGI_FORMAT_R16_UINT, 0);
            ID3D11Buffer *cur = NULL;
            for (int i = 0; i < ns; ) {
                ID3D11Buffer *vb = BX.t[grp[i]].vb; int k = 1;
                while (k < size && i + k < ns && BX.t[grp[i + k]].vb == vb) k++;
                if (vb != cur) { boxVb(c, vb, BX_STRIDE, 0); cur = vb; }
                u32 a = boxNextAsk(); BX.a[a].frame = g_skFrame;
                if (!BX.a[a].q) { D3D11_QUERY_DESC qd = { D3D11_QUERY_OCCLUSION, 0 }; if (FAILED(OD.CreateQuery(g_dev, &qd, &BX.a[a].q))) BX.a[a].q = NULL; }
                ID3D11Asynchronous *q = (ID3D11Asynchronous *)BX.a[a].q;
                if (!++BX.askGen) BX.askGen = 1;
                BX.a[a].gen = BX.askGen; BX.a[a].n = k; BX.a[a].state = q ? 1 : 2; BX.a[a].val = 1;
                if (q) { RV(c)->Begin(RC(c), q); hDrawIndexed(c, 36 * (UINT)k, first + 36 * (UINT)i, 0); RV(c)->End(RC(c), q); }
                for (int j = 0; j < k; j++) {
                    int e = grp[i + j]; Note *w = noteFind(BX.t[e].q);  // always there: held back only with a note
                    if (w) { w->bxAsk = a + 1; w->bxAskGen = BX.askGen; w->bxGen = s->gen; w->bxAt = (u32)(v == BX.v[1]) << 31 | (u32)v->at << 16 | (u32)set[e]; }
                }
                g_bxDraws++; g_bxIn += (u64)k; i += k;
            }
            RV(c)->IASetIndexBuffer(RC(c), ib, f, io);
        }
    }
    ID3D11Buffer_Release(ib);
}
static void boxFlush(void) {
    Ctx *c = BX.c;
    if (!c) return;
    LONG64 t0 = tick();
    ((Wrap *)c)->vt = g_wrapVt; BX.c = NULL;     // from here on everything goes the normal way
    if (BX.n) { boxRun(c); g_bxRuns++; g_bxAll += (u64)BX.n; }
    BX.n = 0;
    if (BX.vb) boxVb(c, BX.vb, BX.stride, BX.off);   // as the game left it
    if (BX.open) { Note *k = noteFind(BX.open); if (k) k->bxAsk = k->bxGen = 0; RV(c)->Begin(RC(c), BX.open); if (BX.drawn) hDrawIndexed(c, BX.o.n, BX.o.start, BX.o.base); BX.open = NULL; }
    g_bxT += (u64)(tick() - t0);
}

// ---------- the four calls ----------
static int boxBegin(Ctx *c, ID3D11Asynchronous *a) {   // a question about visibility with a note. 1: held back
    if (BX.c) { if (BX.open || BX.n >= BX_MAX - 1) { boxFlush(); return 0; } }
    else {
        if (!g_bxOn || BX.bad || g_vs != g_bxVs || g_ps || g_gs || g_recording || g_look & 2 || ((Wrap *)c)->vt != g_wrapVt) return 0;
        BX.n = 0; BX.vb = NULL; BX.c = c;
        ((Wrap *)c)->vt = g_boxVt;
    }
    BX.open = a; BX.drawn = BX.vbSet = 0;
    return 1;
}
static void STDMETHODCALLTYPE bIASetVB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *st, const UINT *o) {
    if (!(BX.open && BX.drawn) && !s && n == 1 && b && *b && st && o) { BX.vb = *b; BX.stride = *st; BX.off = *o; return; }
    boxFlush(); hIASetVB(c, s, n, b, st, o);
}
static void STDMETHODCALLTYPE bDrawIndexed(Ctx *c, UINT n, UINT s, INT b) {
    if (BX.open && !BX.vb) {                     // set before the question: at the first box of a run
        UINT st = 0, of = 0;
        ID3D11DeviceContext4_IAGetVertexBuffers(g_ctx4, 0, 1, &BX.vb, &st, &of); BX.stride = st; BX.off = of;
        if (BX.vb) ID3D11Buffer_Release(BX.vb);  // being set keeps it alive
    }
    if (BX.open && !BX.drawn && BX.vb && BX.stride == BX_STRIDE && !(BX.off % BX_STRIDE) && n && !(n % 36) && n <= 36 * 64 && !s && !b && BX.off / BX_STRIDE + n / 36 * 8 <= 65535) { BX.drawn = 1; BX.o = (BxTest){ BX.open, BX.vb, BX.off, n, s, b, BX.stride }; return; }
    boxFlush(); hDrawIndexed(c, n, s, b);
}
static void STDMETHODCALLTYPE bEnd(Ctx *c, ID3D11Asynchronous *a) {
    if (a == BX.open && BX.drawn) { BX.t[BX.n++] = BX.o; BX.open = NULL; return; }
    boxFlush(); RV(c)->End(RC(c), a);
}
__attribute__((used)) void *boxAway(size_t slot) { if (BX.n) g_bxEnd[slot]++; boxFlush(); if (MG_WAITS) { g_mgEnd[slot]++; mgFlush(); } return g_wrapVt[slot]; }
extern char box_away[];
__asm__(
    ".text\n.balign 16\n.globl box_away\nbox_away:\n.set bxi, 0\n.rept 160\n  .byte 0xb8\n  .long bxi\n  .byte 0xe9\n  .long box_common - . - 4\n.set bxi, bxi + 1\n.endr\n"
    ".balign 16\n.seh_proc box_common\nbox_common:\n"
    "  pushq %rax\n  .seh_stackalloc 8\n  pushq %rcx\n  .seh_stackalloc 8\n  pushq %rdx\n  .seh_stackalloc 8\n  pushq %r8\n  .seh_stackalloc 8\n  pushq %r9\n  .seh_stackalloc 8\n  subq $96, %rsp\n  .seh_stackalloc 96\n  .seh_endprologue\n"
    "  movups %xmm0, 32(%rsp)\n  movups %xmm1, 48(%rsp)\n  movups %xmm2, 64(%rsp)\n  movups %xmm3, 80(%rsp)\n"
    "  movl %eax, %ecx\n  call boxAway\n  movq %rax, %r11\n"
    "  movups 32(%rsp), %xmm0\n  movups 48(%rsp), %xmm1\n  movups 64(%rsp), %xmm2\n  movups 80(%rsp), %xmm3\n"
    "  addq $96, %rsp\n  popq %r9\n  popq %r8\n  popq %rdx\n  popq %rcx\n  popq %rax\n  jmp *%r11\n.seh_endproc\n");
static void mgInstall(void);
static void boxSetup(void) {
    mgInstall();
    for (int i = 0; i < SLOTS; i++) g_boxVt[i] = box_away + 10 * i;
    g_boxVt[offsetof(ID3D11DeviceContextVtbl, Begin) / sizeof(void *)] = (void *)hBegin;      // goes on to boxBegin
    g_boxVt[offsetof(ID3D11DeviceContextVtbl, End) / sizeof(void *)] = (void *)bEnd;
    g_boxVt[offsetof(ID3D11DeviceContextVtbl, DrawIndexed) / sizeof(void *)] = (void *)bDrawIndexed;
    g_boxVt[offsetof(ID3D11DeviceContextVtbl, IASetVertexBuffers) / sizeof(void *)] = (void *)bIASetVB;
}
_Static_assert(SLOTS <= 160, "box_away has 160 entries");

// ---------- answers ----------
static void boxAnswer(Note *k, u64 px) {
    int hidden = !px;
    BxView *v = BX.v[k->bxAt >> 31]; BxSet *s = v ? &v->s[k->bxAt >> 16 & 3] : NULL; u32 i = k->bxAt & 0xffff;
    if (s && s->gen == k->bxGen && i < (u32)s->n && !s->b[i].known) { BxBox *b = &s->b[i]; b->known = 1; b->age = b->hidden == hidden ? (uint16_t)(b->age < 60000 ? b->age + 1 : b->age) : 1; b->hidden = (uint8_t)hidden; b->px = px > 0xffffffff ? 0xffffffff : (u32)px; s->answers++; }
    k->bxGen = 0;
}
// The game asks for an answer. 1: *h is what it gets.
static int boxAsk(Ctx *c, Note *k, void *p, UINT n, UINT f, HRESULT *h) {
    if (!k->bxAsk) return 0;
    if (k->bxAsk == BX_KEPT) { u64 v = k->bxVal; if (p && n) memcpy(p, &v, n < 8 ? n : 8); *h = S_OK; return 1; }
    int a = (int)k->bxAsk - 1; u64 val = 1;      // overwritten since (1024 groups later): visible
    if (BX.a[a].gen == k->bxAskGen) {
        if (BX.a[a].state == 1) {
            u64 r = 0;
            HRESULT q = RV(c)->GetData(RC(c), (ID3D11Asynchronous *)BX.a[a].q, &r, sizeof r, f);
            if (q != S_OK) { *h = q; return 1; }
            BX.a[a].state = 2; BX.a[a].val = r;
            if (r) { g_bxOpened++; g_bxExtra += (u64)BX.a[a].n - 1; }
        }
        val = BX.a[a].val;
        if (val && BX.a[a].n > 1) val = 1;
    }
    if (p && n) memcpy(p, &val, n < 8 ? n : 8);
    if (k->bxGen) boxAnswer(k, val);
    *h = S_OK;
    return 1;
}
