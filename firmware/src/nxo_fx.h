// nxo_fx.h — the "look" of NXO photos: filters applied in the camera at capture time.
//
// Recipe deduced from the reference photos: high saturation and contrast, chromatic
// aberration (R to the right, B to the left), pixel sort by luminance band with no
// length cap (the whole column melts) and low resolution enlarged to blocks.
//
// The pipeline works at half the JPEG resolution (1024x768 → 512x384), which
// divides the processing time by four. With scale 1 it enlarges ×2 at the end by nearest
// neighbor: this gives the references' blockiness. With scale > 1 (HD, 2560x1920 → 1280x960) it doesn't
// enlarge: the look's measures are already multiplied by scale. Order: color → sort →
// 8-bit → chromatic aberration (last, so the red/cyan edges are not erased by the sort or the
// per-block average).
#pragma once
#include <stdint.h>
#include <stddef.h>

class JPEGDEC;

// Lets the PC harness also build against nxo_fx revisions without the scale parameter.
#define NXO_FX_HAS_SCALE 1

namespace nxo {

// EXP: experimental pixel sort (vertical) to iterate on approaches without touching H/V/ALT
enum SortMode : uint8_t { SORT_OFF = 0, SORT_H, SORT_V, SORT_ALT, SORT_EXP, SORT_MODES };
extern const char* const SORT_NAMES[SORT_MODES];   // values of the PIXEL SORT row and of the log

struct FxSettings {
    uint8_t sort   = SORT_H;     // H is the most frequent in the references (the V ones are photos taken sideways)
    bool    chroma = true;       // chromatic aberration
    bool    sat    = true;       // saturation + contrast
    bool    eight  = false;      // blocks + posterization
    bool    noir   = false;      // hard-contrast black and white (overrides sat)
    bool    invert = false;
    uint8_t level  = 0;          // 0=AUTO 1=LOW 2=MED 3=HIGH (main.cpp computes the gf intensity)
    bool    any() const { return sort != SORT_OFF || chroma || sat || eight || noir || invert; }
};

// Pure core: rgb is RGB888 (R,G,B) of w×h, modified in place. gf = intensity 0..1.
// No Arduino dependencies: also built on the PC to preview it before flashing.
// scale = 1 keeps the measures for the half resolution of 1024x768 (512x384); higher enlarges the measures (aberration, block
// 8-bit, streak thickness) so the look appears the same in a larger image.
void fxProcess(uint8_t* rgb, int w, int h, const FxSettings& s, float gf, bool sortVertical, float scale);

// Photo already processed at half resolution, waiting to be recompressed (enlarged ×2 if scale is 1).
struct FxImage {
    uint8_t*   rgb = nullptr;          // RGB888 (R,G,B) w×h in PSRAM
    int        w = 0, h = 0, fullW = 0, fullH = 0;
    FxSettings s;
    float      gf = 0;
    float      scale = 1.0f;
    bool       vertical = false;
    uint32_t   t0 = 0, tFx = 0;        // for the log
};

// Decodes the JPEG at half resolution and applies the look with measures scaled by scale.
// false = nothing active or something failed.
bool fxDecodeProcess(JPEGDEC& dec, uint8_t* buf, size_t len, const FxSettings& s, float gf, float scale, FxImage& out);
// Recompresses img and replaces *pbuf: with scale 1 enlarged ×2 to the original size (the look's blockiness);
// with scale > 1 at w×h, because the look is already at scale. Always frees img.rgb. false = the photo is left intact.
bool fxEncode(FxImage& img, uint8_t** pbuf, size_t* plen);

} // namespace nxo
