#include "nxo_boot.h"
#include "nxo_ui.h"
#include <Arduino.h>

namespace nxo {

// ── title geometry (320x240 design units, scaled with U()) ──
static int LW, LH, GAP, ST, TW, TX, TY, DIVY, STEP;
static const int FRAME_MS = 50;                       // 20 fps
static const int TITLE_FRAME_MS = 25;                 // title frame (43 frames)
static const int FADE_TAIL_MS = 250, HOLD_MS = 300;   // closing: cell fades and final pause
static const int LH_MAX = 90;

// per-row span table: rowSpan[r] = {x0,len, ...} absolute; rowN[r] = pair count
static const int MAX_SPANS = 8;
static int16_t rowSpan[LH_MAX][MAX_SPANS * 2];
static uint8_t rowN[LH_MAX];
static uint16_t rowC[LH_MAX];                         // current color of each row (0 = black)
static int beamY = -1, maxRow = -1, jitterX = 0;
static int scanPeriod = 4;

static void initGeom() {
    LW = U(50); LH = U(90); GAP = U(14); ST = U(12);
    TW = 3 * LW + 2 * GAP;
    TX = (SCREEN_W - TW) / 2;
    TY = U(64);
    DIVY = U(172);
    STEP = 6 / DIV;                                   // rows per frame on each pass
    scanPeriod = 4 / DIV;
}

static void buildSpans() {
    static const char letters[3] = { 'N', 'X', 'O' };
    for (int r = 0; r < LH; r++) {
        int n = 0, run = -1;
        for (int x = 0; x <= TW; x++) {
            bool on = false;
            if (x < TW) {
                int idx = x / (LW + GAP), ox = x - idx * (LW + GAP);
                on = ox < LW && logoInLetter(letters[idx], ox, r, LW, LH, ST);
            }
            if (on && run < 0) run = x;
            else if (!on && run >= 0) {
                if (n < MAX_SPANS) { rowSpan[r][n * 2] = TX + run; rowSpan[r][n * 2 + 1] = x - run; n++; }
                run = -1;
            }
        }
        rowN[r] = n; rowC[r] = 0;
    }
}

static uint16_t scanColor(int r, uint16_t c) { return (r % scanPeriod == scanPeriod - 1) ? pal.dim : c; }

static void drawRow(Adafruit_GFX& g, int r, uint16_t c, int dx) {
    for (int i = 0; i < rowN[r]; i++) g.drawFastHLine(rowSpan[r][i * 2] + dx, TY + r, rowSpan[r][i * 2 + 1], c);
}
static void blankRow(Adafruit_GFX& g, int r) { g.fillRect(TX - U(4), TY + r, TW + U(8), 1, pal.blk); }
static void paintRow(Adafruit_GFX& g, int r, uint16_t c) { rowC[r] = c; drawRow(g, r, c, jitterX); if (r > maxRow) maxRow = r; }

static void moveBeam(Adafruit_GFX& g, int y) {
    int m = U(8), w = TW + U(16);
    if (beamY >= 0) {
        g.fillRect(TX - m, beamY, w, 1, pal.blk);
        int r = beamY - TY;
        if (r >= 0 && r < LH && rowC[r]) drawRow(g, r, rowC[r], jitterX);
    }
    beamY = y;
    if (y >= 0) g.drawFastHLine(TX - m, y, w, pal.main);
}

static void setJitter(Adafruit_GFX& g, int dx) {
    if (dx == jitterX) return;
    jitterX = dx;
    for (int r = 0; r <= maxRow; r++) {
        if (!rowC[r]) continue;
        blankRow(g, r);
        drawRow(g, r, rowC[r], dx);
    }
}

static void paintTitleFinal(Adafruit_GFX& g) {
    for (int q = 0; q < LH; q++) paintRow(g, q, scanColor(q, pal.wht));
}

// one title frame (n = 0..42), same as boot-D-core.js
static void titleFrame(Adafruit_GFX& g, int n, int& prevTop, int& prevBot) {
    const int cy = SCREEN_H / 2 - 1;
    if (n == 0) { g.fillCircle(SCREEN_W / 2, cy + 1, DIV == 1 ? 2 : 1, pal.main); return; }
    if (n <= 3) {
        if (n == 1) g.fillRect(SCREEN_W / 2 - U(4), cy - U(5), U(9) + 1, U(11) + 1, pal.blk);
        int w = (n == 1) ? U(40) : (n == 2) ? U(160) : SCREEN_W;
        g.fillRect((SCREEN_W - w) / 2, cy, w, 2, pal.main);
        return;
    }
    if (n <= 9) {
        int k = n - 3, off = (k < 6) ? k * U(20) : cy;
        if (prevTop >= 0) { g.fillRect(0, prevTop, SCREEN_W, 2, pal.blk); g.fillRect(0, prevBot, SCREEN_W, 2, pal.blk); }
        else g.fillRect(0, cy, SCREEN_W, 2, pal.blk);
        prevTop = cy - off; prevBot = cy + off;
        g.fillRect(0, prevTop, SCREEN_W, 2, pal.main);
        g.fillRect(0, prevBot, SCREEN_W, 2, pal.main);
        return;
    }
    if (n <= 37) {
        if (n == 10) {
            g.fillRect(0, prevTop, SCREEN_W, 2, pal.blk);
            g.fillRect(0, prevBot, SCREEN_W, 2, pal.blk);
            g.drawRect(0, 0, SCREEN_W, SCREEN_H, pal.dim);
            g.drawFastHLine(U(10), DIVY, SCREEN_W - U(20), pal.dim);
        }
        if (jitterX != 0) setJitter(g, 0);
        int last = -1, r;
        if (n <= 17)      { for (int i = 0; i < STEP; i++)     { r = ((n - 10) * STEP + i) * 2;     if (r < LH) { paintRow(g, r, pal.dim);  last = r; } } }
        else if (n <= 25) { for (int i = 0; i < STEP; i++)     { r = ((n - 18) * STEP + i) * 2 + 1; if (r < LH) { paintRow(g, r, pal.main); last = r; } } }
        else              { for (int i = 0; i < STEP + 2; i++) { r = (n - 26) * (STEP + 2) + i;     if (r < LH) { paintRow(g, r, scanColor(r, pal.main)); last = r; } } }
        int by = (last >= 0 && n < 37) ? TY + min(last + 2, LH + 3) : -1;
        moveBeam(g, by);
        if ((n - 10) % 8 == 6) setJitter(g, 2);
        return;
    }
    if (n == 38) {
        moveBeam(g, -1);
        if (jitterX != 0) setJitter(g, 0);
        g.drawRect(0, 0, SCREEN_W, SCREEN_H, pal.blk);
        paintTitleFinal(g);
        return;
    }
    if (n <= 42) {
        int lw = (n - 38) * U(76); if (lw > SCREEN_W - U(20)) lw = SCREEN_W - U(20);
        g.drawFastHLine((SCREEN_W - lw) / 2, DIVY, lw, pal.main);
    }
}

void bootTitle(Adafruit_GFX& g) {
    initGeom();
    buildSpans();
    beamY = -1; maxRow = -1; jitterX = 0;
    int prevTop = -1, prevBot = -1;
    g.fillScreen(pal.blk);
    uint32_t t0 = millis();
    for (int n = 0; n <= 42; n++) {
        titleFrame(g, n, prevTop, prevBot);
        uint32_t due = t0 + (uint32_t)(n + 1) * TITLE_FRAME_MS;
        while ((int32_t)(millis() - due) < 0) delay(1);
    }
}

// ── check cells (boot-D6-cells) ──
static const char* NAMES[CHK_COUNT] = { "CAM", "MEM", "SD", "WIFI" };
static uint32_t resolvedAt[CHK_COUNT];
static bool     done[CHK_COUNT], okFlag[CHK_COUNT];
static uint8_t  fadeLvl[CHK_COUNT];

static int cellW() { return U(70); }
static int cellH() { return U(46); }
static int cellY() { return U(182); }
static int cellX(int k) {
    int w = cellW(), gap = U(4) < 2 ? 2 : U(4);
    int total = CHK_COUNT * w + (CHK_COUNT - 1) * gap;
    return (SCREEN_W - total) / 2 + k * (w + gap);
}
static uint16_t fadeColor(int lvl) { return lvl == 0 ? pal.main : lvl == 1 ? pal.fade1 : lvl == 2 ? pal.fade2 : pal.dim; }

// mode 0 = outline, 1 = inverted
static void drawCell(Adafruit_GFX& g, int k, int mode, uint16_t c) {
    int x = cellX(k), w = cellW(), h = cellH(), y = cellY();
    bool fail = done[k] && !okFlag[k];
    g.fillRect(x, y, w, h, pal.blk);
    if (mode == 1) cellFill(g, x, y, w, h, c); else cellOutline(g, x, y, w, h, c);
    uint8_t ns = TS(2);
    if ((int)strlen(NAMES[k]) * 6 * ns > w - 4) ns = 1;
    textCentered(g, NAMES[k], x, y + (fail ? U(10) : (h - 7 * ns) / 2), w, ns, mode == 1 ? pal.blk : c);
    if (fail) textCentered(g, "NONE", x, y + h - U(15), w, 1, c);
}

void bootCellsInit(Adafruit_GFX& g) {
    for (int k = 0; k < CHK_COUNT; k++) { done[k] = false; okFlag[k] = false; fadeLvl[k] = 0; resolvedAt[k] = 0; drawCell(g, k, 0, pal.dim); }
}

void bootTick(Adafruit_GFX& g) {
    uint32_t now = millis();
    for (int k = 0; k < CHK_COUNT; k++) {
        if (!done[k] || !okFlag[k] || fadeLvl[k] >= 3) continue;
        uint32_t e = now - resolvedAt[k];
        uint8_t lvl = e >= 250 ? 3 : e >= 175 ? 2 : e >= 100 ? 1 : 0;
        if (lvl != fadeLvl[k]) { fadeLvl[k] = lvl; drawCell(g, k, 1, fadeColor(lvl)); }
    }
}

static uint32_t checkStart = 0;

void bootCheckBegin(Adafruit_GFX& g, int k) {
    checkStart = millis();
    drawCell(g, k, 0, pal.main);
}

void bootCheckEnd(Adafruit_GFX& g, int k, bool ok, uint32_t minMs) {
    // border pulses until the minimum time has elapsed
    bool bright = true; uint32_t lastBlink = millis();
    while (millis() - checkStart < minMs) {
        if (millis() - lastBlink >= 100) { lastBlink = millis(); bright = !bright; drawCell(g, k, 0, bright ? pal.main : pal.dim); }
        bootTick(g);
        delay(10);
    }
    done[k] = true; okFlag[k] = ok; fadeLvl[k] = 0;
    if (ok) {
        drawCell(g, k, 1, pal.wht);        // 1-frame flash
        delay(FRAME_MS);
        drawCell(g, k, 1, pal.main);
    } else {
        drawCell(g, k, 0, pal.wht);
        delay(FRAME_MS);
        drawCell(g, k, 0, pal.accent);
    }
    resolvedAt[k] = millis();
}

void bootFinish(Adafruit_GFX& g) {
    // let the fades finish (max. 250 ms after the last resolution)
    uint32_t t0 = millis();
    while (millis() - t0 < FADE_TAIL_MS) { bootTick(g); delay(10); }
    // tube "refresh": 1 black frame, back to white
    g.fillRect(TX - U(4), TY, TW + U(8), LH, pal.blk);
    delay(FRAME_MS);
    for (int q = 0; q < LH; q++) drawRow(g, q, scanColor(q, pal.wht), 0);
    delay(FRAME_MS);
    delay(HOLD_MS);
}

} // namespace nxo
