#include "nxo_longexp.h"
#include <JPEGDEC.h>
#include <esp_heap_caps.h>

namespace nxo {

namespace {

// Interleaved RGB, each channel brought to 8 bits and summed: uint16_t holds 257 frames.
constexpr int MAX_FRAMES = 250;
uint16_t* acc = nullptr;
int accW = 0, accH = 0, frames = 0;
uint8_t to8from5[32], to8from6[64];

int addBlock(JPEGDRAW* d) {
    for (int row = 0; row < d->iHeight; row++) {
        const uint16_t* px = d->pPixels + row * d->iWidth;
        uint16_t* dst = acc + ((size_t)(d->y + row) * accW + d->x) * 3;
        for (int i = 0; i < d->iWidth; i++, dst += 3) {
            const uint16_t v = px[i];
            dst[0] += to8from5[v >> 11];
            dst[1] += to8from6[(v >> 5) & 0x3F];
            dst[2] += to8from5[v & 0x1F];
        }
    }
    return 1;
}

} // namespace

bool stackBegin(int w, int h) {
    stackEnd();
    acc = (uint16_t*)heap_caps_calloc((size_t)w * h * 3, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!acc) return false;
    accW = w; accH = h; frames = 0;
    for (int i = 0; i < 32; i++) to8from5[i] = (uint8_t)((i * 255 + 15) / 31);
    for (int i = 0; i < 64; i++) to8from6[i] = (uint8_t)((i * 255 + 31) / 63);
    return true;
}

bool stackAddJpeg(JPEGDEC& dec, uint8_t* jpg, size_t len) {
    if (!acc || frames >= MAX_FRAMES) return false;
    if (!dec.openRAM(jpg, (int)len, addBlock)) return false;
    if (dec.getWidth() != accW || dec.getHeight() != accH) { dec.close(); return false; }
    dec.setPixelType(RGB565_LITTLE_ENDIAN);
    const bool ok = dec.decode(0, 0, 0);
    dec.close();
    if (ok) frames++;
    return ok;
}

int stackFrames() { return frames; }

bool stackDevelop(uint8_t* bgr) {
    if (!acc || !frames || !bgr) return false;
    const size_t n = (size_t)accW * accH;

    // Luminance histogram of the average over 1 in every 4 pixels
    uint32_t hist[256] = {0}, sampled = 0;
    for (size_t i = 0; i < n; i += 4, sampled++) {
        const uint16_t* p = acc + i * 3;
        uint32_t l = (p[0] * 77u + p[1] * 150u + p[2] * 29u) / (256u * frames);
        hist[l > 255 ? 255 : l]++;
    }
    const uint32_t want = sampled - sampled / 200;
    uint32_t seen = 0;
    int top = 255;
    for (int v = 0; v < 256; v++) {
        seen += hist[v];
        if (seen >= want) { top = v; break; }
    }
    float gain = 245.0f / (float)(top < 8 ? 8 : top);
    if (gain > 6.0f) gain = 6.0f;
    if (gain < 1.0f) gain = 1.0f;

    const float k = gain / (float)frames;
    for (size_t i = 0; i < n; i++) {
        const uint16_t* p = acc + i * 3;
        uint8_t* o = bgr + i * 3;
        const float r = p[0] * k, g = p[1] * k, b = p[2] * k;
        o[0] = b > 255.0f ? 255 : (uint8_t)b;
        o[1] = g > 255.0f ? 255 : (uint8_t)g;
        o[2] = r > 255.0f ? 255 : (uint8_t)r;
    }
    return true;
}

void stackEnd() {
    heap_caps_free(acc);
    acc = nullptr;
    frames = 0;
}

} // namespace nxo
