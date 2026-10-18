// nxo_longexp.h — long exposure by stacking: sums the sensor frames during
// the chosen time and reveals the average with automatic level.
#pragma once
#include <stdint.h>
#include <stddef.h>

class JPEGDEC;

namespace nxo {

// Allocates the accumulator (w×h×3 uint16_t in PSRAM, in bands). false = out of memory.
bool stackBegin(int w, int h);
// Decodes a JPEG frame of the size given to stackBegin and adds it. false = didn't fit (failure or cap).
bool stackAddJpeg(JPEGDEC& dec, uint8_t* jpg, size_t len);
int  stackFrames();
// Writes the average to bgr (BGR888, what fmt2jpg expects). The 99.5th percentile of the
// luminance goes to ~245: brightens dark scenes without blowing the highlights.
bool stackDevelop(uint8_t* bgr);
void stackEnd();

} // namespace nxo
