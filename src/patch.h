// Two shaders of the game are used in a changed form. The change is made in memory, in the compiled code the game itself hands over when it creates them (hCreatePixelShader):
//   sun:     two instructions at the end drop pixels that get no light, so that a query can count the lit ones (idle.h)
//   outline: a way out for pixels with nothing marked nearby; most of the shader is skipped then (shader_quick_outline, rest.h)
// Both are found by their hash; nothing of their code is kept here. If anything isn't as expected, nothing is changed and the game's shader is used as it is. Included by main.c.
#define PT_SUN 0x0b6576c005b77f03ull
#define PT_OUTLINE 0x8c76b8d80724027bull

// ---------- container ----------
// Checksum of compiled shaders: MD5 with a padding of its own, over everything after it.
static void ptBlock(u32 st[4], const uint8_t *p) {
    static const uint8_t rot[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
    static u32 K[64];
    u32 M[16], a = st[0], b = st[1], c = st[2], d = st[3];
    if (!K[63]) for (int i = 0; i < 64; i++) K[i] = (u32)(long long)(fabs(sin(i + 1)) * 4294967296.0);
    memcpy(M, p, 64);
    for (int i = 0; i < 64; i++) {
        u32 f; int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
        else { f = c ^ (b | ~d); g = 7 * i % 16; }
        int r = rot[i / 16 * 4 + i % 4];
        f += a + K[i] + M[g]; a = d; d = c; c = b; b += f << r | f >> (32 - r);
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
}
static void ptSum(const uint8_t *p, u32 n, u32 st[4]) {
    uint8_t t[128] = { 0 };
    u32 full = n & ~63u, left = n - full, bits = n * 8, last = n * 2 | 1;
    st[0] = 0x67452301; st[1] = 0xefcdab89; st[2] = 0x98badcfe; st[3] = 0x10325476;
    for (u32 i = 0; i < full; i += 64) ptBlock(st, p + i);
    if (left >= 56) {
        memcpy(t, p + full, left); t[left] = 0x80;
        memcpy(t + 64, &bits, 4); memcpy(t + 124, &last, 4);
        ptBlock(st, t); ptBlock(st, t + 64);
    } else {
        memcpy(t, &bits, 4); memcpy(t + 4, p + full, left); t[4 + left] = 0x80;
        memcpy(t + 60, &last, 4);
        ptBlock(st, t);
    }
}
// A copy with changed instructions, NULL: not possible. edit gets the instructions and writes the new ones (at most 256 numbers more), 0: not as expected.
static uint8_t *ptMake(const uint8_t *code, size_t len, u32 (*edit)(const u32 *in, u32 n, u32 *out), u32 *size) {
    u32 total, parts, at, sum[4], done = 0;
    if (len < 36 || len > 1 << 20 || memcmp(code, "DXBC", 4)) return NULL;
    memcpy(&total, code + 24, 4); memcpy(&parts, code + 28, 4);
    if (total != len || !parts || parts > 16 || 32 + 4 * parts > len) return NULL;
    ptSum(code + 20, (u32)len - 20, sum);
    if (memcmp(sum, code + 4, 16)) return NULL;
    uint8_t *o = calloc(1, len + 1100);
    if (!o) return NULL;
    memcpy(o, code, 32);
    at = 32 + 4 * parts;
    for (u32 i = 0; i < parts; i++) {
        u32 from, n, to;
        memcpy(&from, code + 32 + 4 * i, 4);
        if (from & 3 || from > len - 8) goto bad;
        memcpy(&n, code + from + 4, 4);
        if (n & 3 || n > len - 8 - from) goto bad;
        if (at + 8 + n > len + (done ? 1024 : 0)) goto bad;     // parts on top of each other
        to = n;
        if (!memcmp(code + from, "SHEX", 4) || !memcmp(code + from, "SHDR", 4)) {
            const u32 *in = (const u32 *)(code + from + 8); u32 *out = (u32 *)(o + at + 8);
            if (done || n < 12 || in[1] != n / 4 || !(to = 4 * edit(in, n / 4, out))) goto bad;
            out[1] = to / 4; done = 1;
        } else memcpy(o + at + 8, code + from + 8, n);
        memcpy(o + 32 + 4 * i, &at, 4); memcpy(o + at, code + from, 4); memcpy(o + at + 4, &to, 4);
        at += 8 + to;
    }
    if (!done) goto bad;
    memcpy(o + 24, &at, 4);
    ptSum(o + 20, at - 20, sum); memcpy(o + 4, sum, 16);
    *size = at;
    return o;
bad:
    free(o);
    return NULL;
}

// ---------- the changes ----------
#define OP(code, length) ((code) | (u32)(length) << 24)
#define ONE 0x3f800000u
static u32 ptSun(const u32 *in, u32 n, u32 *out) {
    static const u32 add[] = { OP(16, 10), 0x00100012, 1, 0x00100246, 0, 0x00004002, ONE, ONE, ONE, 0,      // dp3 r1.x, r0.xyzx, l(1, 1, 1, 0)
                               OP(13, 3), 0x0010000a, 1 };                                                  // discard_z r1.x
    if ((in[n - 1] & 0x7ff) != 62) return 0;     // ret
    memcpy(out, in, 4 * (n - 1)); memcpy(out + n - 1, add, sizeof add);
    out[n - 1 + sizeof add / 4] = in[n - 1];
    return n + sizeof add / 4;
}
// The numbers are those of the instructions, counted from 0 without declarations; the hash says that it is the shader they were read from.
static u32 ptOutline(const u32 *in, u32 n, u32 *out) {
    enum { MARKS = 97, LAST = 322 };             // after MARKS the marks here and nearby are known, in r0.z
    static const u32 test[] = { OP(1, 7), 0x00100082, 1, 0x0010002a, 0, 0x00004001, 255,                    // and r1.w, r0.z, l(255)
                                OP(31, 3), 0x0010003a, 1 };                                                 // if_z r1.w     none: all weights of the outline are 0, what is left is the picture
    static const u32 move[] = { OP(54, 5), 0x00100072, 0, 0x00100796, 0 };                                  //   mov r0.xyz, r0.yzwy
    static const struct { int from, to; } own[2] = { { 273, 274 }, { 318, LAST } };                         //   its own last steps, without those that add the outline
    u32 at[LAST + 2], o = 2, samples = 0; int k = 0;
    for (u32 i = 2, l; i < n; i += l) {          // where the instructions stand
        u32 op = in[i] & 0x7ff;
        l = op == 53 ? i + 1 < n ? in[i + 1] : 0 : in[i] >> 24 & 127;
        if (!l || l > n - i) return 0;
        if (op == 53 || (op >= 88 && op <= 106)) { if (k) return 0; continue; }
        if (k > LAST) return 0;
        at[k++] = i;
    }
    if (k != LAST + 1) return 0;
    at[k] = n;
    memcpy(out, in, 4 * at[MARKS + 1]); o = at[MARKS + 1];
    memcpy(out + o, test, sizeof test); o += sizeof test / 4;
    for (int j = 0; j < 2; j++) {
        u32 l = at[own[j].to + 1] - at[own[j].from];
        if (l > 64) return 0;
        memcpy(out + o, in + at[own[j].from], 4 * l); o += l;
        if (!j) { memcpy(out + o, move, sizeof move); o += sizeof move / 4; }
    }
    out[o++] = OP(21, 1);                        // endif
    for (int j = MARKS + 1; j <= LAST; j++) {
        u32 i = at[j], l = at[j + 1] - i, t = in[i];
        memcpy(out + o, in + i, 4 * l);
        if ((t & 0x7ff) == 69) {                 // sample -> sample_l with level 0: after the way out the neighbouring pixels may be missing that a level is chosen by
            if (++samples > 8) return 0;
            out[o] = (t & ~(0x7ffu | 127u << 24)) | OP(72, l + 2);
            out[o + l] = 0x00004001; out[o + l + 1] = 0; o += 2;
        }
        o += l;
    }
    return samples == 8 ? o : 0;
}

// ---------- keeping them ----------
static struct { u64 hash; const char *name; u32 (*edit)(const u32 *, u32, u32 *); volatile LONG state; uint8_t *code; u32 size; void *dev; ID3D11PixelShader *ps; } g_pt[] = {
    { .hash = PT_SUN, .name = "Sun", .edit = ptSun }, { .hash = PT_OUTLINE, .name = "Outline", .edit = ptOutline } };       // state: 0 not seen, 1 being made, 2 there, 3 not possible
static void ptSee(u64 h, const void *code, size_t len) {     // the game creates a pixel shader; any thread
    for (int i = 0; i < 2; i++) if (g_pt[i].hash == h && !InterlockedCompareExchange(&g_pt[i].state, 1, 0)) {
        g_pt[i].code = ptMake(code, len, g_pt[i].edit, &g_pt[i].size);
        MemoryBarrier();
        g_pt[i].state = g_pt[i].code ? 2 : 3;
        logf_("%s shader: %s", g_pt[i].name, g_pt[i].code ? "changed in memory" : "not as expected, stays as it is");
    }
}
static int ptHas(u64 h) { for (int i = 0; i < 2; i++) if (g_pt[i].hash == h) return 1; return 0; }
static ID3D11PixelShader *ptShader(u64 h) {      // the changed one, NULL: there is none. Drawing thread
    for (int i = 0; i < 2; i++) if (g_pt[i].hash == h && g_pt[i].state == 2) {
        if (g_pt[i].dev != (void *)g_dev) {
            g_pt[i].dev = g_dev;
            HRESULT r = OD.CreatePixelShader(g_dev, g_pt[i].code, g_pt[i].size, NULL, &g_pt[i].ps);
            if (FAILED(r)) g_pt[i].ps = NULL;
            logf_("%s shader, changed: %s", g_pt[i].name, g_pt[i].ps ? "ready" : "refused, the game's own is used");
        }
        return g_pt[i].ps;
    }
    return NULL;
}
