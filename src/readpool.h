// cpu_reuse_particle_buffers=1: twice per frame the game makes a new buffer that only shaders read ("NiagaraTaskInfosBuffer", for its particles), fills it once and throws it away. The driver gets
// memory from Windows for each: about 0.4 ms per frame on the drawing thread. Here such a buffer is handed out again when the game has let go of it (no reference left, not set for
// any shader, three frames ago, and the chip has passed the next marker). Sizes are rounded up, because they change with the number of particles; the game only sees its own.
// Only buffers without first contents: the game writes them itself, with Map. Included by pool.h.
// The game marks them as points too (bind 9), like its lists of bones; those are kept for long, so they drop out again. skin.h goes by the size the game asked for (Note.asked).
#define RB_MAX 256
typedef struct { ID3D11Buffer *b; u32 bind, size, idle, rest; u64 fence; int free; } RbEnt;    // rest: sweeps since the game let go of it
static struct { SRWLOCK lock; void *dev; u32 n; RbEnt e[RB_MAX]; } RB = { .lock = SRWLOCK_INIT };
static u64 g_rbNew, g_rbAgain;
static u32 rbSize(u32 n) { u32 q = n <= 65536 ? 4096 : 65536; return (n + q - 1) / q * q; }
static int rbCreate(ID3D11Device *d, const D3D11_BUFFER_DESC *bd, const D3D11_SUBRESOURCE_DATA *init, ID3D11Buffer **out) {   // 1: *out is set
    if (!g_rbOn || !bd || !out || init || !g_dev || (void *)d != (void *)g_dev || bd->Usage != D3D11_USAGE_DYNAMIC || (bd->BindFlags & ~(UINT)D3D11_BIND_VERTEX_BUFFER) != D3D11_BIND_SHADER_RESOURCE ||
        bd->CPUAccessFlags != D3D11_CPU_ACCESS_WRITE || bd->MiscFlags || !bd->ByteWidth || bd->ByteWidth > 4u << 20) return 0;
    u32 size = rbSize(bd->ByteWidth);
    AcquireSRWLockExclusive(&RB.lock);
    if (RB.dev != (void *)g_dev) { for (u32 i = 0; i < RB.n; i++) ID3D11Buffer_Release(RB.e[i].b); RB.n = 0; RB.dev = g_dev; }
    int at = -1;
    for (u32 i = 0; i < RB.n; i++) {
        RbEnt *e = &RB.e[i];
        if (e->free && e->bind == bd->BindFlags && e->rest >= 3 && e->fence <= g_pbDone && e->size >= size && e->size <= 2 * size + 65536 && (at < 0 || e->size < RB.e[at].size)) at = (int)i;
    }
    if (at >= 0) { RbEnt *e = &RB.e[at]; ID3D11Buffer_AddRef(e->b); e->free = 0; e->idle = 0; *out = e->b; g_rbAgain++; }
    ReleaseSRWLockExclusive(&RB.lock);
    if (at >= 0) { Note *k = noteRes((ID3D11Resource *)*out); if (k) k->asked = bd->ByteWidth; return 1; }
    D3D11_BUFFER_DESC q = *bd;
    q.ByteWidth = size;
    if (g_skinWant && size <= PB_BIG) { q.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS; q.StructureByteStride = 0; }   // see hCreateBuffer
    if (FAILED(OD.CreateBuffer((ID3D11Device3 *)d, &q, NULL, out))) return 0;
    { Note *k = noteRes((ID3D11Resource *)*out); if (k) k->asked = bd->ByteWidth; }
    AcquireSRWLockExclusive(&RB.lock);
    if (RB.dev == (void *)d && RB.n < RB_MAX) { ID3D11Buffer_AddRef(*out); RB.e[RB.n++] = (RbEnt){ .b = *out, .bind = bd->BindFlags, .size = size }; }
    g_rbNew++;
    ReleaseSRWLockExclusive(&RB.lock);
    return 1;
}
static void rbSweep(void) {                      // on the drawing thread, with poolSweep
    if (RB.dev != (void *)g_dev || !RB.n) return;
    ID3D11Buffer *old[RB_MAX]; int n = 0, ask = 0;
    void *set[128]; int ns = 0;
    AcquireSRWLockExclusive(&RB.lock);
    for (u32 i = 0; i < RB.n; i++) { RbEnt *e = &RB.e[i]; if (!e->free) { ID3D11Buffer_AddRef(e->b); if (ID3D11Buffer_Release(e->b) == 1) { e->rest++; ask |= e->rest == 3; } else e->rest = 0; } }
    ReleaseSRWLockExclusive(&RB.lock);
    if (ask) {                                   // a buffer the game has let go of can still be set and read by draws to come
        ID3D11ShaderResourceView *v[96] = { 0 };
        ID3D11DeviceContext4_CSGetShaderResources(g_ctx4, 0, 32, v); ID3D11DeviceContext4_VSGetShaderResources(g_ctx4, 0, 32, v + 32); ID3D11DeviceContext4_PSGetShaderResources(g_ctx4, 0, 32, v + 64);
        for (int i = 0; i < 96; i++) if (v[i]) { ID3D11Resource *r = NULL; ID3D11ShaderResourceView_GetResource(v[i], &r); if (r) { set[ns++] = r; ID3D11Resource_Release(r); } ID3D11ShaderResourceView_Release(v[i]); }  // only compared from here on
        ID3D11Buffer *vb[32] = { 0 }; UINT st[32], of[32];
        ID3D11DeviceContext4_IAGetVertexBuffers(g_ctx4, 0, 32, vb, st, of);
        for (int i = 0; i < 32; i++) if (vb[i]) { set[ns++] = vb[i]; ID3D11Buffer_Release(vb[i]); }
    }
    AcquireSRWLockExclusive(&RB.lock);
    for (u32 i = RB.n; i-- > 0; ) {
        RbEnt *e = &RB.e[i];
        if (!e->free && e->rest >= 3) {
            int held = !ask;                     // only asked for when one gets that far
            for (int k = 0; k < ns; k++) held |= set[k] == (void *)e->b;
            if (held) e->rest = 0; else { e->free = 1; e->idle = 0; e->fence = g_fence && g_monitor ? (u64)g_marker + 1 : 0; }
        }
        if (++e->idle > 300) { old[n++] = e->b; *e = RB.e[--RB.n]; }     // kept by the game for good, or not needed for long
    }
    ReleaseSRWLockExclusive(&RB.lock);
    for (int i = 0; i < n; i++) ID3D11Buffer_Release(old[i]);
}
