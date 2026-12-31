// The game has other versions of some effects for other quality levels, and for draws at Low that don't happen there (into shadow maps). They are other shaders with other numbers, so a settings file that names an effect
// as it is at Low means all of these, too. Included by settings.h.
static const struct { u64 of, too[6]; } kVersions[] = {
    { 0x15544c37dfb647b8ull, { 0xe91a06e6b2ad1c40ull, 0xa02290e7d57e94ffull, 0xdca478468ed0d3b1ull } },                                                      // glow: without the fog, and nearly the same effect once more
    { 0x3b75dc19ffdc1919ull, { 0x3dd64c0f8fc98f1eull, 0x8614e101e313ec1aull, 0x82b3ad1ca52e758dull, 0x632cd2e19b5a8aabull, 0x30545dc6daba3fb6ull } },     // shimmer
    { 0x233e1c7b3d1c8187ull, { 0xbcf39ad1ed731faaull, 0x7e47f7826ad3dab6ull, 0x5358770d5f676c6full, 0x595f2d411e540a33ull, 0x134ff615fab8cb13ull } },     // rock chips: depth (2), shadow of a sun or spot (2), of a lamp
    { 0xc3f2ca139fb9a1f7ull, { 0x541f01087116cfd3ull, 0x0ac028749b33383bull, 0x51ff525cdb933f67ull, 0x5b605d5eb55ca41bull, 0x751fdfcc01535253ull } },     // dust: Medium, High, the same with other light
    { 0x541f01087116cfd3ull, { 0x20dc27e3862d95e3ull, 0x33b225473645348aull, 0xddc9a3724ba2952aull, 0xedd2747d109aca1bull } } };                            // and how it bends what is behind it
static int withVersions(u64 *list, int n, int max) {
    for (int i = 0; i < n; i++) for (size_t v = 0; v < sizeof kVersions / sizeof *kVersions; v++) if (kVersions[v].of == list[i])
        for (int k = 0; k < 6 && kVersions[v].too[k]; k++) {
            int have = 0;
            for (int j = 0; j < n; j++) have |= list[j] == kVersions[v].too[k];
            if (!have && n < max) list[n++] = kVersions[v].too[k];
        }
    return n;
}
