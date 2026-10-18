// nxo_capture.h — capture animation "scan to negative".
// The last viewfinder frame freezes as an animated lock-on reticle (core 0) while the sensor works; with the real JPEG decoded,
// a tonal negative of the photo in the palette (64 levels), a bar scans it and returns upward revealing the positive.
#pragma once
#include <Adafruit_SPITFT.h>

namespace nxo {

// Shutter: lock-on reticle animated from a task on core 0 (the main thread stays free to block
// on the sensor). While it runs, NOBODY else draws on the panel. tag ≤ 11 chars.
void capWaitStart(Adafruit_SPITFT& tft, const char* tag);   // starts (or changes phase if already running)
void capWaitPhase(const char* tag);                          // new phase: the corners close one step; "SHOT" locks on
void capWaitStop();                                          // stops the task and waits for it to release the panel
// frame: RGB565 big-endian, contiguous w×h (the photo already scaled to the panel). nullptr = no frame (black screen).
void capBegin(Adafruit_SPITFT& tft, const uint16_t* frame, int w, int h);
// Moves the bar to pct % of the negative and updates the band (LINE nnn on the left, tag on the right). Never moves back.
void capStep(Adafruit_SPITFT& tft, int pct, const char* tag);
// Timed scan: bar from top to bottom in `steps` jumps spread over totalMs.
void capScan(Adafruit_SPITFT& tft, int totalMs = 450, int steps = 12);
// Bar at the end and band cleared. capReveal with the real photo follows.
void capEnd(Adafruit_SPITFT& tft);
// Reveals the real photo from bottom to top (img RGB565 big-endian imgW×imgH, scaled to the whole panel by nearest
// neighbor), in steps of 20 rows every stepMs. Leaves the full image; the caller paints the bottom band.
void capReveal(Adafruit_SPITFT& tft, const uint16_t* img, int imgW, int imgH, int stepMs = 30);

} // namespace nxo
