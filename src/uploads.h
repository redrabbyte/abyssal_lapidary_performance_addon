// Fast uploads (data_quick_upload=1): this driver needs about 1.9 ms on the chip per MB sent into a shader buffer with UpdateSubresource. Writing the data
// to a shared buffer and copying it over from there takes 0.14 ms. Point and index buffers are fine as they are. Included by main.c.
#define FU_RING (8u << 20)
static u64 g_fuCount, g_fuBytes;
static struct { void *dev; ID3D11Buffer *ring; u32 pos; } FU;
// Straight to memory, past the caches: 16-byte steps every x86-64 processor has. About a quarter quicker than memcpy here (64 KB: 7.0 -> 5.3 us, not in the cache: 10.8 -> 8.0).
static void upCopy(char *d, const char *s, size_t n) {
    size_t i = 0;
    if ((size_t)d & 15) { memcpy(d, s, n); return; }
    for (; i + 64 <= n; i += 64) {
        _mm_prefetch(s + i + 512, _MM_HINT_T0);
        __m128i a = _mm_loadu_si128((const __m128i *)(s + i)), b = _mm_loadu_si128((const __m128i *)(s + i + 16)), c = _mm_loadu_si128((const __m128i *)(s + i + 32)), e = _mm_loadu_si128((const __m128i *)(s + i + 48));
        _mm_stream_si128((__m128i *)(d + i), a); _mm_stream_si128((__m128i *)(d + i + 16), b); _mm_stream_si128((__m128i *)(d + i + 32), c); _mm_stream_si128((__m128i *)(d + i + 48), e);
    }
    memcpy(d + i, s + i, n - i);
    _mm_sfence();                                // all of it is there before the chip is told
}
static int upFast(ID3D11Resource *r, const D3D11_BOX *b, const void *p) {
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_BUFFER_DESC d;
    if (!r || !p || !g_dev) return 0;
    ID3D11Resource_GetType(r, &dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return 0;
    ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &d);
    u32 from = b ? b->left : 0, to = b ? b->right : d.ByteWidth, n = to - from;
    if (!(d.BindFlags & (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS)) || (d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) || d.Usage != D3D11_USAGE_DEFAULT ||
        to > d.ByteWidth || from >= to || n < 1024 || n > FU_RING / 2) return 0;
    if (FU.dev != (void *)g_dev) {  // also after a new device: the old buffer went with the old one
        D3D11_BUFFER_DESC rd = { FU_RING, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
        FU.dev = g_dev;
        FU.pos = FU_RING;
        FU.ring = NULL;
        HRESULT h = ID3D11Device3_CreateBuffer(g_dev, &rd, NULL, &FU.ring);
        if (FAILED(h)) FU.ring = NULL;
        logf_("Fast uploads: %s (%08lx)", FU.ring ? "ready" : "not available", h);
    }
    if (!FU.ring) return 0;
    D3D11_MAP how = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (FU.pos + n > FU_RING) { FU.pos = 0; how = D3D11_MAP_WRITE_DISCARD; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext4_Map(g_ctx4, (ID3D11Resource *)FU.ring, 0, how, 0, &m))) return 0;
    upCopy((char *)m.pData + FU.pos, p, n);
    ID3D11DeviceContext4_Unmap(g_ctx4, (ID3D11Resource *)FU.ring, 0);
    D3D11_BOX x = { FU.pos, 0, 0, FU.pos + n, 1, 1 };
    ID3D11DeviceContext4_CopySubresourceRegion(g_ctx4, r, 0, from, 0, 0, (ID3D11Resource *)FU.ring, 0, &x);
    FU.pos = (FU.pos + n + 255) & ~255u;
    g_fuCount++; g_fuBytes += n;
    return 1;
}
