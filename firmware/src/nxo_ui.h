// nxo_ui.h — NXO's visual language: palette, cut-corner cells, logo, header.
// Built on top of Adafruit_GFX.
//
// ── Design units ──
// All geometry is written in the original design's coordinates (320x240) and
// is converted with U(). On a 160x128 panel U() divides by 2, so the same
// code serves both screens without duplicating layouts.
#pragma once
#include <Adafruit_GFX.h>

namespace nxo {

extern int SCREEN_W, SCREEN_H;   // actual panel size (filled in uiInit)
extern int DIV;                  // 1 = large panel (320x240), 2 = compact (160x128)

inline int U(int v)  { return DIV == 1 ? v : v / 2; }                       // design unit -> px
inline int TS(int s) { return DIV == 1 ? s : (s > 1 ? (s + 1) / 2 : 1); }   // scaled text size
inline bool compact() { return DIV != 1; }

// NXO palette (RGB 0-255), from the enclosure filaments. Changing it here changes boot and menu.
constexpr uint8_t PAL_MAIN[3]   = { 242, 140, 40 };   // tangerine: text, borders, active cell
constexpr uint8_t PAL_DIM[3]    = { 64, 30, 8 };      // deep tangerine: inactive, scanlines
constexpr uint8_t PAL_ACCENT[3] = { 242, 222, 54 };   // lemon: failure / FORMAT / warning

struct Palette {
    uint16_t main, dim, accent, mid, fade1, fade2;
    uint16_t wht = 0xFFFF, blk = 0x0000;
};
extern Palette pal;

uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b);
uint16_t lerp565(uint16_t a, uint16_t b, uint8_t t /* 0..255 */);
void     uiInit(int w, int h);                         // palette + scale (once, in setup)

// ── cells with the top-right corner cut at 45° ──
int  cut();                                            // 9 px on large, 4 on compact
int  cellRowW(int r, int w);
void cellFill(Adafruit_GFX& g, int x, int y, int w, int h, uint16_t c);
void cellOutline(Adafruit_GFX& g, int x, int y, int w, int h, uint16_t c);
void cellClear(Adafruit_GFX& g, int x, int y, int w, int h);

// ── text (size already scaled by the caller, with TS()) ──
void textAt(Adafruit_GFX& g, const char* s, int x, int y, uint8_t size, uint16_t c);
void textCentered(Adafruit_GFX& g, const char* s, int x, int y, int w, uint8_t size, uint16_t c);
void textRight(Adafruit_GFX& g, const char* s, int xRight, int y, uint8_t size, uint16_t c);
// largest text size that makes s fit in w px (between 1 and maxSize)
uint8_t textFit(const char* s, int w, uint8_t maxSize);

// ── parametric NXO logo (same shape as the boot) ──
bool logoInLetter(char L, int lx, int ly, int lw, int lh, int st);
void drawLogo(Adafruit_GFX& g, int x, int y, int lw, int lh, int st, int gap, uint16_t c, bool scan);
int  logoWidth(int lw, int gap);

// standard menu header: small logo + title on the right + divider
void drawHeader(Adafruit_GFX& g, const char* title, uint16_t titleColor = 0);
int  headerH();                                        // height taken by the header

} // namespace nxo
