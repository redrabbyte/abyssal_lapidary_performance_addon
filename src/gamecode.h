// Reads a compiled shader of the game and writes chosen instructions of it as HLSL, so that our own shaders (folder recipes) can use them without containing them:
//   #include "game/declarations"     its constants, textures and samplers. NO_t0, NO_cb1 ... defined before: leaves that one out
//   #include "game/registers"        its registers r0, r1 ...; D_n: what instruction n writes to; K_n_m: the row of constants that operand m of instruction n reads
//   #include "game/outputs"          its outputs, as parameters of main. NO_CLIP: without the distance to the cutting plane
//   #include "game/12-40,57,60-"     these instructions, counted from 0 without the declarations
//   #include "game/shift 296"        from here on E_n is D_(n + 296), and "+12-40" stands for 308-336: for code that the game has several times, with other registers
//   #include "game/keep", "restore"  remembers all registers, brings them back; both in the same block
// Every register holds plain bits (uint4). Reads of textures and lists go through macros (t7_sl: sample with level, t7_s: sample, t7_ld: load, t7_lds: load from a structured list) that can be
// defined differently before "registers". PR stands before every value that has to be exact in the game's shader: precise, unless defined differently.
// gcShape: a number for the structure of a shader. Equal: the same instructions, only registers and rows of constants may be others, so the numbers above still fit. Included by recipes.h.
typedef struct { char *p; size_t n, cap; } GcText;
typedef struct { uint8_t type, comps, sel, mask, sw[4], neg, abs, dims; u32 imm[4]; struct { u32 at; uint8_t rel, reg, comp; } ix[2]; } GcOp;      // sel: 0 mask, 1 four components, 2 one. rel: + r<reg>.<comp>
typedef struct { u32 op, tok; int n; GcOp o[7]; } GcIns;
typedef struct { char name[32]; u32 index, type, reg, mask; } GcSig;                                                                                // type: 1 uint, 2 int, 3 float
typedef struct { GcIns *i; int n, nIn, nOut; u32 temps, cb[14], x[32]; struct { uint8_t kind, ret; } t[64]; u32 samplers; GcSig in[32], out[32]; u64 shape; } GcShader;   // t: kind 0 not used, 1-10 dimension, 11 list of 4 bytes, 12 of 16
enum { O_TEMP, O_IN, O_OUT, O_X, O_IMM, O_SAMPLER = 6, O_RES, O_CB, O_NULL = 13 };

static void gcPut(GcText *t, const char *f, ...) {
    va_list a;
    for (;;) {
        va_start(a, f);
        int k = vsnprintf(t->p ? t->p + t->n : NULL, t->p ? t->cap - t->n : 0, f, a);
        va_end(a);
        if (k < 0) return;
        if (t->p && t->n + (size_t)k < t->cap) { t->n += (size_t)k; return; }
        size_t c = (t->cap + (size_t)k) * 2 + 4096; char *p = realloc(t->p, c);
        if (!p) return;
        t->p = p; t->cap = c;
    }
}
// ---------- reading ----------
static int gcOperand(const u32 *w, u32 left, GcOp *o) {      // numbers used, 0: not understood
    u32 k = 1, t; memset(o, 0, sizeof *o);
    if (!left) return 0;
    t = w[0];
    o->comps = (t & 3) == 2 ? 4 : t & 3; if ((t & 3) == 3) return 0;
    o->type = t >> 12 & 255; o->dims = t >> 20 & 3; o->sel = t >> 2 & 3; o->mask = o->comps == 4 && !o->sel ? t >> 4 & 15 : 15;
    for (int i = 0; i < 4; i++) o->sw[i] = o->comps != 4 ? 0 : o->sel == 1 ? t >> (4 + 2 * i) & 3 : o->sel == 2 ? t >> 4 & 3 : (u32)i;
    if (t >> 31) { if (left < 2 || (w[1] & 63) != 1 || w[1] >> 31) return 0; o->neg = w[1] >> 6 & 1; o->abs = w[1] >> 7 & 1; k = 2; }
    if (o->type == O_IMM) {
        u32 n = o->comps; if (!n || left < k + n) return 0;
        for (u32 i = 0; i < 4; i++) { o->imm[i] = w[k + (n == 4 ? i : 0)]; o->sw[i] = i; }
        return (int)(k + n);
    }
    if (o->dims > 2) return 0;
    for (int d = 0; d < o->dims; d++) {
        u32 r = t >> (22 + 3 * d) & 7;
        if (r != 0 && r != 2 && r != 3) return 0;
        if (r != 2) { if (left <= k) return 0; o->ix[d].at = w[k++]; }
        if (r) { GcOp a; int u = left > k ? gcOperand(w + k, left - k, &a) : 0; if (!u || a.type != O_TEMP || a.dims != 1 || a.ix[0].rel || a.ix[0].at > 255) return 0; o->ix[d].rel = 1; o->ix[d].reg = a.ix[0].at; o->ix[d].comp = a.sw[0]; k += (u32)u; }
    }
    return (int)k;
}
static void gcMix(u64 *h, u32 v) { *h = (*h ^ v) * 1099511628211ull; *h ^= *h >> 29; }
static int gcSigs(const uint8_t *c, u32 n, GcSig *s) {       // -1: not understood
    u32 m; if (n < 8) return -1;
    memcpy(&m, c, 4); if (m > 32 || 8 + 24 * m > n) return -1;
    for (u32 i = 0; i < m; i++) {
        u32 e[6]; memcpy(e, c + 8 + 24 * i, 24); if (e[0] >= n || !memchr(c + e[0], 0, n - e[0])) return -1;
        s[i] = (GcSig){ .index = e[1], .type = e[3], .reg = e[4], .mask = e[5] & 15 }; snprintf(s[i].name, sizeof s[i].name, "%s", (const char *)c + e[0]);
    }
    return (int)m;
}
static void gcFree(GcShader *s) { if (s) { free(s->i); free(s); } }
static GcShader *gcRead(const void *code, size_t len) {      // NULL: not understood
    const uint8_t *c = code; u32 parts, at, n, m = 0; const u32 *w = NULL; u32 *own = NULL;
    if (len < 36 || len > 1 << 22 || memcmp(c, "DXBC", 4)) return NULL;
    memcpy(&parts, c + 28, 4); if (parts > 32 || 32 + 4 * parts > len) return NULL;
    GcShader *s = calloc(1, sizeof *s); if (!s) return NULL;
    s->nIn = s->nOut = -1;
    for (u32 i = 0; i < parts; i++) {
        memcpy(&at, c + 32 + 4 * i, 4); if (at > len - 8) goto bad;
        memcpy(&n, c + at + 4, 4); if (n > len - 8 - at) goto bad;
        if (!memcmp(c + at, "ISGN", 4)) s->nIn = gcSigs(c + at + 8, n, s->in);
        if (!memcmp(c + at, "OSGN", 4)) s->nOut = gcSigs(c + at + 8, n, s->out);
        if (!memcmp(c + at, "SHEX", 4) || !memcmp(c + at, "SHDR", 4)) { if (own || !(own = malloc(n + 4))) goto bad; memcpy(own, c + at + 8, n); w = own; m = n / 4; }
    }
    if (!w || m < 3 || w[1] > m || s->nIn < 0 || s->nOut < 0 || !(s->i = calloc(m, sizeof *s->i))) goto bad;
    m = w[1]; s->shape = 1469598103934665603ull; gcMix(&s->shape, w[0]);
    for (u32 k = 2; k < m;) {
        u32 t = w[k], op = t & 0x7ff, l = op == 53 ? k + 1 < m ? w[k + 1] : 0 : t >> 24 & 127, q = k + 1;
        if (!l || l > m - k) goto bad;
        if (op == 53) goto bad;                              // a table of constants: none of ours has one
        for (u32 e = t; e >> 31; q++) { if (q >= k + l) goto bad; e = w[q]; if ((e & 63) == 1) goto bad; }      // offsets of samples aren't followed
        GcIns *i = &s->i[s->n], tmp; int dcl = (op >= 88 && op <= 106) || (op >= 143 && op <= 162);
        if (dcl) i = &tmp;
        memset(i, 0, sizeof *i); i->op = op; i->tok = t;
        gcMix(&s->shape, op | (t & 0x42000));                // with "saturate" and "if not zero"
        if (op == 104) { if (q >= k + l || w[q] > 256) goto bad; s->temps = w[q]; }
        else if (op == 105) { if (q + 2 >= k + l || w[q] >= 32 || w[q + 1] > 4096) goto bad; s->x[w[q]] = w[q + 1]; }
        else if (op != 106) while (q < k + l) {
            if (dcl && i->n == 1) { gcMix(&s->shape, w[q]); if (op == 88) s->t[i->o[0].ix[0].at].ret = w[q] & 15; if (op == 162) { if (w[q] != 4 && w[q] != 16) goto bad; s->t[i->o[0].ix[0].at].kind = w[q] == 4 ? 11 : 12; } q++; continue; }
            GcOp *o = &i->o[i->n]; int u = i->n < 7 ? gcOperand(w + q, k + l - q, o) : 0;
            if (!u) goto bad;
            i->n++; q += (u32)u;
            gcMix(&s->shape, o->type | (u32)o->neg << 8 | (u32)o->abs << 9 | (u32)__builtin_popcount(o->mask) << 10 | (u32)o->ix[0].rel << 14 | (u32)o->ix[1].rel << 15);
            if (o->type == O_IMM) for (int j = 0; j < (o->comps == 4 ? 4 : 1); j++) gcMix(&s->shape, o->imm[j]);
            else if (o->type != O_TEMP && o->dims) gcMix(&s->shape, o->ix[0].at);
            if ((o->type == O_CB && o->ix[0].at >= 14) || (o->type == O_RES && o->ix[0].at >= 64) || (o->type == O_SAMPLER && o->ix[0].at >= 16) || (o->type == O_X && o->ix[0].at >= 32) || (o->type == O_TEMP && o->ix[0].at >= 256)) goto bad;
            if (((op == 88 || op == 161 || op == 162) && o->type != O_RES) || (op == 89 && (o->type != O_CB || o->ix[1].at > 4096)) || (op == 90 && o->type != O_SAMPLER)) goto bad;
            if (op == 88) s->t[o->ix[0].at].kind = t >> 11 & 31;
            if (op == 89) s->cb[o->ix[0].at] = o->ix[1].at;
            if (op == 90) s->samplers |= 1u << o->ix[0].at;
        }
        if (!dcl) s->n++;
        k += l;
    }
    free(own);
    return s;
bad:
    free(own); gcFree(s);
    return NULL;
}
// ---------- writing ----------
static const GcSig *gcSig(const GcSig *s, int n, u32 reg) { for (int i = 0; i < n; i++) if (s[i].reg == reg) return &s[i]; return NULL; }
static void gcSw(GcText *t, const uint8_t *sw, const int *c, int n) { gcPut(t, "."); for (int i = 0; i < n; i++) gcPut(t, "%c", "xyzw"[sw[c[i]]]); }
static void gcPlace(GcText *t, const GcOp *o) {              // the register itself
    if (o->type == O_CB) { gcPut(t, "cb%u[", o->ix[0].at); if (o->ix[1].rel) gcPut(t, "r%d.%c + ", o->ix[1].reg, "xyzw"[o->ix[1].comp]); gcPut(t, "%uu]", o->ix[1].at); }
    else if (o->type == O_X) { gcPut(t, "x%u_at(", o->ix[0].at); if (o->ix[1].rel) gcPut(t, "r%d.%c + ", o->ix[1].reg, "xyzw"[o->ix[1].comp]); gcPut(t, "%uu)", o->ix[1].at); }
    else gcPut(t, "%c%u", o->type <= O_OUT ? "rvo"[o->type] : '?', o->ix[0].at);       // ?: doesn't compile
}
static void gcSrc(GcText *t, const GcShader *s, const GcOp *o, const int *c, int n, char ty) {      // ty: f, u, i
    int raw = 1;                                             // holds bits
    if (o->neg) gcPut(t, ty == 'u' ? "(0u-" : "(-");
    if (o->abs) gcPut(t, "abs(");
    if (o->type == O_IMM) {
        gcPut(t, ty == 'f' ? "asfloat(uint%d(" : ty == 'i' ? "asint(uint%d(" : "(uint%d(", n);
        for (int i = 0; i < n; i++) gcPut(t, "%s0x%xu", i ? "," : "", o->imm[c[i]]);
        gcPut(t, "))");
    } else {
        if (o->type == O_CB) raw = 0;
        if (o->type == O_IN) { const GcSig *g = gcSig(s->in, s->nIn, o->ix[0].at); raw = g && g->type == 1; }
        const char *as = ty == 'f' ? raw ? "asfloat(" : "(" : ty == 'i' ? "asint(" : raw ? "(" : "asuint(";
        gcPut(t, "%s", as); gcPlace(t, o); gcSw(t, o->sw, c, n); gcPut(t, ")");
    }
    if (o->abs) gcPut(t, ")");
    if (o->neg) gcPut(t, ")");
}
static int gcDims(int kind) { return kind == 1 ? 1 : kind == 3 ? 2 : kind == 5 || kind == 6 || kind == 8 ? 3 : kind == 10 ? 4 : 0; }
static int gcLine(GcText *t, const GcShader *s, const GcIns *i) {      // 0: not understood
    static const int all[4] = { 0, 1, 2, 3 };
    static const uint8_t id[4] = { 0, 1, 2, 3 };
    const GcOp *o = i->o; int c[4], n = 0, d = 0; u32 op = i->op; const char *f = NULL; int sat = i->tok >> 13 & 1, pr = (i->tok >> 19 & 15) != 0, nz = i->tok >> 18 & 1;
#define SRC(k, ty) gcSrc(t, s, &o[k], c, n, ty)
#define NEED(k) if (i->n != (k)) return 0
    switch (op) {                                            // the way through the shader
    case 2: gcPut(t, "break;\n"); return 1;
    case 7: gcPut(t, "continue;\n"); return 1;
    case 18: gcPut(t, "} else {\n"); return 1;
    case 21: case 22: gcPut(t, "}\n"); return 1;
    case 48: gcPut(t, "GC_LOOP while (true) {\n"); return 1;
    case 58: case 62: return 1;
    case 3: case 31: NEED(1); gcPut(t, op == 3 ? "if (" : "GC_IF if ("); gcSrc(t, s, &o[0], all, 1, 'u'); gcPut(t, nz ? " != 0) " : " == 0) "); gcPut(t, op == 3 ? "break;\n" : "{\n"); return 1;
    }
    if (op == 77) {                                          // sincos
        NEED(3); gcPut(t, "{ ");
        for (int k = 0; k < 2; k++) if (o[k].type != O_NULL) {
            n = 0; for (int j = 0; j < 4; j++) if (o[k].mask >> j & 1) c[n++] = j;
            gcPut(t, "uint%d q%d = asuint(%s(", n, k, k ? "cos" : "sin"); SRC(2, 'f'); gcPut(t, ")); ");
        }
        for (int k = 0; k < 2; k++) if (o[k].type != O_NULL) { n = 0; for (int j = 0; j < 4; j++) if (o[k].mask >> j & 1) c[n++] = j; gcPlace(t, &o[k]); gcSw(t, id, c, n); gcPut(t, " = q%d; ", k); }
        gcPut(t, "}\n"); return 1;
    }
    if (op == 38 || op == 81) { NEED(4); if (o[0].type != O_NULL) return 0; d = 1; }                   // imul, umul: only the lower half
    if (op == 142 || (op == 78 && o[0].type != O_NULL && o[1].type != O_NULL)) {                        // swapc, udiv with both results
        NEED(op == 142 ? 5 : 4); int m[2][4], k[2] = { 0, 0 };
        for (int r = 0; r < 2; r++) for (int j = 0; j < 4; j++) if (o[r].mask >> j & 1) m[r][k[r]++] = j;
        gcPut(t, "{ ");
        for (int r = 0; r < 2; r++) {
            memcpy(c, m[r], sizeof c); n = k[r]; gcPut(t, "uint%d q%d = ", n, r);
            if (op == 142) { SRC(2, 'u'); gcPut(t, " != 0 ? "); SRC(r ? 3 : 4, 'u'); gcPut(t, " : "); SRC(r ? 4 : 3, 'u'); }
            else { SRC(2, 'u'); gcPut(t, r ? " %% " : " / "); SRC(3, 'u'); }
            gcPut(t, "; ");
        }
        for (int r = 0; r < 2; r++) { gcPlace(t, &o[r]); gcSw(t, id, m[r], k[r]); gcPut(t, " = q%d; ", r); }
        gcPut(t, "}\n"); return 1;
    }
    if (op == 78) { NEED(4); d = o[0].type == O_NULL; }
    if (i->n < 2 || (o[d].type != O_TEMP && o[d].type != O_OUT && o[d].type != O_X)) return 0;
    for (int j = 0; j < 4; j++) if (o[d].mask >> j & 1) c[n++] = j;
    if (o[d].comps != 4) { n = 1; c[0] = 0; }
    const GcSig *g = o[d].type == O_OUT ? gcSig(s->out, s->nOut, o[d].ix[0].at) : NULL;
    int outF = o[d].type == O_OUT && (!g || g->type == 3), isF = 1, a = d + 1;      // a: the first source
    if (op == 78) a = 2;
    if (o[d].type == O_OUT && g) { int k = 0; for (int j = 0; j < n; j++) if (g->mask >> c[j] & 1) c[k++] = c[j]; n = k; if (!n) return 1; }
    switch (op) {                                            // is the result a number with a point?
    case 1: case 60: case 87: case 59: case 24: case 29: case 49: case 57: case 32: case 33: case 34: case 39: case 79: case 80: case 27: case 28: case 30: case 35: case 82: case 36: case 37: case 83: case 84: case 38: case 81:
    case 40: case 41: case 42: case 85: case 138: case 140: case 78: case 45: case 167: isF = 0; break;
    case 54: case 55: isF = sat || outF; for (int k = (int)op - 53; k < i->n; k++) isF |= o[k].neg || o[k].abs; break;      // a sign or an amount is meant as for numbers with a point
    }
    if (isF && pr) gcPut(t, "{ PR float%d q = ", n);
    else { gcPlace(t, &o[d]); gcSw(t, id, c, n); gcPut(t, " = "); gcPut(t, isF == outF ? "(" : isF ? "asuint(" : "asfloat("); }
    if (sat) { if (!isF) return 0; gcPut(t, "saturate("); }
    switch (op) {
    case 0: case 56: case 14: case 30: case 38: case 81: case 41: case 85: case 1: case 60: case 87: case 78: {
        char ty = isF ? 'f' : 'u';
        NEED(a + 2); SRC(a, ty);
        gcPut(t, op == 0 || op == 30 ? " + " : op == 56 || op == 38 || op == 81 ? " * " : op == 14 ? " / " : op == 41 ? " << " : op == 85 ? " >> " : op == 1 ? " & " : op == 60 ? " | " : op == 87 ? " ^ " : o[0].type == O_NULL ? " %% " : " / ");
        SRC(a + 1, ty); break; }
    case 50: NEED(4); gcPut(t, "mad("); SRC(1, 'f'); gcPut(t, ", "); SRC(2, 'f'); gcPut(t, ", "); SRC(3, 'f'); gcPut(t, ")"); break;
    case 35: case 82: NEED(4); SRC(1, 'u'); gcPut(t, " * "); SRC(2, 'u'); gcPut(t, " + "); SRC(3, 'u'); break;
    case 51: case 52: NEED(3); gcPut(t, op == 51 ? "min(" : "max("); SRC(1, 'f'); gcPut(t, ", "); SRC(2, 'f'); gcPut(t, ")"); break;
    case 83: case 84: NEED(3); gcPut(t, op == 84 ? "min(" : "max("); SRC(1, 'u'); gcPut(t, ", "); SRC(2, 'u'); gcPut(t, ")"); break;
    case 36: case 37: NEED(3); gcPut(t, op == 37 ? "asuint(min(" : "asuint(max("); SRC(1, 'i'); gcPut(t, ", "); SRC(2, 'i'); gcPut(t, "))"); break;
    case 15: case 16: case 17: { NEED(3); int m = (int)op - 13; gcPut(t, "dot("); gcSrc(t, s, &o[1], all, m, 'f'); gcPut(t, ", "); gcSrc(t, s, &o[2], all, m, 'f'); gcPut(t, ").%.*s", n, "xxxx"); break; }
    case 24: case 29: case 49: case 57: NEED(3); gcPut(t, "("); SRC(1, 'f'); gcPut(t, op == 24 ? " == " : op == 29 ? " >= " : op == 49 ? " < " : " != "); SRC(2, 'f'); gcPut(t, ") ? 0xffffffffu : 0u"); break;
    case 32: case 39: case 79: case 80: NEED(3); gcPut(t, "("); SRC(1, 'u'); gcPut(t, op == 32 ? " == " : op == 39 ? " != " : op == 79 ? " < " : " >= "); SRC(2, 'u'); gcPut(t, ") ? 0xffffffffu : 0u"); break;
    case 33: case 34: NEED(3); gcPut(t, "("); SRC(1, 'i'); gcPut(t, op == 34 ? " < " : " >= "); SRC(2, 'i'); gcPut(t, ") ? 0xffffffffu : 0u"); break;
    case 25: f = "exp2"; break; case 26: f = "frac"; break; case 47: f = "log2"; break; case 64: f = "round"; break; case 65: f = "floor"; break; case 66: f = "ceil"; break;
    case 67: f = "trunc"; break; case 68: f = "rsqrt"; break; case 75: f = "sqrt"; break; case 129: f = "rcp"; break;
    case 27: NEED(2); gcPut(t, "asuint((int%d)", n); SRC(1, 'f'); gcPut(t, ")"); break;
    case 28: NEED(2); gcPut(t, "(uint%d)", n); SRC(1, 'f'); break;
    case 43: case 86: NEED(2); gcPut(t, "(float%d)", n); SRC(1, op == 43 ? 'i' : 'u'); break;
    case 40: NEED(2); gcPut(t, "0u - "); SRC(1, 'u'); break;
    case 59: NEED(2); gcPut(t, "~"); SRC(1, 'u'); break;
    case 42: NEED(3); gcPut(t, "asuint("); SRC(1, 'i'); gcPut(t, " >> "); SRC(2, 'u'); gcPut(t, ")"); break;
    case 138: NEED(4); gcPut(t, "("); SRC(3, 'u'); gcPut(t, " >> "); SRC(2, 'u'); gcPut(t, ") & ((1u << "); SRC(1, 'u'); gcPut(t, ") - 1u)"); break;
    case 140: NEED(5); gcPut(t, "(("); SRC(3, 'u'); gcPut(t, " & ((1u << "); SRC(1, 'u'); gcPut(t, ") - 1u)) << "); SRC(2, 'u'); gcPut(t, ") | ("); SRC(4, 'u'); gcPut(t, " & ~(((1u << "); SRC(1, 'u'); gcPut(t, ") - 1u) << "); SRC(2, 'u'); gcPut(t, "))"); break;
    case 54: NEED(2); SRC(1, isF ? 'f' : 'u'); break;
    case 55: NEED(4); SRC(1, 'u'); gcPut(t, " != 0 ? "); SRC(2, isF ? 'f' : 'u'); gcPut(t, " : "); SRC(3, isF ? 'f' : 'u'); break;
    case 45: { NEED(3); u32 r = o[2].ix[0].at; if (o[2].type != O_RES || s->t[r].kind != 1) return 0; gcPut(t, s->t[r].ret == 4 ? "(t%u_ld(" : "asuint(t%u_ld(", r); gcSrc(t, s, &o[1], all, 1, 'u'); gcPut(t, ")"); gcSw(t, o[2].sw, c, n); gcPut(t, ")"); break; }
    case 167: {
        NEED(4); u32 r = o[3].ix[0].at, by = o[2].imm[0] / 4; if (o[3].type != O_RES || o[2].type != O_IMM || o[2].imm[0] & 3 || s->t[r].kind < 11) return 0;
        uint8_t w[4]; for (int j = 0; j < 4; j++) { u32 v = o[3].sw[j] + by; if (v > (s->t[r].kind == 12 ? 3u : 0u)) { for (int q = 0; q < n; q++) if (c[q] == j) return 0; v = 0; } w[j] = (uint8_t)v; }
        gcPut(t, "t%u_lds(", r); gcSrc(t, s, &o[1], all, 1, 'u'); gcPut(t, ")"); gcSw(t, w, c, n); break; }
    case 69: case 72: {
        NEED(op == 69 ? 4 : 5); u32 r = o[2].ix[0].at; int m = o[2].type == O_RES ? gcDims(s->t[r].kind) : 0; if (m < 2 || o[3].type != O_SAMPLER || s->t[r].ret == 4 || s->t[r].ret == 3) return 0;
        gcPut(t, op == 69 ? "t%u_s(s%u, " : "t%u_sl(s%u, ", r, o[3].ix[0].at); gcSrc(t, s, &o[1], all, m, 'f'); if (op == 72) { gcPut(t, ", "); gcSrc(t, s, &o[4], all, 1, 'f'); } gcPut(t, ")"); gcSw(t, o[2].sw, c, n); break; }
    default: return 0;
    }
    if (f) { NEED(2); gcPut(t, "%s(", f); SRC(1, 'f'); gcPut(t, ")"); }
    if (sat) gcPut(t, ")");
    if (isF && pr) { gcPut(t, "; "); gcPlace(t, &o[d]); gcSw(t, id, c, n); gcPut(t, outF ? " = q; }\n" : " = asuint(q); }\n"); } else gcPut(t, ");\n");
    return 1;
#undef SRC
#undef NEED
}
// What an #include "game/<what>" stands for. 0: not possible.
static const GcOp *gcDest(const GcIns *i) { for (int k = 0; k < 2 && i->n > 1; k++) { if (i->o[k].type == O_TEMP) return &i->o[k]; if (i->o[k].type != O_NULL) break; } return NULL; }
static int gcWrite(GcText *t, const GcShader *s, const char *what, int *shift) {
    static const char *const kind[] = { "", "Buffer", "", "Texture2D", "", "Texture3D", "TextureCube", "", "Texture2DArray", "", "TextureCubeArray" };
    if (!strcmp(what, "declarations")) {
        for (int i = 0; i < 14; i++) if (s->cb[i]) gcPut(t, "#ifndef NO_cb%d\ncbuffer Game%d : register(b%d) { float4 cb%d[%u]; };\n#endif\n", i, i, i, i, s->cb[i]);
        for (int i = 0; i < 16; i++) if (s->samplers >> i & 1) gcPut(t, "#ifndef NO_s%d\nSamplerState s%d : register(s%d);\n#endif\n", i, i, i);
        for (int i = 0; i < 64; i++) {
            int k = s->t[i].kind; if (!k) continue;
            gcPut(t, "#ifndef NO_t%d\n", i);
            if (k > 10) gcPut(t, "StructuredBuffer<uint%s> t%d : register(t%d);\n", k == 12 ? "4" : "", i, i);
            else { if (!*kind[k]) return 0; gcPut(t, "%s<%s4> t%d : register(t%d);\n", kind[k], s->t[i].ret == 4 ? "uint" : s->t[i].ret == 3 ? "int" : "float", i, i); }
            gcPut(t, "#endif\n");
        }
        return 1;
    }
    if (!strcmp(what, "registers")) {
        gcPut(t, "#ifndef PR\n#define PR precise\n#endif\n#ifndef GC_IF\n#define GC_IF [branch]\n#endif\n#ifndef GC_LOOP\n#define GC_LOOP [loop]\n#endif\n");
        for (int i = 0; i < 64; i++) {
            int k = s->t[i].kind; if (!k) continue;
            if (k > 10) gcPut(t, "#ifndef t%d_lds\n#define t%d_lds(i) t%d[(uint)(i)]\n#endif\n", i, i, i);
            else if (k == 1) gcPut(t, "#ifndef t%d_ld\n#define t%d_ld(i) t%d[(uint)(i)]\n#endif\n", i, i, i);
            else gcPut(t, "#ifndef t%d_sl\n#define t%d_sl(s, c, l) t%d.SampleLevel(s, c, l)\n#endif\n#ifndef t%d_s\n#define t%d_s(s, c) t%d.Sample(s, c)\n#endif\n", i, i, i, i, i, i);
        }
        for (int i = 0; i < 32; i++) if (s->x[i]) gcPut(t, "#ifndef x%d_at\n#define x%d_at(i) x%d[i]\nuint4 x%d[%u];\n#endif\n", i, i, i, i, s->x[i]);
        gcPut(t, "uint4 r0 = 0"); for (u32 i = 1; i < s->temps; i++) gcPut(t, ", r%u = 0", i); gcPut(t, ";\n");
        for (int i = 0; i < s->n; i++) for (int k = 0; k < s->i[i].n; k++) {
            const GcOp *o = &s->i[i].o[k];
            if (o->type == O_CB) { gcPut(t, "#define K_%d_%d ", i, k); gcPlace(t, o); gcPut(t, "\n"); }
            else if ((k == 0 || (k == 1 && s->i[i].o[0].type == O_NULL)) && o->type == O_TEMP && s->i[i].n > 1) { gcPut(t, "#define D_%d ", i); gcPlace(t, o); gcPut(t, "."); for (int j = 0; j < 4; j++) if (o->mask >> j & 1) gcPut(t, "%c", "xyzw"[j]); gcPut(t, "\n"); }
        }
        return 1;
    }
    if (!strcmp(what, "outputs")) {
        for (int i = 0; i < s->nOut; i++) {
            const GcSig *g = &s->out[i]; int clip = !_stricmp(g->name, "SV_ClipDistance");
            if (i && gcSig(s->out, i, g->reg)) return 0;     // two in one register
            if (clip) gcPut(t, "#ifndef NO_CLIP\n");
            gcPut(t, "%s%s out %s%d o%u : %s%u\n", i ? ", " : "", g->type == 3 ? "" : "nointerpolation", g->type == 3 ? "float" : g->type == 2 ? "int" : "uint", __builtin_popcount(g->mask), g->reg, g->name, g->index);
            if (clip) gcPut(t, "#endif\n");
        }
        return 1;
    }
    if (!strcmp(what, "keep") || !strcmp(what, "restore")) { for (u32 i = 0; i < s->temps; i++) gcPut(t, *what == 'k' ? "uint4 keep%u = r%u;\n" : "r%u = keep%u;\n", i, i); return 1; }
    if (!strncmp(what, "shift ", 6)) {
        *shift = atoi(what + 6); if (*shift < 0 || *shift >= s->n) return 0;
        for (int i = 0; i < s->n; i++) gcPut(t, "#undef E_%d\n", i);
        for (int i = *shift; i < s->n; i++) if (gcDest(&s->i[i])) gcPut(t, "#define E_%d D_%d\n", i - *shift, i);
        return 1;
    }
    int plus = *what == '+' ? *shift : 0;
    for (const char *p = what + (*what == '+'); *p;) {       // from-to,from-to ...
        char *e; long a = strtol(p, &e, 10), b = a;
        if (e == p) return 0;
        if (*e == '-') { p = e + 1; b = strtol(p, &e, 10); if (e == p) b = s->n - 1; }
        a += plus; if (b < s->n - 1 || *(e - 1) != '-') b += plus;
        if (a < 0 || b < a || b >= s->n || (*e && *e != ',')) return 0;
        for (long i = a; i <= b; i++) if (!gcLine(t, s, &s->i[i])) return 0;
        p = *e ? e + 1 : e;
    }
    return 1;
}
