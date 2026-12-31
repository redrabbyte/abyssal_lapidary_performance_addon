// Options: 0 off (the game's own way), 1 on, 2 switches between the two every toggle_seconds, all of them at the same time, while the others stay as set. A label in the top right corner
// of the window says what is on. Options that are off for the moment go on noting what the game writes, or they could not start again. Included by main.c.
static int optionSet(const char *key, int on) {  // one of them, or all with NULL; 0: there is no such option, or it is 0 in the settings. optionsDone afterwards
    int found = 0;
    for (int i = 0; i < OPTS; i++) if (g_opt[i].used && (!key || !strcmp(key, g_opt[i].key))) { *g_opt[i].now = on ? g_opt[i].on : g_opt[i].off; found = 1; }
    return found;
}
static void optionsDone(void) {
    memset(g_capSkip, 0, sizeof g_capSkip); g_capAny = 0;
    g_fixReset = 1;                              // the fast light starts each step afresh
    settle();
}
static void toggleText(void) {
    int fixed = 0, len = 0;
    char names[200] = "";
    for (int i = 0; i < OPTS; i++) {
        if (!g_opt[i].toggles) { fixed += g_opt[i].used; continue; }
        if (len < 100) len += snprintf(names + len, sizeof names - (size_t)len, "%s%s", len ? " + " : "", g_opt[i].key);
    }
    for (char *c = names; *c; c++) *c = *c == '_' ? ' ' : *c >= 'a' && *c <= 'z' ? (char)(*c - 32) : *c;
    if (!fixed && g_toggles > 1) snprintf(g_toggleText, sizeof g_toggleText, "%s", g_toggleOn ? "ALL ON" : "ORIGINAL");
    else if (len > 40) snprintf(g_toggleText, sizeof g_toggleText, "%d OPTIONS %s", g_toggles, g_toggleOn ? "ON" : "OFF");
    else snprintf(g_toggleText, sizeof g_toggleText, "%s %s", names, g_toggleOn ? "ON" : "OFF");
}
static void toggleStep(void) {                   // after every frame
    static double next;
    if (now() < next) return;
    next = now() + g_toggleSecs;
    g_toggleOn = !g_toggleOn;
    g_toggleSteps++;
    toggleText();
    for (int i = 0; i < OPTS; i++) if (g_opt[i].toggles) optionSet(g_opt[i].key, g_toggleOn);
    optionsDone();
}

// Writes a text in the top right corner of the window, as small filled rectangles.
static void label(const char *text, const FLOAT color[4]) {
    static const struct { char c; uint8_t row[7]; } font[] = {
        { 'E', { 31, 16, 16, 30, 16, 16, 31 } }, { 'F', { 31, 16, 16, 30, 16, 16, 16 } }, { 'C', { 14, 17, 16, 16, 16, 17, 14 } },
        { 'T', { 31, 4, 4, 4, 4, 4, 4 } }, { 'S', { 15, 16, 16, 14, 1, 1, 30 } }, { 'O', { 14, 17, 17, 17, 17, 17, 14 } },
        { 'N', { 17, 25, 21, 19, 17, 17, 17 } }, { 'M', { 17, 27, 21, 21, 17, 17, 17 } }, { 'D', { 30, 17, 17, 17, 17, 17, 30 } },
        { 'L', { 16, 16, 16, 16, 16, 16, 31 } }, { 'U', { 17, 17, 17, 17, 17, 17, 14 } }, { 'I', { 14, 4, 4, 4, 4, 4, 14 } }, { 'P', { 30, 17, 17, 30, 16, 16, 16 } },
        { '0', { 14, 17, 19, 21, 25, 17, 14 } }, { '1', { 4, 12, 4, 4, 4, 4, 14 } }, { '2', { 14, 17, 1, 6, 8, 16, 31 } }, { '3', { 30, 1, 1, 14, 1, 1, 30 } },
        { '4', { 2, 6, 10, 18, 31, 2, 2 } }, { '5', { 31, 16, 30, 1, 1, 17, 14 } }, { '6', { 14, 16, 16, 30, 17, 17, 14 } }, { '7', { 31, 1, 2, 4, 8, 8, 8 } },
        { '8', { 14, 17, 17, 14, 17, 17, 14 } }, { '9', { 14, 17, 17, 15, 1, 1, 14 } }, { 'R', { 30, 17, 17, 30, 20, 18, 17 } }, { 'A', { 14, 17, 17, 31, 17, 17, 17 } },
        { 'G', { 14, 17, 16, 23, 17, 17, 15 } }, { 'H', { 17, 17, 17, 31, 17, 17, 17 } }, { 'B', { 30, 17, 17, 30, 17, 17, 30 } }, { 'J', { 7, 2, 2, 2, 2, 18, 12 } }, { 'X', { 17, 17, 10, 4, 10, 17, 17 } },
        { 'K', { 17, 18, 20, 24, 20, 18, 17 } }, { 'Q', { 14, 17, 17, 17, 21, 18, 13 } }, { 'V', { 17, 17, 17, 17, 17, 10, 4 } }, { 'W', { 17, 17, 17, 21, 21, 27, 17 } },
        { 'Y', { 17, 17, 10, 4, 4, 4, 4 } }, { 'Z', { 31, 1, 2, 4, 8, 16, 31 } }, { '+', { 0, 4, 4, 31, 4, 4, 0 } } };
    if (!g_backView) return;
    ID3D11Resource *r = NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11RenderTargetView_GetResource(g_backView, &r);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &d);
    ID3D11Resource_Release(r);
    int s = (int)d.Width / 320, len = (int)strlen(text), n = 0;
    if (s < 1) s = 1;
    int left = (int)d.Width - (len * 6 + 3) * s, top = 3 * s;
    static D3D11_RECT px[1024];
    for (int i = 0; i < len; i++)
        for (size_t f = 0; f < sizeof font / sizeof *font; f++)
            if (font[f].c == text[i])
                for (int y = 0; y < 7; y++)
                    for (int x = 0, e; x < 5; x = e + 1) {   // one rectangle for neighbouring points
                        for (e = x; e < 5 && font[f].row[y] & (16 >> e); ) e++;
                        if (e > x && n < 1024) px[n++] = (D3D11_RECT){ left + (i * 6 + x) * s, top + y * s, left + (i * 6 + e) * s, top + (y + 1) * s };
                    }
    D3D11_RECT box = { left - 2 * s, top - 2 * s, left + (len * 6 + 1) * s, top + 9 * s };
    const FLOAT black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext4_ClearView(g_ctx4, (ID3D11View *)g_backView, black, &box, 1);
    // Some hundred at once crash on this driver.
    for (int i = 0; i < n; i += 64) ID3D11DeviceContext4_ClearView(g_ctx4, (ID3D11View *)g_backView, color, px + i, (UINT)(n - i < 64 ? n - i : 64));
}
static void toggleLabel(void) {
    static const FLOAT green[4] = { 0.2f, 1, 0.2f, 1 }, red[4] = { 1, 0.35f, 0.2f, 1 };
    label(g_toggleText, g_toggleOn ? red : green);
}
