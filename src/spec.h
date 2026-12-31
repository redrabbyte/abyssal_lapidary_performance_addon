// shader_short_materials=1: shortened variants of material shaders (shaders/spec). They leave out what is multiplied by 0 with the settings most objects have.
// They are made from the game's own shaders and not part of the public version: they lie in a folder of their own, perf_addon\material_shaders, and without it the option is off.
// spec.txt says which numbers in the settings buffers a variant needs; every draw is checked, and anything else is drawn with the game's shader. Included by main.c after idle.h.
#define SP_MAX 32
typedef struct { u64 ps; int n; ID3D11PixelShader *s; int rows; struct { unsigned char slot, row, mask; float v[4]; } r[40]; } Spec;
static struct { void *dev; int count, tried; Spec s[SP_MAX]; int at; ID3D11PixelShader *game; } SP;   // at: variant that is set now, -1 none; game: the game's shader meanwhile

static ID3D11PixelShader *spFile(const char *name) {
    char path[MAX_PATH + 360]; snprintf(path, sizeof path, "%s\\material_shaders\\%s", g_dir, name);
    FILE *f = fopen(path, "rb"); void *p = f ? malloc(1 << 18) : NULL; size_t n = p ? fread(p, 1, 1 << 18, f) : 0; ID3D11PixelShader *s = NULL;
    if (!n || FAILED(OD.CreatePixelShader(g_dev, p, n, NULL, &s))) s = NULL;
    if (f) fclose(f);
    free(p); logf_("%s: %s", name, s ? "ready" : "not available"); return s;
}
static void spLoad(void) {
    char path[MAX_PATH + 60], line[4096]; int ok = 0;
    memset(&SP, 0, sizeof SP); SP.dev = g_dev; SP.at = -1;
    snprintf(path, sizeof path, "%s\\material_shaders\\spec.txt", g_dir);
    FILE *f = fopen(path, "r"); if (!f) { logf_("Short shaders: no list"); return; }
    while (SP.count < SP_MAX && fgets(line, sizeof line, f)) {
        Spec *s = &SP.s[SP.count]; memset(s, 0, sizeof *s); int bad = 0; char *p = strtok(line, " \r\n"); if (!p) continue;
        s->ps = strtoull(p, NULL, 16); p = strtok(NULL, " \r\n"); if (!p) continue;
        s->n = atoi(p);
        while ((p = strtok(NULL, " \r\n"))) {
            int slot, row, c, k; float v; if (sscanf(p, "%d.%d.%d=%f", &slot, &row, &c, &v) != 4 || c > 3 || slot > 13) { bad = 1; break; }
            for (k = 0; k < s->rows; k++) if (s->r[k].slot == slot && s->r[k].row == row) break;
            if (k == 40) { bad = 1; break; }
            if (k == s->rows) { s->rows++; s->r[k].slot = (unsigned char)slot; s->r[k].row = (unsigned char)row; }
            s->r[k].mask |= (unsigned char)(1 << c); s->r[k].v[c] = v;
        }
        snprintf(path, sizeof path, "spec-%016llx-%d.cso", (unsigned long long)s->ps, s->n);
        if (bad || !s->rows || !(s->s = spFile(path))) continue;
        SP.count++; ok++;
    }
    fclose(f); logf_("Short shaders: %d ready", ok);
}
static int spKnown(u64 h) { if (SP.dev != (void *)g_dev) { if (!g_dev) return 0; spLoad(); } for (int i = 0; i < SP.count; i++) if (SP.s[i].ps == h) return i + 1; return 0; }
// The variant for the draw that is about to happen, -1: none
static int spFind(int from) {
    const float (*v)[4] = NULL; int have = -1; u32 rows = 0;
    for (int i = from; i < SP.count && SP.s[i].ps == g_ps; i++) {
        Spec *s = &SP.s[i]; int ok = 1;
        for (int k = 0; k < s->rows && ok; k++) {
            if (s->r[k].slot != have) {
                have = s->r[k].slot; rows = 0;
                Note *c = g_psCb[have].b && !g_psCb[have].first ? noteFind(g_psCb[have].b) : NULL;
                if (c && c->valid) { rows = c->valid / 16; v = (const float (*)[4])c->data; }
            }
            if (s->r[k].row >= rows) return -1;
            for (int c = 0; c < 4; c++) if (s->r[k].mask >> c & 1 && v[s->r[k].row][c] != s->r[k].v[c]) ok = 0;
        }
        if (ok) return i;
    }
    return -1;
}
static void spOff(void) { if (SP.at < 0) return; ID3D11DeviceContext4_PSSetShader(g_ctx4, SP.game, NULL, 0); if (SP.game) ID3D11PixelShader_Release(SP.game); SP.game = NULL; SP.at = -1; }
static void spNew(void) { if (SP.at >= 0) { if (SP.game) ID3D11PixelShader_Release(SP.game); SP.game = NULL; SP.at = -1; } }     // the game sets another shader
static void spDraw(void) {
    int w = spFind(g_spec - 1); g_spDraws++;
    if (w == SP.at) { if (w >= 0) g_spShort++; return; }
    if (w < 0) { spOff(); return; }
    if (SP.at < 0) ID3D11DeviceContext4_PSGetShader(g_ctx4, &SP.game, NULL, NULL);
    ID3D11DeviceContext4_PSSetShader(g_ctx4, SP.s[w].s, NULL, 0); SP.at = w; g_spShort++;
}
