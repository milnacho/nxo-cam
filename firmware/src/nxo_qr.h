#pragma once
#include <Adafruit_GFX.h>

namespace nxo {

// Draws `text` as a black QR on white, with margin, centered in the square
// (x, y, side). false if it couldn't be encoded or the modules don't fit.
bool drawQR(Adafruit_GFX& g, const char* text, int x, int y, int side);

} // namespace nxo
