#include "nxo_capture.h"
#include "nxo_ui.h"
#include "nxo_menu.h"
#include <string.h>
#include <Arduino.h>

namespace nxo {

static const uint16_t* capFrame = nullptr;
static int capW = 0, capH = 0, capX0 = 0;
static int capRows = 0;                       // rows already revealed (positive)
static uint16_t lineBuf[320];
static uint16_t lut[64];                      // luma → negative color (big-endian)
static int capBar = -1;                       // row where the bar is (-1 = no bar)

// 0..63 luma of a big-endian RGB565 pixel
static inline int luma6(uint16_t be) {
    uint16_t v = __builtin_bswap16(be);
    int r = v >> 11, g = (v >> 5) & 63, b = v & 31;
    return (r * 38 + g * 37 + b * 14) >> 6;   // weights ≈ .3/.59/.11 with R and B at 6-bit scale
}

static void drawBand(Adafruit_GFX& g, int rows, const char* tag) {
    int y = vfVisibleH();
    g.fillRect(0, y, SCREEN_W, SCREEN_H - y, pal.blk);
    char l[12]; snprintf(l, sizeof(l), "LINE %03d", rows);
    textAt(g, l, U(12), y + U(6), 1, pal.mid);
    if (tag && *tag) textRight(g, tag, SCREEN_W - U(12), y + U(6), 1, pal.mid);
}

// ── Shutter: lock-on reticle animated from a task on core 0 ──────────────────────────
// The main thread is blocked in initCamera / fb_get; the task draws on its own at 20 fps and only reads the phase.
// Rule: while the task runs, nobody else touches the panel. capWaitStop() stops it and waits before continuing.
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>

static Adafruit_SPITFT* wTft = nullptr;
static TaskHandle_t     wTask = nullptr;
static volatile bool    wRun = false, wDone = true;
static volatile int     wPhase = 0;                  // accumulated phase changes → closing corners
static volatile bool    wShot = false;               // "SHOT": lock-on (white, collapse to a point)
static char             wTag[12] = "";
static portMUX_TYPE     wMux = portMUX_INITIALIZER_UNLOCKED;

static int wcx() { return SCREEN_W / 2; }
static int wcy() { return SCREEN_H / 2; }              // centered on the whole panel: the shutter has no band
static void octPt(int r, int i, int& x, int& y) {
    float a = i * (float)(M_PI / 4) - (float)(M_PI / 8);
    x = wcx() + (int)lroundf(r * cosf(a)); y = wcy() + (int)lroundf(r * sinf(a));
}
static void octSide(Adafruit_GFX& g, int r, int i, uint16_t c) { int ax, ay, bx, by; octPt(r, i & 7, ax, ay); octPt(r, (i + 1) & 7, bx, by); g.drawLine(ax, ay, bx, by, c); }
static void oct(Adafruit_GFX& g, int r, uint16_t c) { for (int i = 0; i < 8; i++) octSide(g, r, i, c); }
static void brackets(Adafruit_GFX& g, int m, uint16_t c) {           // HUD corners at distance m from the center
    const int L = U(14), cx = wcx(), cy = wcy();
    for (int k = 0; k < 4; k++) {
        int sx = (k & 1) ? 1 : -1, sy = (k & 2) ? 1 : -1, x = cx + sx * m, y = cy + sy * m;
        g.drawFastHLine(sx < 0 ? x : x - L + 1, y, L, c); g.drawFastVLine(x, sy < 0 ? y : y - L + 1, L, c);
    }
}
static void wLabel(Adafruit_GFX& g) {
    char t[12]; portENTER_CRITICAL(&wMux); strncpy(t, wTag, sizeof(t)); portEXIT_CRITICAL(&wMux); t[11] = 0;
    int y = wcy() + U(66) + U(12);
    g.fillRect(wcx() - U(60), y, U(120), 10, pal.blk);
    textCentered(g, t, wcx() - U(60), y, U(120), 1, pal.mid);
}
static int bracketM(int ph) { return U(96) - (ph > 5 ? 5 : ph) * U(6); }

static void waitTask(void*) {
    Adafruit_SPITFT& g = *wTft;
    const int R1 = U(34), R2 = U(66);
    uint32_t t0 = millis(); int step = -1, lastPh = -1; bool locked = false; uint32_t lockAt = 0;
    g.fillRect(0, 0, SCREEN_W, SCREEN_H, pal.blk);
    oct(g, R1, pal.dim); oct(g, R2, pal.dim);
    while (wRun) {
        uint32_t ms = millis() - t0;
        int ph = wPhase;
        if (wShot && !locked) {                                       // lock-on: 3 cuts of 100 ms
            locked = true;
            brackets(g, bracketM(lastPh), pal.blk);
            oct(g, R1, pal.wht); oct(g, R2, pal.wht); brackets(g, U(80), pal.wht); wLabel(g);
            vTaskDelay(pdMS_TO_TICKS(100)); if (!wRun) break;
            g.fillRect(wcx() - U(100), wcy() - U(100), U(200), U(200), pal.blk);
            oct(g, R1, pal.wht); brackets(g, U(48), pal.wht);
            vTaskDelay(pdMS_TO_TICKS(100)); if (!wRun) break;
            g.fillRect(wcx() - U(100), wcy() - U(100), U(200), U(200), pal.blk);
            lockAt = millis();
        }
        if (locked) {                                                 // dot that pulses until the negative arrives
            bool on = ((millis() - lockAt) / 400) & 1;
            g.fillRect(wcx() - 3, wcy() - 3, 6, 6, on ? pal.main : pal.wht);
            vTaskDelay(pdMS_TO_TICKS(50)); continue;
        }
        int st = ms / 90;
        if (st != step) {                                             // sweep: 2 outer sides in main color, 1 inner side in white going the opposite way
            if (step >= 0) { octSide(g, R2, step, pal.dim); octSide(g, R2, step + 1, pal.dim); octSide(g, R1, 7 - (step & 7), pal.dim); }
            step = st;
            octSide(g, R2, st, pal.main); octSide(g, R2, st + 1, pal.main); octSide(g, R1, 7 - (st & 7), pal.wht);
        }
        if (ph != lastPh) {                                           // each phase: the corners close one step
            if (lastPh >= 0) brackets(g, bracketM(lastPh), pal.blk);
            brackets(g, bracketM(ph), pal.wht); wLabel(g); lastPh = ph;
        } else {
            int fr = ms / 50;
            if (fr % 8 == 0) brackets(g, bracketM(ph), pal.main); else if (fr % 8 == 4) brackets(g, bracketM(ph), pal.dim);
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    wDone = true;
    vTaskDelete(nullptr);
}

void capWaitStart(Adafruit_SPITFT& tft, const char* tag) {
    if (wRun) { capWaitPhase(tag); return; }
    wTft = &tft; wPhase = 0; wShot = false; wDone = false; wRun = true;
    portENTER_CRITICAL(&wMux); strncpy(wTag, tag ? tag : "", sizeof(wTag) - 1); wTag[sizeof(wTag) - 1] = 0; portEXIT_CRITICAL(&wMux);
    if (xTaskCreatePinnedToCore(waitTask, "capwait", 6144, nullptr, 1, &wTask, 0) != pdPASS) { wRun = false; wDone = true; wTask = nullptr; }
}

void capWaitPhase(const char* tag) {
    if (!wRun) return;
    portENTER_CRITICAL(&wMux); strncpy(wTag, tag ? tag : "", sizeof(wTag) - 1); wTag[sizeof(wTag) - 1] = 0; portEXIT_CRITICAL(&wMux);
    wPhase = wPhase + 1;
    if (tag && strcmp(tag, "SHOT") == 0) wShot = true;
}

void capWaitStop() {
    if (!wRun && wDone) return;
    wRun = false;
    while (!wDone) delay(5);
    wTask = nullptr;
}

void capBegin(Adafruit_SPITFT& tft, const uint16_t* frame, int w, int h) {

    capFrame = frame; capW = w; capH = h; capRows = 0; capBar = -1;
    if (!frame || w <= 0 || w > 320 || h <= 0) {
        capFrame = nullptr;
        tft.fillRect(0, 0, SCREEN_W, vfVisibleH(), pal.blk);
        drawBand(tft, 0, nullptr);
        return;
    }
    capX0 = (SCREEN_W - w) / 2;

    // Tonal negative: inverted luma, stretched between the 2nd and 98th percentiles of the frame, over a ramp
    // of 64 levels in the palette (black → dim → main → white). One LUT per capture, one lookup per pixel.
    uint32_t hist[64] = {0};
    const size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) hist[luma6(frame[i])]++;
    int lo = 0, hi = 63; uint32_t acc = 0;
    for (lo = 0; lo < 63; lo++) { acc += hist[lo]; if (acc * 50 >= n) break; }
    acc = 0;
    for (hi = 63; hi > 0; hi--) { acc += hist[hi]; if (acc * 50 >= n) break; }
    if (hi - lo < 8) { lo = (lo + hi) / 2 - 4; hi = lo + 8; if (lo < 0) { lo = 0; hi = 8; } if (hi > 63) { hi = 63; lo = 55; } }
    for (int l = 0; l < 64; l++) {
        int s = constrain((l - lo) * 63 / (hi - lo), 0, 63);
        int v = 63 - s;                                   // inverted
        uint16_t c = v < 21 ? lerp565(pal.blk, pal.dim, v * 255 / 21)
                   : v < 42 ? lerp565(pal.dim, pal.main, (v - 21) * 255 / 21)
                            : lerp565(pal.main, pal.wht, (v - 42) * 255 / 21);
        lut[l] = __builtin_bswap16(c);
    }

    if (capX0 > 0) { tft.fillRect(0, 0, capX0, h, pal.blk); tft.fillRect(capX0 + w, 0, SCREEN_W - capX0 - w, h, pal.blk); }
    tft.startWrite();
    tft.setAddrWindow(capX0, 0, w, h);
    for (int y = 0; y < h; y++) {
        const uint16_t* r = frame + (size_t)y * w;
        for (int x = 0; x < w; x++) lineBuf[x] = lut[luma6(r[x])];
        tft.writePixels(lineBuf, w, true, true);
    }
    tft.endWrite();
    drawBand(tft, 0, nullptr);
}

// paints rows [y0, y1) of the negative from the frame + LUT
static void negRows(Adafruit_SPITFT& tft, int y0, int y1) {
    if (y0 < 0) y0 = 0; if (y1 > capH) y1 = capH; if (y1 <= y0) return;
    tft.startWrite();
    tft.setAddrWindow(capX0, y0, capW, y1 - y0);
    for (int y = y0; y < y1; y++) {
        const uint16_t* r = capFrame + (size_t)y * capW;
        for (int x = 0; x < capW; x++) lineBuf[x] = lut[luma6(r[x])];
        tft.writePixels(lineBuf, capW, true, true);
    }
    tft.endWrite();
}
static void drawBar(Adafruit_SPITFT& tft, int x0, int w, int y) {   // 2 px white + 1 px main, head at y
    tft.fillRect(x0, y, w, 2, pal.wht);
    tft.fillRect(x0, y + 2, w, 1, pal.main);
}

void capStep(Adafruit_SPITFT& tft, int pct, const char* tag) {
    if (pct < 0) pct = 0; if (pct > 100) pct = 100;
    if (!capFrame) { drawBand(tft, 0, tag); return; }
    int y = (capH - 3) * pct / 100;                       // the bar sweeps over the negative, reveals nothing
    if (y > capRows) {
        if (capBar >= 0) negRows(tft, capBar, capBar + 3);   // restores the negative under the previous bar
        capRows = y; capBar = y;
        drawBar(tft, capX0, capW, y);
    }
    drawBand(tft, capRows, tag);
}

void capScan(Adafruit_SPITFT& tft, int totalMs, int steps) {
    if (steps < 1) steps = 1;
    for (int i = 1; i <= steps; i++) { capStep(tft, 100 * i / steps, nullptr); delay(totalMs / steps); }
}

void capEnd(Adafruit_SPITFT& tft) {
    capStep(tft, 100, nullptr);
    tft.fillRect(0, vfVisibleH(), SCREEN_W, SCREEN_H - vfVisibleH(), pal.blk);
}

void capReveal(Adafruit_SPITFT& tft, const uint16_t* img, int imgW, int imgH, int stepMs) {
    const int W = SCREEN_W, H = SCREEN_H, STEP = 20;
    if (capBar >= 0) { negRows(tft, capBar, capBar + 3); capBar = -1; }
    tft.startWrite(); tft.setAddrWindow(0, 0, W, H); tft.endWrite();
    for (int top = H; top > 0; ) {
        int nt = top - STEP; if (nt < 0) nt = 0;
        tft.startWrite();
        tft.setAddrWindow(0, nt, W, top - nt);
        for (int y = nt; y < top; y++) {
            const uint16_t* row = img + (size_t)(y * imgH / H) * imgW;
            for (int x = 0; x < W; x++) lineBuf[x] = row[x * imgW / W];
            tft.writePixels(lineBuf, W, true, true);
        }
        tft.endWrite();
        top = nt;
        if (top >= 3) drawBar(tft, 0, W, top - 3);
        if (top > 0) delay(stepMs);
    }
    capFrame = nullptr;
}

} // namespace nxo
