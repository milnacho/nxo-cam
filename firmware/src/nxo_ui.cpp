#include "nxo_ui.h"
#include <string.h>

namespace nxo {

Palette pal;
int SCREEN_W = 320, SCREEN_H = 240, DIV = 1;

uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

uint16_t lerp565(uint16_t a, uint16_t b, uint8_t t) {
    int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
    int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
    int r = ar + ((br - ar) * t + 127) / 255;
    int g = ag + ((bg - ag) * t + 127) / 255;
    int bl = ab + ((bb - ab) * t + 127) / 255;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

void uiInit(int w, int h) {
    SCREEN_W = w; SCREEN_H = h;
    DIV = (w >= 320) ? 1 : 2;
    pal.main   = rgb565(PAL_MAIN[0], PAL_MAIN[1], PAL_MAIN[2]);
    pal.dim    = rgb565(PAL_DIM[0], PAL_DIM[1], PAL_DIM[2]);
    pal.accent = rgb565(PAL_ACCENT[0], PAL_ACCENT[1], PAL_ACCENT[2]);
    pal.mid    = lerp565(pal.main, pal.dim, 128);
    pal.fade1  = lerp565(pal.main, pal.dim, 89);    // 0.35
    pal.fade2  = lerp565(pal.main, pal.dim, 179);   // 0.70
    pal.wht = 0xFFFF; pal.blk = 0x0000;
}

// ── cells ──
int cut() { return DIV == 1 ? 9 : 4; }
int cellRowW(int r, int w) { int C = cut(); return r < C ? w - (C - r) : w; }

void cellFill(Adafruit_GFX& g, int x, int y, int w, int h, uint16_t c) {
    for (int r = 0; r < h; r++) g.drawFastHLine(x, y + r, cellRowW(r, w), c);
}

void cellOutline(Adafruit_GFX& g, int x, int y, int w, int h, uint16_t c) {
    int C = cut();
    g.drawFastHLine(x, y, w - C, c);
    for (int r = 0; r < C; r++) g.drawPixel(x + cellRowW(r, w) - 1, y + r, c);
    g.drawFastVLine(x + w - 1, y + C, h - C, c);
    g.drawFastHLine(x, y + h - 1, w, c);
    g.drawFastVLine(x, y, h, c);
}

void cellClear(Adafruit_GFX& g, int x, int y, int w, int h) { g.fillRect(x, y, w, h, pal.blk); }

// ── text ──
void textAt(Adafruit_GFX& g, const char* s, int x, int y, uint8_t size, uint16_t c) {
    g.setTextSize(size); g.setTextColor(c); g.setCursor(x, y); g.print(s);
}
void textCentered(Adafruit_GFX& g, const char* s, int x, int y, int w, uint8_t size, uint16_t c) {
    int tw = (int)strlen(s) * 6 * size;
    textAt(g, s, x + ((w - tw) >> 1), y, size, c);
}
void textRight(Adafruit_GFX& g, const char* s, int xRight, int y, uint8_t size, uint16_t c) {
    int tw = (int)strlen(s) * 6 * size;
    textAt(g, s, xRight - tw, y, size, c);
}
uint8_t textFit(const char* s, int w, uint8_t maxSize) {
    int n = (int)strlen(s); if (n < 1) n = 1;
    for (uint8_t s2 = maxSize; s2 > 1; s2--) if (n * 6 * s2 <= w) return s2;
    return 1;
}

// ── logo ──
// Heavy, condensed stroke: N = 2 bars + diagonal band; X = 2 bands; O = octagonal ring.
bool logoInLetter(char L, int lx, int ly, int lw, int lh, int st) {
    if (lx < 0 || lx >= lw || ly < 0 || ly >= lh) return false;
    int D = lw - st, d;
    switch (L) {
        case 'N':
            if (lx < st || lx >= lw - st) return true;
            d = (ly * D) / (lh - 1);
            return lx >= d && lx < d + st;
        case 'X':
            d = (ly * D) / (lh - 1);
            if (lx >= d && lx < d + st) return true;
            d = D - d;
            return lx >= d && lx < d + st;
        default: {   // 'O'
            int C = (lw * 3 + 5) / 10;                       // round(lw*0.3)
            if (lx + ly < C || (lw - 1 - lx) + ly < C || lx + (lh - 1 - ly) < C || (lw - 1 - lx) + (lh - 1 - ly) < C) return false;
            int ix = lx - (st - 1), iy = ly - (st - 1), IW = lw - 2 * (st - 1), IH = lh - 2 * (st - 1);
            int C2 = (C * 55 + 50) / 100;                    // round(C*0.55)
            if (ix < 0 || iy < 0 || ix >= IW || iy >= IH) return true;
            return ix + iy < C2 || (IW - 1 - ix) + iy < C2 || ix + (IH - 1 - iy) < C2 || (IW - 1 - ix) + (IH - 1 - iy) < C2;
        }
    }
}

void drawLogo(Adafruit_GFX& g, int x, int y, int lw, int lh, int st, int gap, uint16_t c, bool scan) {
    static const char letters[3] = { 'N', 'X', 'O' };
    int period = 4 / DIV;                                    // scanline every 4 rows (2 in compact)
    for (int r = 0; r < lh; r++) {
        uint16_t col = (scan && (r % period) == period - 1) ? pal.dim : c;
        for (int L = 0; L < 3; L++) {
            int ox = x + L * (lw + gap), run = -1;
            for (int i = 0; i <= lw; i++) {
                bool on = i < lw && logoInLetter(letters[L], i, r, lw, lh, st);
                if (on && run < 0) run = i;
                else if (!on && run >= 0) { g.drawFastHLine(ox + run, y + r, i - run, col); run = -1; }
            }
        }
    }
}

int logoWidth(int lw, int gap) { return 3 * lw + 2 * gap; }

int headerH() { return U(34); }

void drawHeader(Adafruit_GFX& g, const char* title, uint16_t titleColor) {
    if (titleColor == 0) titleColor = pal.main;
    g.fillRect(0, 0, SCREEN_W, U(34), pal.blk);
    drawLogo(g, U(12), U(6), U(14), U(22), U(4) < 2 ? 2 : U(4), U(4) < 2 ? 2 : U(4), pal.main, true);
    textRight(g, title, SCREEN_W - U(12), U(9), TS(2), titleColor);
    g.drawFastHLine(U(10), U(32), SCREEN_W - U(20), pal.dim);
}

} // namespace nxo
