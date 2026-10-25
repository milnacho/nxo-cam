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

const char* const SORT_NAMES[SORT_MODES] = { "OFF", "H", "V", "ALT" };

static inline uint8_t clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }
static inline int luma(const uint8_t* p) { return (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8; }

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
    uint8_t* q = rgb;
    for (size_t i = 0; i < N; i++, q += 3) {
        q[0] = lut[0][q[0]]; q[1] = lut[1][q[1]]; q[2] = lut[2][q[2]];
        if ((i & 0x7FFF) == 0x7FFF) FX_YIELD();
    }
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
    const int gr = gain(mr), gg = gain(mg), gb = gain(mb);
    uint8_t* q = rgb;
    for (size_t i = 0; i < N; i++, q += 3) {
        q[0] = clamp8(q[0] * gr >> 8); q[1] = clamp8(q[1] * gg >> 8); q[2] = clamp8(q[2] * gb >> 8);
        if ((i & 0x7FFF) == 0x7FFF) FX_YIELD();
    }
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
    const size_t N = (size_t)w * h;
    uint8_t* p = rgb;
    for (size_t i = 0; i < N; i++, p += 3) {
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
}

// ── chromatic aberration: R shifts right, B shifts left ─────────────
static void chromaAb(uint8_t* rgb, int w, int h, float gf, uint8_t* tmp) {
    const int k = 3 + (int)(gf * 6.0f);           // 3..9 px at half resolution = 6..18 in the photo (~1% of the width, like the references)
    for (int y = 0; y < h; y++) {
        uint8_t* row = rgb + (size_t)y * w * 3;
        memcpy(tmp, row, (size_t)w * 3);
        for (int x = 0; x < w; x++) {
            int rx = x + k; if (rx > w - 1) rx = w - 1;
            int bx = x - k; if (bx < 0) bx = 0;
            row[x * 3]     = tmp[rx * 3];
            row[x * 3 + 2] = tmp[bx * 3 + 2];
        }
        if ((y & 63) == 63) FX_YIELD();
    }
}

// ── pixel sort: contiguous spans with luma within [lo,hi], sorted by luma ──
// Counting sort per span (256 buckets): linear, no qsort. The line is gathered into a
// contiguous buffer so rows and columns share the same code.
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

static void sortLine(uint8_t* line, uint8_t* key, uint8_t* out, int L, int lo, int hi) {
    for (int i = 0; i < L; i++) key[i] = (uint8_t)luma(line + i * 3);
    int i = 0;
    while (i < L) {
        if (key[i] < lo || key[i] > hi) { i++; continue; }
        int a = i;
        while (i < L && key[i] >= lo && key[i] <= hi) i++;
        if (i - a >= 4) sortSpan(line, key, out, a, i);
    }
}

static void pixelSort(uint8_t* rgb, int w, int h, float gf, bool vertical, uint8_t* tmp) {
    // Band: LOW leaves only the midtones (50..205), HIGH almost everything (20..235).
    // Very dark and very bright areas stay still and are what cuts the streaks.
    const int lo = 50 - (int)(gf * 30.0f);
    const int hi = 205 + (int)(gf * 30.0f);
    const int L = vertical ? h : w;
    const int lines = vertical ? w : h;
    uint8_t* line = tmp;                    // L*3
    uint8_t* out  = tmp + (size_t)L * 3;    // L*3
    uint8_t* key  = out + (size_t)L * 3;    // L
    for (int n = 0; n < lines; n++) {
        if (vertical) {
            for (int y = 0; y < h; y++) memcpy(line + y * 3, rgb + ((size_t)y * w + n) * 3, 3);
            sortLine(line, key, out, L, lo, hi);
            for (int y = 0; y < h; y++) memcpy(rgb + ((size_t)y * w + n) * 3, line + y * 3, 3);
        } else {
            uint8_t* row = rgb + (size_t)n * w * 3;
            memcpy(line, row, (size_t)w * 3);
            sortLine(line, key, out, L, lo, hi);
            memcpy(row, line, (size_t)w * 3);
        }
        if ((n & 31) == 31) FX_YIELD();
    }
}

// ── 8-bit: per-block average + posterization ─────────────────────────────────
static void eightBit(uint8_t* rgb, int w, int h, float gf) {
    const int bsz = 3 + (int)(gf * 5.0f);          // 3..8 px at half resolution
    const int lvl = 5 - (int)(gf * 2.0f);          // 5..3 levels per channel
    const int step = 255 / (lvl - 1);
    for (int by = 0; by < h; by += bsz) {
        int y2 = by + bsz > h ? h : by + bsz;
        for (int bx = 0; bx < w; bx += bsz) {
            int x2 = bx + bsz > w ? w : bx + bsz;
            int sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int y = by; y < y2; y++) {
                const uint8_t* p = rgb + ((size_t)y * w + bx) * 3;
                for (int x = bx; x < x2; x++, p += 3) { sr += p[0]; sg += p[1]; sb += p[2]; cnt++; }
            }
            uint8_t qr = clamp8(((sr / cnt + step / 2) / step) * step);
            uint8_t qg = clamp8(((sg / cnt + step / 2) / step) * step);
            uint8_t qb = clamp8(((sb / cnt + step / 2) / step) * step);
            for (int y = by; y < y2; y++) {
                uint8_t* p = rgb + ((size_t)y * w + bx) * 3;
                for (int x = bx; x < x2; x++, p += 3) { p[0] = qr; p[1] = qg; p[2] = qb; }
            }
        }
        if ((by & 63) == 0) FX_YIELD();      // delay(1) per row cost 48..128 ms per photo
    }
}

void fxProcess(uint8_t* rgb, int w, int h, const FxSettings& s, float gf, bool sortVertical) {
    if (gf < 0) gf = 0; if (gf > 1) gf = 1;
    // Chromatic aberration goes LAST: before the sort it scrambled it inside each streak and the
    // 8-bit averaged it within the block; this way the red/cyan edges stay on top, like
    // in the references (also over the streaks).
    if (s.sat && !s.noir) { blackPoint(rgb, w, h); grayWorld(rgb, w, h); }
    grade(rgb, w, h, s, gf);
    const int L = w > h ? w : h;
    // line + out (3 bytes each) + key: only pixelSort and chromaAb use it
    uint8_t* tmp = (s.chroma || s.sort != SORT_OFF) ? (uint8_t*)malloc((size_t)L * 7) : nullptr;
    if (tmp && s.sort != SORT_OFF) pixelSort(rgb, w, h, gf, sortVertical, tmp);
    if (s.eight) eightBit(rgb, w, h, gf);
    if (tmp && s.chroma) chromaAb(rgb, w, h, gf, tmp);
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

bool fxDecodeProcess(JPEGDEC& dec, uint8_t* buf, size_t len, const FxSettings& s, float gf, FxImage& out) {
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
    bool vertical = (s.sort == SORT_V) || (s.sort == SORT_ALT && (shot & 1));
    uint32_t t0 = millis();
    fxProcess(rgb, w, h, s, gf, vertical);
    out = { rgb, w, h, fullW, fullH, s, gf, vertical, t0, millis() - t0 };
    return true;
}

bool fxEncode(FxImage& img, uint8_t** pbuf, size_t* plen) {
    uint8_t* rgb = img.rgb; img.rgb = nullptr;
    const int w = img.w, fullW = img.fullW, fullH = img.fullH;
    const FxSettings& s = img.s;

    // ×2 nearest neighbor to the original size. fmt2jpg expects BGR888 (R and B swapped).
    const int W2 = fullW, H2 = fullH;
    uint8_t* big = (uint8_t*)ps_malloc((size_t)W2 * H2 * 3);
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

    // fmt2jpg (without _cb) has an internal cap of 128 KB and silently truncates the JPEG:
    // at q90 a 1024x768 exceeds it. With the callback we collect it in PSRAM with no limit.
    JpgSink sink;
    sink.cap = (size_t)W2 * H2 / 2;                     // 384 KB: plenty for q90 and grows if needed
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
