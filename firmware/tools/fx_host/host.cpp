// PC harness: applies nxo::fxProcess to a raw RGB file to compare pipeline versions.
// Usage: host in.rgb w h out.rgb sort gf vertical [scale] [flags]
//   sort = 0 OFF, 1 H, 2 V, 3 ALT; flags = letters from: c(hroma) s(at) e(ight) n(oir) i(nvert),
//   default "cs" (those of FxSettings). scale defaults to 1; the old signature (without scale) ignores it.
#include "nxo_fx.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
    if (argc < 8) { fprintf(stderr, "usage: host in w h out sort gf vertical [scale] [flags]\n"); return 2; }
    int w = atoi(argv[2]), h = atoi(argv[3]);
    size_t n = (size_t)w * h * 3;
    uint8_t* buf = (uint8_t*)malloc(n);
    FILE* f = fopen(argv[1], "rb");
    if (!f || fread(buf, 1, n, f) != n) { fprintf(stderr, "could not read %s\n", argv[1]); return 1; }
    fclose(f);

    nxo::FxSettings s;
    s.sort = (uint8_t)atoi(argv[5]);
    const char* fl = argc > 9 ? argv[9] : "cs";
    s.chroma = strchr(fl, 'c'); s.sat = strchr(fl, 's'); s.eight = strchr(fl, 'e');
    s.noir = strchr(fl, 'n'); s.invert = strchr(fl, 'i');
#ifdef NXO_FX_HAS_SCALE
    nxo::fxProcess(buf, w, h, s, (float)atof(argv[6]), atoi(argv[7]) != 0, argc > 8 ? (float)atof(argv[8]) : 1.0f);
#else
    nxo::fxProcess(buf, w, h, s, (float)atof(argv[6]), atoi(argv[7]) != 0);
#endif

    f = fopen(argv[4], "wb");
    if (!f || fwrite(buf, 1, n, f) != n) { fprintf(stderr, "could not write %s\n", argv[4]); return 1; }
    fclose(f);
    return 0;
}
