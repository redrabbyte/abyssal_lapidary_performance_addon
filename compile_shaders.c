// Compiles those shaders of the add-on that are all our own (the others are made on the player's computer, src/recipes.h):  compile_shaders <folder hlsl> <folder for the .cso files>      build.sh runs it.
#define COBJMACROS
#include <windows.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdint.h>
// Result, source, profile, defines.
static const struct { const char *to, *from, *profile, *def[2]; } S[] = {
    { "batch-gather", "batch/gather", "cs_5_0", { 0 } }, { "batch-cull", "batch/cull", "cs_5_0", { 0 } },
    { "batch-tile", "batch/tile", "vs_5_0", { 0 } }, { "batch-tile-lamp", "batch/tile", "vs_5_0", { "LAMPS" } },
    { "batch-maskv", "batch/mask", "vs_5_0", { "VERTEX" } }, { "batch-mask", "batch/mask", "ps_5_0", { 0 } },
    { "batch-light", "batch/light", "ps_5_0", { 0 } }, { "batch-light-ao", "batch/light", "ps_5_0", { "AO" } },
    { "batch-lamp", "batch/light", "ps_5_0", { "LAMPS" } }, { "batch-lamp-ao", "batch/light", "ps_5_0", { "LAMPS", "AO" } },
    { "batch-flat", "batch/flat", "ps_5_0", { 0 } }, { "batch-flat-ao", "batch/flat", "ps_5_0", { "AO" } },
    { "gem-facets", "gem/facets", "cs_5_0", { 0 } }, { "merge", "merge/gather", "cs_5_0", { 0 } },
    { "skin-8", "skin/fast", "cs_5_0", { 0 } }, { "skin-4", "skin/fast", "cs_5_0", { "FOUR" } }, { "skin-c", "skin/fast", "cs_5_0", { "CLOTH" } },
    { "objects-box", "objects/box", "vs_5_0", { 0 } },
};
#define N ((LONG)(sizeof S / sizeof *S))
static const char *g_from, *g_to;
static ID3DBlob *g_code[N];
static volatile LONG g_next = -1, g_failed;

static void put(LONG i) {
    char path[600]; snprintf(path, sizeof path, "%s/%s.cso", g_to, S[i].to);
    FILE *f = fopen(path, "wb"); SIZE_T n = ID3D10Blob_GetBufferSize(g_code[i]); int ok = f && fwrite(ID3D10Blob_GetBufferPointer(g_code[i]), 1, n, f) == n;
    if (f && fclose(f)) ok = 0;
    if (!ok) { fprintf(stderr, "can't write %s\n", path); g_failed = 1; }
}
static DWORD WINAPI work(void *arg) {
    (void)arg;
    for (LONG i; (i = InterlockedIncrement(&g_next)) < N;) {
        D3D_SHADER_MACRO m[3] = { 0 }; char d[2][40], path[600]; wchar_t w[600]; ID3DBlob *err = NULL;
        for (int k = 0; k < 2 && S[i].def[k]; k++) {
            snprintf(d[k], sizeof d[k], "%s", S[i].def[k]);
            char *e = strchr(d[k], '='); if (e) *e = 0;
            m[k].Name = d[k]; m[k].Definition = e ? e + 1 : "1";
        }
        snprintf(path, sizeof path, "%s/%s.hlsl", g_from, S[i].from); MultiByteToWideChar(CP_ACP, 0, path, -1, w, 600);
        if (FAILED(D3DCompileFromFile(w, m, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", S[i].profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &g_code[i], &err))) {
            fprintf(stderr, "%s: %s\n", path, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "not found"); g_failed = 1;
        }
    }
    return 0;
}
int main(int c, char **a) {
    if (c != 3) { fprintf(stderr, "compile_shaders <folder hlsl> <folder for the .cso files>\n"); return 2; }
    g_from = a[1]; g_to = a[2];
    SYSTEM_INFO si; GetSystemInfo(&si); HANDLE t[16]; DWORD n = si.dwNumberOfProcessors < 16 ? si.dwNumberOfProcessors : 16;
    for (DWORD i = 0; i < n; i++) if (!(t[i] = CreateThread(NULL, 0, work, NULL, 0, NULL))) return 1;
    WaitForMultipleObjects(n, t, TRUE, INFINITE);
    if (g_failed) return 1;
    for (LONG i = 0; i < N; i++) put(i);
    if (!g_failed) printf("%d shaders compiled\n", (int)N);
    return g_failed;
}
