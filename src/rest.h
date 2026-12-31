// Work besides objects and lights that can be left out or done quicker. Included by main.c.
// visual_hide_dust=1: the draws of some fine dust are left out, and with them the calculation nothing else uses (visual_hide_dust_shaders has both).
// shader_quick_outline=1: pixel shaders (shader_quick_outline_shaders) with a quicker version that gives the same picture: the outline (patch.h), others as a file ps-<hash>.cso.
static u64 g_restSkip[DUSTMAX], g_restPs[RESTMAX], g_restDone, g_restDrawn;
static int g_restSkips, g_restCount;
static struct { void *dev; ID3D11PixelShader *ps[RESTMAX]; } RS;

static int restSkip(u64 h) { if (g_dustOn && h) for (int i = 0; i < g_restSkips; i++) if (g_restSkip[i] == h) return 1; return 0; }
static ID3D11PixelShader *restShader(u64 h) {  // the quicker version, or NULL
    if (!g_restCount || !h || !g_dev) return NULL;
    if (RS.dev != (void *)g_dev) {
        memset(&RS, 0, sizeof RS);
        RS.dev = g_dev;
        for (int i = 0; i < g_restCount; i++) {
            if (ptHas(g_restPs[i])) continue;
            char path[MAX_PATH + 60];
            snprintf(path, sizeof path, "%s\\ps-%016llx.cso", g_shaderDir, (unsigned long long)g_restPs[i]);
            FILE *f = fopen(path, "rb");
            void *p = f ? malloc(1 << 18) : NULL;
            size_t n = p ? fread(p, 1, 1 << 18, f) : 0;
            HRESULT r = n ? OD.CreatePixelShader(g_dev, p, n, NULL, &RS.ps[i]) : E_FAIL;
            if (f) fclose(f);
            free(p);
            if (FAILED(r)) RS.ps[i] = NULL;
            logf_("Quicker shader for %016llx: %s", (unsigned long long)g_restPs[i], RS.ps[i] ? "ready" : "not available, the game's own is used");
        }
    }
    if (g_restOn) for (int i = 0; i < g_restCount; i++) if (g_restPs[i] == h) return ptHas(h) ? ptShader(h) : RS.ps[i];
    return NULL;
}
