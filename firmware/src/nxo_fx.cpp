#include "nxo_fx.h"
#include <string.h>
#include <math.h>
#include <stdlib.h>

#ifdef NXO_FX_HOST
  // PC build (tools/fx_host): no watchdog to feed
  #define FX_YIELD() ((void)0)
#else
  #include <Arduino.h>
  #include <JPEGDEC.h>
  #include "esp_camera.h"
  #include "img_converters.h"
  #define FX_YIELD() delay(1)
#endif

namespace nxo {

const char* const SORT_NAMES[SORT_MODES] = { "OFF", "H", "V", "ALT", "EXP" };

static inline uint8_t clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }
static inline int luma(const uint8_t* p) { return (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8; }

// ── split across the two cores ───────────────────────────────────────────────
// Each stage is cut into n independent units (rows, columns or bands of
// blocks) and fn(ctx, a, b) processes [a, b). The half [n/2, n) runs in a task pinned
// to the other core and [0, n/2) on the current one; the result doesn't depend on the split because
// no unit reads what another writes. The half starting at 0 is always the one on the
// current core: the stages pick their work buffer based on that.
typedef void (*FxBandFn)(void* ctx, int a, int b);

#ifdef NXO_FX_HOST
static void fxRunSplit(FxBandFn fn, void* ctx, int n) {
    fn(ctx, 0, n / 2);
    fn(ctx, n / 2, n);
}
#else
struct FxSplitJob { FxBandFn fn; void* ctx; int a, b; SemaphoreHandle_t done; };

static void fxSplitTask(void* arg) {
    FxSplitJob* j = (FxSplitJob*)arg;
    j->fn(j->ctx, j->a, j->b);
    xSemaphoreGive(j->done);
    vTaskDelete(nullptr);
}

static void fxRunSplit(FxBandFn fn, void* ctx, int n) {
    static SemaphoreHandle_t done = xSemaphoreCreateBinary();
    const int mid = n / 2;
    FxSplitJob job = { fn, ctx, mid, n, done };
    // Same priority as the caller: the wait reticle (core 0, priority 1) sleeps
    // almost all the time and keeps animating during the other half's FX_YIELD calls.
    const BaseType_t other = xPortGetCoreID() == 0 ? 1 : 0;
    if (!done || xTaskCreatePinnedToCore(fxSplitTask, "fxsplit", 4096, &job, uxTaskPriorityGet(nullptr), nullptr, other) != pdPASS) {
        fn(ctx, 0, n);              // no task: all here, same result
        return;
    }
    fn(ctx, 0, mid);
    xSemaphoreTake(done, portMAX_DELAY);
}
#endif

// Work buffer for the sorts and chromaAb (L = longer side; the sort uses out 3L, key L and
// perm L ints = 4L bytes), one per half because both run at the same time.
struct FxScratch {
    uint8_t* buf;
    size_t   half;
    uint8_t* forBand(int a) const { return a == 0 ? buf : buf + half; }
};

// ── per-channel black point: the sensor leaves shadows with a green-yellow floor (B
// sunk, G up) even though highlights come out neutral, and a per-channel gain doesn't
// fix it. Brings each channel's shadow mean down to that of the lowest channel and
// stretches the rest so 255 stays at 255. Correction capped at 24 so as not to dull
// shadows that do have color (foliage, brick).
static void blackPoint(uint8_t* rgb, int w, int h) {
    const size_t N = (size_t)w * h;
    uint64_t s[3] = {0, 0, 0}; uint32_t n = 0;
    const uint8_t* p = rgb;
    for (size_t i = 0; i < N; i += 4, p += 12) {
        int y = luma(p);
        if (y >= 8 && y < 60) { s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; n++; }
    }
    if (n < 256) return;
    int m[3], lo = 255;
    for (int c = 0; c < 3; c++) { m[c] = (int)(s[c] / n); if (m[c] < lo) lo = m[c]; }
    uint8_t lut[3][256];
    bool any = false;
    for (int c = 0; c < 3; c++) {
        int o = m[c] - lo; if (o > 24) o = 24;
        any |= o > 0;
        for (int v = 0; v < 256; v++) lut[c][v] = clamp8((v - o) * 255 / (255 - o));
    }
    if (!any) return;
    struct Ctx { uint8_t* rgb; int w; const uint8_t (*lut)[256]; } c = { rgb, w, lut };
    fxRunSplit([](void* p, int y0, int y1) {
        const Ctx& c = *(const Ctx*)p;
        const size_t end = (size_t)y1 * c.w;
        uint8_t* q = c.rgb + (size_t)y0 * c.w * 3;
        for (size_t i = (size_t)y0 * c.w; i < end; i++, q += 3) {
            q[0] = c.lut[0][q[0]]; q[1] = c.lut[1][q[1]]; q[2] = c.lut[2][q[2]];
            if ((i & 0x7FFF) == 0x7FFF) FX_YIELD();
        }
    }, &c, h);
}

// ── gray-world white balance: the sensor's AWB leaves green/cyan casts under
// artificial light and saturation then amplifies them. Equalizes the R,G,B means of the
// midtones (gains capped 0.7..1.6) before saturating.
static void grayWorld(uint8_t* rgb, int w, int h) {
    const size_t N = (size_t)w * h;
    uint64_t sr = 0, sg = 0, sb = 0; uint32_t n = 0;
    const uint8_t* p = rgb;
    for (size_t i = 0; i < N; i += 4, p += 12) {          // 1 in every 4 px is enough for the mean
        int y = luma(p);
        if (y > 30 && y < 220) { sr += p[0]; sg += p[1]; sb += p[2]; n++; }
    }
    if (n < 64) return;
    float mr = (float)sr / n, mg = (float)sg / n, mb = (float)sb / n, m = (mr + mg + mb) / 3;
    auto gain = [&](float c) { float g = m / c; return (int)((g < 0.7f ? 0.7f : g > 1.6f ? 1.6f : g) * 256.0f); };
    struct Ctx { uint8_t* rgb; int w, gr, gg, gb; } c = { rgb, w, gain(mr), gain(mg), gain(mb) };
    fxRunSplit([](void* p, int y0, int y1) {
        const Ctx& c = *(const Ctx*)p;
        const size_t end = (size_t)y1 * c.w;
        uint8_t* q = c.rgb + (size_t)y0 * c.w * 3;
        for (size_t i = (size_t)y0 * c.w; i < end; i++, q += 3) {
            q[0] = clamp8(q[0] * c.gr >> 8); q[1] = clamp8(q[1] * c.gg >> 8); q[2] = clamp8(q[2] * c.gb >> 8);
            if ((i & 0x7FFF) == 0x7FFF) FX_YIELD();
        }
    }, &c, h);
}

// ── color: saturation+contrast / noir / invert, a single pass per pixel ─────────
static void grade(uint8_t* rgb, int w, int h, const FxSettings& s, float gf) {
    if (!s.sat && !s.noir && !s.invert) return;
    // x256: sat 2.4..3.0, contrast 1.2..1.5 depending on intensity. The references have
    // very pushed color; with 1.6..2.2 the photo still looked washed out.
    const int S = (int)((2.4f + gf * 0.6f) * 256.0f);
    const int C = (int)((1.2f + gf * 0.3f) * 256.0f);
    // Gamma 1.0..0.7 (more lift the darker the scene): saturating shadows isn't
    // visible; first they have to be raised to midtones.
    uint8_t lut[256];
    const float gamma = 1.0f - gf * 0.3f;
    for (int i = 0; i < 256; i++) lut[i] = (uint8_t)(255.0f * powf(i / 255.0f, gamma) + 0.5f);
    struct Ctx { uint8_t* rgb; int w, S, C; const uint8_t* lut; const FxSettings& s; } c = { rgb, w, S, C, lut, s };
    fxRunSplit([](void* cp, int y0, int y1) {
        const Ctx& c = *(const Ctx*)cp;
        const int S = c.S, C = c.C;
        const uint8_t* lut = c.lut;
        const FxSettings& s = c.s;
        const size_t end = (size_t)y1 * c.w;
        uint8_t* p = c.rgb + (size_t)y0 * c.w * 3;
        for (size_t i = (size_t)y0 * c.w; i < end; i++, p += 3) {
            int r = p[0], g = p[1], b = p[2];
            if (s.noir) {
                int y = luma(p);
                r = g = b = clamp8(((y - 128) * 384 >> 8) + 128);       // (y-128)*1.5+128, like the editor
            } else if (s.sat) {
                r = lut[r]; g = lut[g]; b = lut[b];
                int y = (r * 77 + g * 150 + b * 29) >> 8;
                r = y + ((r - y) * S >> 8);
                g = y + ((g - y) * S >> 8);
                b = y + ((b - y) * S >> 8);
                r = clamp8(((r - 128) * C >> 8) + 128);
                g = clamp8(((g - 128) * C >> 8) + 128);
                b = clamp8(((b - 128) * C >> 8) + 128);
            }
            if (s.invert) { r = 255 - r; g = 255 - g; b = 255 - b; }
            p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b;
            if ((i & 0x7FFF) == 0x7FFF) FX_YIELD();
        }
    }, &c, h);
}

// ── chromatic aberration: R shifts right, B shifts left ─────────────
static void chromaAb(uint8_t* rgb, int w, int h, float gf, float scale, const FxScratch& scr) {
    // 3..9 px at half resolution = 6..18 in the photo (~1% of the width, like the references);
    // scale brings the measure to an image larger than that half.
    const int k = (int)((3 + (int)(gf * 6.0f)) * scale + 0.5f);
    struct Ctx { uint8_t* rgb; int w, k; const FxScratch& scr; } c = { rgb, w, k, scr };
    fxRunSplit([](void* cp, int y0, int y1) {
        const Ctx& c = *(const Ctx*)cp;
        const int w = c.w, k = c.k;
        uint8_t* tmp = c.scr.forBand(y0);
        for (int y = y0; y < y1; y++) {
            uint8_t* row = c.rgb + (size_t)y * w * 3;
            memcpy(tmp, row, (size_t)w * 3);
            for (int x = 0; x < w; x++) {
                int rx = x + k; if (rx > w - 1) rx = w - 1;
                int bx = x - k; if (bx < 0) bx = 0;
                row[x * 3]     = tmp[rx * 3];
                row[x * 3 + 2] = tmp[bx * 3 + 2];
            }
            if ((y & 63) == 63) FX_YIELD();
        }
    }, &c, h);
}

// ── pixel sort: contiguous spans with luma within [lo,hi], sorted by luma ──
// Counting sort per span (256 buckets): linear, no qsort.
static void sortSpan(uint8_t* line, const uint8_t* key, uint8_t* out, int a, int b) {
    int hist[257]; memset(hist, 0, sizeof(hist));
    for (int j = a; j < b; j++) hist[key[j] + 1]++;
    for (int j = 1; j <= 256; j++) hist[j] += hist[j - 1];
    for (int j = a; j < b; j++) {
        int dst = hist[key[j]]++;
        memcpy(out + dst * 3, line + j * 3, 3);
    }
    memcpy(line + a * 3, out, (size_t)(b - a) * 3);
}

// With scale > 1 the sort works in groups of g lines that share a single permutation
// (key = the group's average luma): the streak keeps its thickness in a larger
// image instead of thinning to 1 px. With g = 1 each line is sorted with its own permutation.
static void pixelSort(uint8_t* rgb, int w, int h, float gf, bool vertical, float scale, const FxScratch& scr) {
    // Band: LOW leaves only the midtones (50..205), HIGH almost everything (20..235).
    // Very dark and very bright areas stay still and are what cuts the streaks.
    const int lo = 50 - (int)(gf * 30.0f);
    const int hi = 205 + (int)(gf * 30.0f);
    int g = (int)(scale + 0.5f); if (g < 1) g = 1;
    const int lines = vertical ? w : h;
    struct Ctx { uint8_t* rgb; int w, h, lines, g, lo, hi; bool vertical; const FxScratch& scr; } c = { rgb, w, h, lines, g, lo, hi, vertical, scr };
    // Groups are split, not lines: no group gets divided between the two cores.
    fxRunSplit([](void* cp, int u0, int u1) {
        const Ctx& c = *(const Ctx*)cp;
        const int L = c.vertical ? c.h : c.w;
        uint8_t* out = c.scr.forBand(u0);                       // L*3
        uint8_t* key = out + (size_t)L * 3;                     // L
        int* perm = (int*)(out + (size_t)L * 4);                // L ints
        // pixel i of line n (row in H, column in V)
        auto at = [&](int n, int i) {
            return c.rgb + (c.vertical ? (size_t)i * c.w + n : (size_t)n * c.w + i) * 3;
        };
        for (int u = u0; u < u1; u++) {
            const int n = u * c.g;
            const int rows = n + c.g > c.lines ? c.lines - n : c.g;
            for (int i = 0; i < L; i++) {
                int acc = 0;
                for (int r = 0; r < rows; r++) acc += luma(at(n + r, i));
                key[i] = (uint8_t)(acc / rows);
            }
            int i = 0;
            while (i < L) {
                if (key[i] < c.lo || key[i] > c.hi) { i++; continue; }
                const int a = i;
                while (i < L && key[i] >= c.lo && key[i] <= c.hi) i++;
                if (i - a < 4) continue;
                int hist[257]; memset(hist, 0, sizeof(hist));
                for (int j = a; j < i; j++) hist[key[j] + 1]++;
                for (int j = 1; j <= 256; j++) hist[j] += hist[j - 1];
                for (int j = a; j < i; j++) perm[a + hist[key[j]]++] = j;
                for (int r = 0; r < rows; r++) {
                    for (int j = a; j < i; j++) memcpy(out + (j - a) * 3, at(n + r, perm[j]), 3);
                    for (int j = a; j < i; j++) memcpy(at(n + r, j), out + (j - a) * 3, 3);
                }
            }
            if ((u & 31) == 31) FX_YIELD();
        }
    }, &c, (lines + g - 1) / g);
}

// ── pixel sort experimental (SORT_EXP) ───────────────────────────────────────
// Test bench for trying approaches without touching H/V/ALT. Today: mask = adaptive luma band
// (percentiles of the photo itself, even coverage at any exposure) ∩ areas without
// strong edges (streaks start at contours), cleaned with opening and closing so
// that noise doesn't fray it. Spans are cut to a random length, but neighboring
// lines share the cuts: this yields blocks instead of 1 px stripes.
// Runs before color: saturation clips whole areas and empties the band.
enum { OP_MEAN, OP_MIN, OP_MAX };

static void pass1d(uint8_t* p, int n, size_t stride, int r, int op, uint8_t* line) {
    for (int i = 0; i < n; i++) line[i] = p[i * stride];
    for (int i = 0; i < n; i++) {
        int a = i - r < 0 ? 0 : i - r, b = i + r >= n ? n - 1 : i + r;
        int v = op == OP_MIN ? 255 : 0;
        for (int j = a; j <= b; j++) {
            int x = line[j];
            if (op == OP_MEAN) v += x;
            else if (op == OP_MIN ? x < v : x > v) v = x;
        }
        p[i * stride] = (uint8_t)(op == OP_MEAN ? v / (b - a + 1) : v);
    }
}

// Separable box filter. across/along are radii relative to the sort direction.
static void filter2d(uint8_t* p, int w, int h, bool vertical, int across, int along, int op, uint8_t* line) {
    const int rx = vertical ? across : along, ry = vertical ? along : across;
    if (rx) for (int y = 0; y < h; y++) pass1d(p + (size_t)y * w, w, 1, rx, op, line);
    FX_YIELD();
    if (ry) for (int x = 0; x < w; x++) pass1d(p + x, h, (size_t)w, ry, op, line);
    FX_YIELD();
}

static void openMask(uint8_t* m, int w, int h, bool v, int across, int along, uint8_t* line) {
    filter2d(m, w, h, v, across, along, OP_MIN, line);
    filter2d(m, w, h, v, across, along, OP_MAX, line);
}

static void closeMask(uint8_t* m, int w, int h, bool v, int across, int along, uint8_t* line) {
    filter2d(m, w, h, v, across, along, OP_MAX, line);
    filter2d(m, w, h, v, across, along, OP_MIN, line);
}

static int percentile(const uint32_t* hist, size_t n, float q) {
    size_t target = (size_t)(q * n), acc = 0;
    for (int v = 0; v < 256; v++) if ((acc += hist[v]) > target) return v;
    return 255;
}

static uint32_t xorshift(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static int rndRange(uint32_t& s, int a, int b) { return a + (int)(xorshift(s) % (uint32_t)(b - a)); }

// Nearly uniform spans (sky, wall) are not sorted: they would only move noise and a few
// stray dark pixels would end up as specks at the tip of the streak.
static void sortSpanIfVaried(uint8_t* line, const uint8_t* key, uint8_t* out, int a, int b) {
    const int MIN_RANGE = 20;
    uint32_t hist[256]; memset(hist, 0, sizeof(hist));
    for (int j = a; j < b; j++) hist[key[j]]++;
    if (percentile(hist, b - a, 0.9f) - percentile(hist, b - a, 0.1f) >= MIN_RANGE) sortSpan(line, key, out, a, b);
}

static void sortExp(uint8_t* rgb, int w, int h, float gf, bool vertical, uint8_t* tmp) {
    const int MIN_LEN = 12, CAP_LO = 48, CAP_HI = 220, BAND_LO = 3, BAND_HI = 12, MAX_CUTS = 24;
    const size_t N = (size_t)w * h;
    uint8_t* Y = (uint8_t*)malloc(N * 4);              // luma | work | mask | no-edges
    if (!Y) return;
    uint8_t* S = Y + N; uint8_t* M = S + N; uint8_t* E = M + N;
    const int L = vertical ? h : w;
    const int lines = vertical ? w : h;
    uint8_t* line = tmp;                    // L*3
    uint8_t* out  = tmp + (size_t)L * 3;    // L*3
    uint8_t* key  = out + (size_t)L * 3;    // L; also pass1d's buffer (≥ max(w,h))

    uint32_t seed = 0x9E3779B9u;            // content seed: the same photo gives the same sort
    for (size_t i = 0; i < N; i++) { Y[i] = (uint8_t)luma(rgb + i * 3); seed = seed * 31 + Y[i]; }
    if (!seed) seed = 1;

    // band: percentiles 30..85 in LOW, 12..92 in HIGH
    memcpy(S, Y, N);
    filter2d(S, w, h, vertical, 3, 1, OP_MEAN, key);
    uint32_t hist[256]; memset(hist, 0, sizeof(hist));
    for (size_t i = 0; i < N; i++) hist[S[i]]++;
    const int lo = percentile(hist, N, 0.30f - gf * 0.20f), hi = percentile(hist, N, 0.85f + gf * 0.08f);
    for (size_t i = 0; i < N; i++) M[i] = S[i] >= lo && S[i] <= hi;
    openMask(M, w, h, vertical, 1, 3, key);
    closeMask(M, w, h, vertical, 1, 3, key);

    // edges: Sobel on the smoothed luma; the threshold rises with gf but strong ones always cut
    memcpy(S, Y, N);
    filter2d(S, w, h, false, 2, 2, OP_MEAN, key);
    const int t4 = (int)((25.0f + gf * 45.0f) * 4.0f), t2 = t4 * t4;
    for (int y = 0; y < h; y++) {
        const uint8_t* r0 = S + (size_t)(y > 0 ? y - 1 : 0) * w;
        const uint8_t* r1 = S + (size_t)y * w;
        const uint8_t* r2 = S + (size_t)(y < h - 1 ? y + 1 : y) * w;
        for (int x = 0; x < w; x++) {
            int xl = x > 0 ? x - 1 : 0, xr = x < w - 1 ? x + 1 : x;
            int gx = (r0[xr] + 2 * r1[xr] + r2[xr]) - (r0[xl] + 2 * r1[xl] + r2[xl]);
            int gy = (r2[xl] + 2 * r2[x] + r2[xr]) - (r0[xl] + 2 * r0[x] + r0[xr]);
            E[(size_t)y * w + x] = gx * gx + gy * gy < t2;
        }
        if ((y & 63) == 63) FX_YIELD();
    }
    openMask(E, w, h, vertical, 1, 2, key);
    for (size_t i = 0; i < N; i++) M[i] &= E[i];

    for (int n = 0; n < lines; ) {
        const int nb = rndRange(seed, BAND_LO, BAND_HI);
        int cuts[MAX_CUTS], nc = 0;
        for (int c = -rndRange(seed, 0, CAP_HI); nc < MAX_CUTS; ) {
            c += rndRange(seed, CAP_LO, CAP_HI);
            if (c >= L) break;
            if (c > 0) cuts[nc++] = c;
        }
        for (int j = n; j < n + nb && j < lines; j++) {
            const size_t base = vertical ? (size_t)j : (size_t)j * w, step = vertical ? (size_t)w : 1;
            for (int i = 0; i < L; i++) {
                memcpy(line + i * 3, rgb + (base + i * step) * 3, 3);
                key[i] = Y[base + i * step];
            }
            int i = 0;
            while (i < L) {
                if (!M[base + i * step]) { i++; continue; }
                int a = i;
                while (i < L && M[base + i * step]) i++;
                const int b = i;
                for (int k = 0; k < nc; k++)
                    if (cuts[k] - a >= MIN_LEN && b - cuts[k] >= MIN_LEN) { sortSpanIfVaried(line, key, out, a, cuts[k]); a = cuts[k]; }
                if (b - a >= MIN_LEN) sortSpanIfVaried(line, key, out, a, b);
            }
            for (int i = 0; i < L; i++) memcpy(rgb + (base + i * step) * 3, line + i * 3, 3);
        }
        n += nb;
        FX_YIELD();
    }
    free(Y);
}

// ── 8-bit: per-block average + posterization ─────────────────────────────────
static void eightBit(uint8_t* rgb, int w, int h, float gf, float scale) {
    const int bsz = (int)((3 + (int)(gf * 5.0f)) * scale + 0.5f);          // 3..8 px at half resolution, times scale
    const int lvl = 5 - (int)(gf * 2.0f);          // 5..3 levels per channel
    const int step = 255 / (lvl - 1);
    struct Ctx { uint8_t* rgb; int w, h, bsz, step; } c = { rgb, w, h, bsz, step };
    // Block rows are split, not pixel rows: no block gets divided.
    fxRunSplit([](void* cp, int r0, int r1) {
        const Ctx& c = *(const Ctx*)cp;
        const int w = c.w, h = c.h, bsz = c.bsz, step = c.step;
        for (int by = r0 * bsz; by < r1 * bsz; by += bsz) {
            int y2 = by + bsz > h ? h : by + bsz;
            for (int bx = 0; bx < w; bx += bsz) {
                int x2 = bx + bsz > w ? w : bx + bsz;
                int sr = 0, sg = 0, sb = 0, cnt = 0;
                for (int y = by; y < y2; y++) {
                    const uint8_t* p = c.rgb + ((size_t)y * w + bx) * 3;
                    for (int x = bx; x < x2; x++, p += 3) { sr += p[0]; sg += p[1]; sb += p[2]; cnt++; }
                }
                uint8_t qr = clamp8(((sr / cnt + step / 2) / step) * step);
                uint8_t qg = clamp8(((sg / cnt + step / 2) / step) * step);
                uint8_t qb = clamp8(((sb / cnt + step / 2) / step) * step);
                for (int y = by; y < y2; y++) {
                    uint8_t* p = c.rgb + ((size_t)y * w + bx) * 3;
                    for (int x = bx; x < x2; x++, p += 3) { p[0] = qr; p[1] = qg; p[2] = qb; }
                }
            }
            if ((by & 63) == 0) FX_YIELD();      // delay(1) per row cost 48..128 ms per photo
        }
    }, &c, (h + bsz - 1) / bsz);
}

void fxProcess(uint8_t* rgb, int w, int h, const FxSettings& s, float gf, bool sortVertical, float scale) {
    if (gf < 0) gf = 0; if (gf > 1) gf = 1;
    // Chromatic aberration goes LAST: before the sort it scrambled it inside each streak and the
    // 8-bit averaged it within the block; this way the red/cyan edges stay on top, like
    // in the references (also over the streaks).
    const int L = w > h ? w : h;
    const size_t half = (size_t)L * 8;
    uint8_t* tmp = (s.chroma || s.sort != SORT_OFF) ? (uint8_t*)malloc(half * 2) : nullptr;
    const FxScratch scr = { tmp, half };
    if (tmp && s.sort == SORT_EXP) sortExp(rgb, w, h, gf, sortVertical, tmp);
    if (s.sat && !s.noir) { blackPoint(rgb, w, h); grayWorld(rgb, w, h); }
    grade(rgb, w, h, s, gf);
    if (tmp && s.sort != SORT_OFF && s.sort != SORT_EXP) pixelSort(rgb, w, h, gf, sortVertical, scale, scr);
    if (s.eight) eightBit(rgb, w, h, gf, scale);
    if (tmp && s.chroma) chromaAb(rgb, w, h, gf, scale, scr);
    free(tmp);
}

#ifndef NXO_FX_HOST
// ── JPEG → look → JPEG (camera only) ───────────────────────────────────
static uint8_t* g_dec = nullptr;                 // RGB888 destination of the decode
static int g_decW = 0, g_decH = 0;

// 5/6-bit → 8-bit expansion by bit replication: same result as *255/31
// (±1) without the three integer divisions per pixel.
static inline uint8_t exp5(uint16_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t exp6(uint16_t v) { return (uint8_t)((v << 2) | (v >> 4)); }

static int decCallback(JPEGDRAW* d) {
    if (!g_dec) return 0;
    for (int y = 0; y < d->iHeight; y++) {
        int dy = d->y + y;
        if (dy < 0 || dy >= g_decH) continue;
        int n = d->iWidth;
        if (d->x + n > g_decW) n = g_decW - d->x;
        if (n <= 0) continue;
        const uint16_t* src = d->pPixels + y * d->iWidth;
        uint8_t* dst = g_dec + ((size_t)dy * g_decW + d->x) * 3;
        for (int x = 0; x < n; x++, dst += 3) {
            uint16_t p = src[x];
            dst[0] = exp5((p >> 11) & 0x1F);
            dst[1] = exp6((p >>  5) & 0x3F);
            dst[2] = exp5( p        & 0x1F);
        }
    }
    return 1;
}

struct JpgSink { uint8_t* buf = nullptr; size_t len = 0, cap = 0; bool fail = false; };
static size_t jpgSinkWrite(void* arg, size_t index, const void* data, size_t len) {
    JpgSink* k = (JpgSink*)arg;
    if (k->fail) return 0;
    if (index + len > k->cap) {
        size_t nc = k->cap * 2; while (nc < index + len) nc *= 2;
        uint8_t* nb = (uint8_t*)ps_realloc(k->buf, nc);
        if (!nb) { k->fail = true; return 0; }
        k->buf = nb; k->cap = nc;
    }
    memcpy(k->buf + index, data, len);
    if (index + len > k->len) k->len = index + len;
    return len;
}

bool fxDecodeProcess(JPEGDEC& dec, uint8_t* buf, size_t len, const FxSettings& s, float gf, float scale, FxImage& out) {
    if (!buf || !len || !s.any()) return false;
    if (!dec.openRAM(buf, (int)len, decCallback)) return false;
    const int fullW = dec.getWidth(), fullH = dec.getHeight();
    const int w = (fullW + 1) / 2, h = (fullH + 1) / 2;
    if (w <= 0 || h <= 0) { dec.close(); return false; }

    const size_t N = (size_t)w * h;
    uint8_t* rgb = (uint8_t*)ps_malloc(N * 3);
    if (!rgb) { dec.close(); return false; }
    g_dec = rgb; g_decW = w; g_decH = h;
    dec.setPixelType(RGB565_LITTLE_ENDIAN);      // processed, not drawn: native order
    dec.decode(0, 0, JPEG_SCALE_HALF);
    dec.close();
    g_dec = nullptr;

    static uint32_t shot = 0; shot++;
    bool vertical = (s.sort == SORT_V) || (s.sort == SORT_EXP) || (s.sort == SORT_ALT && (shot & 1));
    uint32_t t0 = millis();
    fxProcess(rgb, w, h, s, gf, vertical, scale);
    out = { rgb, w, h, fullW, fullH, s, gf, scale, vertical, t0, millis() - t0 };
    return true;
}

bool fxEncode(FxImage& img, uint8_t** pbuf, size_t* plen) {
    uint8_t* rgb = img.rgb; img.rgb = nullptr;
    const int w = img.w, fullW = img.fullW, fullH = img.fullH;
    const FxSettings& s = img.s;

    uint8_t* big;
    int W2, H2;
    if (img.scale > 1.0f) {
        // fmt2jpg expects BGR888 (R and B swapped): they are flipped in place, without another 3.7 MB copy.
        big = rgb; W2 = w; H2 = img.h;
        uint8_t* p = big;
        for (size_t i = 0, n = (size_t)W2 * H2; i < n; i++, p += 3) { uint8_t t = p[0]; p[0] = p[2]; p[2] = t; }
    } else {
        // ×2 nearest neighbor to the original size. fmt2jpg expects BGR888 (R and B swapped).
        W2 = fullW; H2 = fullH;
        big = (uint8_t*)ps_malloc((size_t)W2 * H2 * 3);
        if (!big) { free(rgb); return false; }
        const size_t rowBytes = (size_t)W2 * 3;
        for (int y = 0; y < H2; y += 2) {
            const uint8_t* src = rgb + (size_t)(y >> 1) * w * 3;
            uint8_t* dst = big + (size_t)y * rowBytes;
            for (int x = 0; x < W2; x += 2, src += 3, dst += 6) {
                dst[0] = dst[3] = src[2];        // BGR888 and horizontal duplication in one go
                dst[1] = dst[4] = src[1];
                dst[2] = dst[5] = src[0];
            }
            // the odd row is identical to the even one: copying it is much cheaper
            if (y + 1 < H2) memcpy(big + (size_t)(y + 1) * rowBytes, big + (size_t)y * rowBytes, rowBytes);
            if ((y & 63) == 62) FX_YIELD();
        }
        free(rgb);
    }

    // fmt2jpg (without _cb) has an internal cap of 128 KB and silently truncates the JPEG:
    // at q90 a 1024x768 exceeds it. With the callback we collect it in PSRAM with no limit.
    JpgSink sink;
    sink.cap = (size_t)W2 * H2 / 2;                     // 384 KB at 1024x768: plenty for q90 and grows if needed
    sink.buf = (uint8_t*)ps_malloc(sink.cap);
    bool ok = false;
    if (sink.buf && fmt2jpg_cb(big, (size_t)W2 * H2 * 3, W2, H2, PIXFORMAT_RGB888, 90, jpgSinkWrite, &sink) && !sink.fail) {
        free(*pbuf); *pbuf = sink.buf; *plen = sink.len;
        ok = true;
    } else free(sink.buf);
    free(big);
    Serial.printf("[FX] %dx%d sort=%d%s chroma=%d sat=%d 8bit=%d noir=%d inv=%d gf=%.2f  process=%lu ms total=%lu ms\n",
                  w, img.h, s.sort, img.vertical ? "V" : "H", s.chroma, s.sat, s.eight, s.noir, s.invert, img.gf,
                  (unsigned long)img.tFx, (unsigned long)(millis() - img.t0));
    return ok;
}
#endif

} // namespace nxo
