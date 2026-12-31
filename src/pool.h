// Buffer pool (cpu_reuse_settings_buffers=1). For the settings of its draws the game creates small dynamic buffers, uses them for one frame and throws them away, on
// several threads. The driver gets and returns memory from Windows for each. Here a buffer the game has let go of is handed out again once the
// graphics chip is done with it. The pool keeps one reference to each buffer; when that is the only one left, the game is finished with it.
// Only the drawing thread may write to buffers, so new contents wait in a copy until the next draw (poolApply, called from pre()).
// The same is done for queries, which the game also creates anew.
#define PB_MAX 16384
#define PB_KEPT (g_pbLive > PB_MAX / 2 ? 60 : 300)   // sweeps (at most about 10 s) the game may hold a buffer before the pool lets go of it
#define PB_OUT 512    // most entries to give up in one sweep
#define PB_BIG 65536
typedef struct { ID3D11Buffer *b; ID3D11Query *q; char *data; u32 size, next, idle, wait; u64 fence; uint8_t free, pending, used, place; } PbEnt;     // place: taken while writing in place was on, so the chip is done with it
static volatile LONG g_pbPending;                // the first entry with contents to write; the others hang on it (PbEnt.wait)
static u64 g_pbNew, g_pbAgain, g_pbQNew, g_pbQAgain, g_pbOther;
static u32 g_pbLive;                             // entries filled as of the last sweep
static volatile u64 g_pbDone;                    // last marker the chip has passed, as of the start of this frame
static struct {
    SRWLOCK lock;
    void *dev;
    int canPlace, inPlace;                       // writing without renaming is allowed for these buffers
    u32 n, spare;                                // entries ever used, a list of empty ones
    u32 head[PB_BIG / 16 + 1], tail[PB_BIG / 16 + 1];  // free buffers by size, oldest first; 0 = none
    u32 qhead[16], qtail[16];
    PbEnt e[PB_MAX];                             // entry 0 stays unused
    u32 act[PB_MAX], nAct;                       // entries in use, so that the sweep needn't look at every place (thousands after loading)
} PB = { .lock = SRWLOCK_INIT };

static void poolForget(void) {  // a new device
    for (u32 i = 1; i <= PB.n; i++) { if (PB.e[i].b) ID3D11Buffer_Release(PB.e[i].b); if (PB.e[i].q) ID3D11Query_Release(PB.e[i].q); }   // data stays: another thread may just be filling it
    memset(PB.e, 0, sizeof *PB.e * (PB.n + 1));
    memset(PB.head, 0, sizeof PB.head); memset(PB.tail, 0, sizeof PB.tail); memset(PB.qhead, 0, sizeof PB.qhead); memset(PB.qtail, 0, sizeof PB.qtail);
    PB.n = PB.spare = PB.nAct = 0; InterlockedExchange(&g_pbPending, 0);
    PB.dev = g_dev;
    D3D11_FEATURE_DATA_D3D11_OPTIONS o = { 0 };
    ID3D11Device3_CheckFeatureSupport(g_dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o);
    PB.canPlace = o.MapNoOverwriteOnDynamicConstantBuffer != 0;
    PB.inPlace = g_pbInPlace && g_monitor && g_fence && PB.canPlace;
    logf_("Buffer pool: on, %s", PB.inPlace ? "writing in place" : "with renaming");
}
static void poolPlace(void) {                    // the settings have changed
    AcquireSRWLockExclusive(&PB.lock);
    if (PB.dev) PB.inPlace = g_pbInPlace && g_monitor && g_fence && PB.canPlace;
    ReleaseSRWLockExclusive(&PB.lock);
}
static u32 poolSlot(void) {
    u32 i = PB.spare;
    if (i) { PB.spare = PB.e[i].next; PB.e[i].next = 0; } else i = PB.n + 1 < PB_MAX ? ++PB.n : 0;
    if (i) PB.act[PB.nAct++] = i;
    return i;
}
static u32 poolTake(u32 *head, u32 *tail) {      // the oldest free one, if the chip is done with it
    u32 i = *head;
    if (!i || (PB.inPlace && PB.e[i].fence > g_pbDone)) return 0;
    *head = PB.e[i].next;
    if (!*head) *tail = 0;
    PB.e[i].next = 0; PB.e[i].free = 0; PB.e[i].idle = 0;
    return i;
}
#include "readpool.h"
static HRESULT STDMETHODCALLTYPE hCreateBuffer(ID3D11Device *d, const D3D11_BUFFER_DESC *bd, const D3D11_SUBRESOURCE_DATA *init, ID3D11Buffer **out) {
    if (g_rbOn && rbCreate(d, bd, init, out)) return S_OK;
    if (g_skinWant && bd && (bd->BindFlags == D3D11_BIND_SHADER_RESOURCE || (bd->BindFlags == (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_VERTEX_BUFFER) && bd->Usage == D3D11_USAGE_DYNAMIC)) && !bd->MiscFlags && !(bd->ByteWidth & 15) && bd->ByteWidth <= PB_BIG && (bd->Usage == D3D11_USAGE_DYNAMIC || bd->Usage == D3D11_USAGE_DEFAULT)) {
        D3D11_BUFFER_DESC raw = *bd;             // may be a list of bones; allowed to be read as raw memory too (skin.h)
        raw.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS; raw.StructureByteStride = 0;
        if (SUCCEEDED(OD.CreateBuffer((ID3D11Device3 *)d, &raw, init, out))) { InterlockedIncrement64((volatile LONG64 *)&g_pbOther); return S_OK; }
    }
    int mine_ = g_pbOn && out && bd && g_dev && (void *)d == (void *)g_dev && g_ctx4 && bd->Usage == D3D11_USAGE_DYNAMIC && bd->BindFlags == D3D11_BIND_CONSTANT_BUFFER &&
                bd->CPUAccessFlags == D3D11_CPU_ACCESS_WRITE && !bd->MiscFlags && bd->ByteWidth && bd->ByteWidth <= PB_BIG && !(bd->ByteWidth & 15) && (!init || init->pSysMem);
    if (!mine_) { InterlockedIncrement64((volatile LONG64 *)&g_pbOther); HRESULT h = OD.CreateBuffer((ID3D11Device3 *)d, bd, init, out); if (g_noteCb && SUCCEEDED(h) && out && *out && bd->BindFlags == D3D11_BIND_CONSTANT_BUFFER) { noteBuffer(*out, init ? init->pSysMem : NULL); } return h; }
    u32 k = bd->ByteWidth / 16;
    AcquireSRWLockExclusive(&PB.lock);
    if (PB.dev != (void *)g_dev) poolForget();
    u32 i = poolTake(&PB.head[k], &PB.tail[k]);
    if (i) {
        PbEnt *e = &PB.e[i];
        ID3D11Buffer_AddRef(e->b);               // the game's reference
        *out = e->b;
        e->place = (uint8_t)PB.inPlace;
        if (init) e->pending = 1;
        g_pbAgain++;
        ID3D11Buffer *b = e->b; char *data = e->data; u32 size = e->size;
        ReleaseSRWLockExclusive(&PB.lock);       // from here on it is ours alone until the game gets it, so the drawing thread needn't wait for the rest
        noteBuffer(b, init ? init->pSysMem : NULL);
        if (init) {
            memcpy(data, init->pSysMem, size);
            LONG head;                           // at most once per entry: a waiting one is never free
            do { head = g_pbPending; e->wait = (u32)head; } while (InterlockedCompareExchange(&g_pbPending, (LONG)i, head) != head);
        }
        return S_OK;
    }
    ReleaseSRWLockExclusive(&PB.lock);
    HRESULT r = OD.CreateBuffer((ID3D11Device3 *)d, bd, init, out);
    if (FAILED(r) || !*out) return r;
    noteBuffer(*out, init ? init->pSysMem : NULL);
    char *copy = malloc(bd->ByteWidth);
    if (!copy) return r;
    AcquireSRWLockExclusive(&PB.lock);
    if (PB.dev == (void *)d && (i = poolSlot())) {
        ID3D11Buffer_AddRef(*out);               // the pool's reference
        PB.e[i] = (PbEnt){ .b = *out, .data = copy, .size = bd->ByteWidth };
        copy = NULL;
    }
    g_pbNew++;
    ReleaseSRWLockExclusive(&PB.lock);
    free(copy);
    return r;
}
static HRESULT STDMETHODCALLTYPE hCreateQuery(ID3D11Device *d, const D3D11_QUERY_DESC *qd, ID3D11Query **out) {
    if (!(g_pbOn && out && qd && g_dev && (void *)d == (void *)g_dev && g_ctx4 && !qd->MiscFlags && (qd->Query == D3D11_QUERY_OCCLUSION || qd->Query == D3D11_QUERY_EVENT || qd->Query == D3D11_QUERY_TIMESTAMP)))
        return OD.CreateQuery((ID3D11Device3 *)d, qd, out);
    AcquireSRWLockExclusive(&PB.lock);
    if (PB.dev != (void *)g_dev) poolForget();
    u32 i = poolTake(&PB.qhead[qd->Query], &PB.qtail[qd->Query]);
    if (i) { ID3D11Query_AddRef(PB.e[i].q); *out = PB.e[i].q; g_pbQAgain++; }
    ReleaseSRWLockExclusive(&PB.lock);
    if (i) return S_OK;
    HRESULT r = OD.CreateQuery((ID3D11Device3 *)d, qd, out);
    if (FAILED(r) || !*out) return r;
    AcquireSRWLockExclusive(&PB.lock);
    if (PB.dev == (void *)d && (i = poolSlot())) { ID3D11Query_AddRef(*out); PB.e[i] = (PbEnt){ .q = *out, .size = qd->Query }; }
    g_pbQNew++;
    ReleaseSRWLockExclusive(&PB.lock);
    return r;
}
// Writes the waiting contents. Only on the drawing thread, before anything could read them.
static __attribute__((noinline)) void poolApply(void) {
    if (PB.dev != (void *)g_dev) return;
    u32 i = (u32)InterlockedExchange(&g_pbPending, 0), next;
    // These entries belong to the game now; they only become free again in poolSweep, on this thread.
    for (; i; i = next) {
        PbEnt *e = &PB.e[i];
        next = e->wait;
        if (!e->b) continue;                     // from before a new device
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)e->b, 0, e->place ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, e->data, e->size);
            ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)e->b, 0);
        } else { static int told; if (told++ < 5) logf_("Buffer pool: could not write a buffer"); }
        e->pending = 0;
    }
}
// Every time the game has drawn to its window (also in menus), on the drawing thread: finds buffers the game has let go of.
static void poolSweep(void) {
    static double last;
    double t = now();
    if (t - last < 0.004) return;
    last = t;
    if (g_fence) g_pbDone = ID3D11Fence_GetCompletedValue(g_fence);
    if (g_rbWant) rbSweep();
    if (!PB.dev || PB.dev != (void *)g_dev) return;
    if (g_pbPending) poolApply();
    // A buffer that is still bound can be read by draws to come, even when the game has let go of it. It counts as in use until it is replaced.
    ID3D11Buffer *bound[84] = { 0 };
    int nb = 0;
    ID3D11DeviceContext4_VSGetConstantBuffers(g_ctx4, 0, 14, bound);
    ID3D11DeviceContext4_PSGetConstantBuffers(g_ctx4, 0, 14, bound + 14);
    ID3D11DeviceContext4_CSGetConstantBuffers(g_ctx4, 0, 14, bound + 28);
    ID3D11DeviceContext4_GSGetConstantBuffers(g_ctx4, 0, 14, bound + 42);
    ID3D11DeviceContext4_HSGetConstantBuffers(g_ctx4, 0, 14, bound + 56);
    ID3D11DeviceContext4_DSGetConstantBuffers(g_ctx4, 0, 14, bound + 70);
    for (int i = 0; i < 84; i++) if (bound[i]) { ID3D11Buffer_Release(bound[i]); bound[nb++] = bound[i]; }  // only compared from here on
    ID3D11Buffer *old[PB_OUT];
    ID3D11Query *oldQ[PB_OUT];
    int n = 0, nq = 0;
    u32 live = 0, kept = PB_KEPT;
    AcquireSRWLockExclusive(&PB.lock);
    for (u32 k_ = PB.nAct; k_-- > 0; ) {
        u32 i = PB.act[k_];
        PbEnt *e = &PB.e[i];
        live++;
        if (e->pending) continue;
        if (e->free) {
            // Not needed for a long time: give it back. Only the oldest of a list can go, which is where the unused ones are.
            u32 *h = e->b ? &PB.head[e->size / 16] : &PB.qhead[e->size], *t = e->b ? &PB.tail[e->size / 16] : &PB.qtail[e->size];
            if (++e->idle > 600 && *h == i && n < 64 && nq < 64) {
                *h = e->next;
                if (!*h) *t = 0;
                if (e->b) old[n++] = e->b; else oldQ[nq++] = e->q;
                free(e->data);
                *e = (PbEnt){ .next = PB.spare };
                PB.spare = i; PB.act[k_] = PB.act[--PB.nAct];
            }
            continue;
        }
        IUnknown *u = e->b ? (IUnknown *)e->b : (IUnknown *)e->q;
        IUnknown_AddRef(u);
        if (IUnknown_Release(u) != 1) {          // the game still has it
            // Kept for good (materials, loaded with the level): not worth a place, and enough of them would fill the pool. From here on it is an ordinary buffer.
            if (++e->idle > kept && n < PB_OUT && nq < PB_OUT) {
                if (e->b) old[n++] = e->b; else oldQ[nq++] = e->q;
                free(e->data);
                *e = (PbEnt){ .next = PB.spare };
                PB.spare = i; PB.act[k_] = PB.act[--PB.nAct];
            }
            continue;
        }
        int held = 0;
        for (int k = 0; k < nb; k++) held |= bound[k] == e->b;
        if (held && e->b) continue;
        e->free = 1; e->idle = 0; e->next = 0;
        e->fence = (u64)g_marker + 1;            // everything that used it was sent before the next marker
        u32 *h = e->b ? &PB.head[e->size / 16] : &PB.qhead[e->size], *t = e->b ? &PB.tail[e->size / 16] : &PB.qtail[e->size];
        if (*t) PB.e[*t].next = i; else *h = i;
        *t = i;
    }
    g_pbLive = live;
    ReleaseSRWLockExclusive(&PB.lock);
    for (int i = 0; i < n; i++) ID3D11Buffer_Release(old[i]);
    for (int i = 0; i < nq; i++) ID3D11Query_Release(oldQ[i]);
}
