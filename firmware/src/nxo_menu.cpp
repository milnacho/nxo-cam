#include "nxo_menu.h"
#include "nxo_ui.h"
#include "nxo_fx.h"
#include <Arduino.h>
#include <string.h>
#include <stdio.h>

namespace nxo {

const char* SECS[4]         = { "OFF", "3S", "5S", "10S" };
const char* FX_NAMES[FX_N]  = { "PIXEL SORT", "CHROMA AB", "SATURATE", "8-BIT", "NOIR", "INVERT" };
const char* FX_LEVELS[4]    = { "AUTO", "LOW", "MED", "HIGH" };

static const char* LABEL[N_TABS]  = { "EFFECTS", "SETTINGS", "GALLERY", "EXIT" };
static const char* SHORT[N_TABS]  = { "FX", "SET", "GAL", "EXIT" };
static const char* SHORT2[N_TABS] = { "FX", "ST", "GL", "EX" };   // compact panel

// ── geometry in design units (320x240); U() scales it to the real panel ──
static int tbW()  { return U(40); }
static int tbH()  { return U(22); }
static int tbY()  { return U(42); }
static int tbG()  { return U(3) < 2 ? 2 : U(3); }
static int tbX(int k) {
    int total = N_TABS * tbW() + (N_TABS - 1) * tbG();
    return (SCREEN_W - total) / 2 + k * (tbW() + tbG());
}
static int px()   { return U(12); }
static int py()   { return U(72); }
static int pw()   { return SCREEN_W - 2 * U(12); }
static int ph()   { return U(160); }
static int fxrY() { return U(100); }
static int fxrH() { return U(26); }                 // size-2 text: readable on the 2" panel
static int fxrG() { return U(4) < 1 ? 1 : U(4); }
static int rowX() { return px() + U(10); }
static int rowW() { return pw() - U(20); }

static uint16_t panelColor(int tab, bool focus) { return focus ? pal.wht : pal.main; }

static void drawTab(Adafruit_GFX& g, int k, bool sel) {
    int x = tbX(k), w = tbW(), h = tbH();
    const char* s = SHORT[k];
    if ((int)strlen(s) * 6 > w - 4) s = SHORT2[k];
    g.fillRect(x, tbY(), w, h, pal.blk);
    if (sel) cellFill(g, x, tbY(), w, h, pal.main);
    else     cellOutline(g, x, tbY(), w, h, pal.dim);
    textCentered(g, s, x, tbY() + (h - 7) / 2, w, 1, sel ? pal.blk : pal.mid);
}

void menuDrawTabs(Adafruit_GFX& g, uint8_t prev, uint8_t tab) {
    if (prev != tab) drawTab(g, prev, false);
    drawTab(g, tab, true);
}

static void drawName(Adafruit_GFX& g, int tab) {
    uint8_t s = textFit(LABEL[tab], pw() - U(20), TS(2));
    textAt(g, LABEL[tab], px() + U(10), py() + U(8), s, pal.main);
}

// ── EFFECTS ──
// Seven rows with large text don't fit in the panel: FX_VIS are visible at a time and a
// thin bar on the right marks where the window is.
static void drawFxScroll(Adafruit_GFX& g, const MenuModel& m) {
    int x = px() + pw() - U(6), y = fxrY(), h = FX_VIS * (fxrH() + fxrG()) - fxrG(), w = U(2) < 1 ? 1 : U(2);
    g.fillRect(x, y, w, h, pal.dim);
    int th = h * FX_VIS / FX_ROWS, ty = y + h * m.fxTop / FX_ROWS;
    g.fillRect(x, ty, w, th, pal.main);
}

// List row: on = filled, cur = cursor. Name on the left, value on the right.
static void drawListRow(Adafruit_GFX& g, int slot, int w, const char* name, const char* val, bool on, bool cur) {
    int x = rowX(), h = fxrH(), y = fxrY() + slot * (h + fxrG());
    g.fillRect(x, y, w, h, pal.blk);
    if (on) cellFill(g, x, y, w, h, pal.main);
    else    cellOutline(g, x, y, w, h, pal.dim);
    if (cur) {                                   // cursor = double white border
        cellOutline(g, x, y, w, h, pal.wht);
        if (h > 8) cellOutline(g, x + 2, y + 2, w - 4, h - 4, pal.wht);
    }
    uint16_t tc = on ? pal.blk : (cur ? pal.wht : pal.mid);
    uint8_t ts = TS(2);
    int ty = y + (h - 8 * ts) / 2;
    textAt(g, name, x + U(8), ty, ts, tc);
    textRight(g, val, x + w - U(10), ty, ts, tc);
}

static void drawFxRow(Adafruit_GFX& g, const MenuModel& m, int i, bool focus) {
    int slot = i - m.fxTop;
    if (slot < 0 || slot >= FX_VIS) return;
    bool on = (i < FX_N) && m.fx[i] != 0;
    const char* name = (i < FX_N) ? FX_NAMES[i] : "INTENSITY";
    const char* val  = (i >= FX_N) ? FX_LEVELS[m.fxLevel] : (i == 0 ? SORT_NAMES[m.fx[0] % SORT_MODES] : (on ? "ON" : "OFF"));
    drawListRow(g, slot, rowW() - U(8), name, val, on, focus && (i == m.fxSel));
}

static void drawFxAll(Adafruit_GFX& g, const MenuModel& m, bool focus) {
    g.fillRect(rowX(), fxrY(), rowW(), FX_VIS * (fxrH() + fxrG()), pal.blk);
    for (int i = 0; i < FX_ROWS; i++) drawFxRow(g, m, i, focus);
    drawFxScroll(g, m);
}

void menuDrawFxRows(Adafruit_GFX& g, MenuModel& m, uint8_t prevSel, bool focus) {
    uint8_t top = m.fxTop;
    if (m.fxSel < top) top = m.fxSel;
    else if (m.fxSel >= top + FX_VIS) top = m.fxSel - FX_VIS + 1;
    if (top != m.fxTop) { m.fxTop = top; drawFxAll(g, m, focus); return; }
    if (prevSel != m.fxSel) drawFxRow(g, m, prevSel, focus);
    drawFxRow(g, m, m.fxSel, focus);
}

// ── SETTINGS ──
static void drawSetRow(Adafruit_GFX& g, const MenuModel& m, int i, bool focus) {
    static const char* NAMES[SET_N] = { "LONG EXP", "TIMER", "HD", "BRIGHTNESS" };
    char buf[8];
    const char* val;
    bool on = false;
    if (i == 3) { snprintf(buf, sizeof(buf), "%d%%", (m.bright * 100 + 127) / 255); val = buf; }
    else if (i == 2) { val = m.hd ? "ON" : "OFF"; on = m.hd; }
    else { uint8_t k = i == 0 ? m.expIdx : m.tmrIdx; val = SECS[k]; on = k != 0; }
    drawListRow(g, i, rowW() - U(8), NAMES[i], val, on, focus && (i == m.setSel));   // same width as FX
}

void menuDrawSetRows(Adafruit_GFX& g, const MenuModel& m, uint8_t prevSel, bool focus) {
    if (prevSel != m.setSel) drawSetRow(g, m, prevSel, focus);
    drawSetRow(g, m, m.setSel, focus);
}

// ── GALLERY ──
static void drawGalStatus(Adafruit_GFX& g, const MenuModel& m) {
    textRight(g, m.wifiStatus, px() + pw() - U(10), py() + U(8), 1, pal.mid);
}

void menuDrawGalRows(Adafruit_GFX& g, const MenuModel& m, bool focus) {
    drawListRow(g, 0, rowW() - U(8), "VIEW PHOTOS", "", false, focus && m.galSel == 0);
    drawListRow(g, 1, rowW() - U(8), "WIFI", "QR", false, focus && m.galSel == 1);
}

// ── panel ──
void menuDrawFocus(Adafruit_GFX& g, uint8_t tab, bool focus) { cellOutline(g, px(), py(), pw(), ph(), panelColor(tab, focus)); }

void menuDrawPanel(Adafruit_GFX& g, const MenuModel& m, uint8_t tab, bool focus) {
    g.fillRect(px(), py(), pw(), ph(), pal.blk);
    menuDrawFocus(g, tab, focus);
    switch (tab) {
        case T_SET:
            drawName(g, tab);
            for (int i = 0; i < SET_N; i++) drawSetRow(g, m, i, focus);
            break;
        case T_FX:
            drawName(g, tab);
            drawFxAll(g, m, focus);
            break;
        case T_GAL:
            drawName(g, tab);
            drawGalStatus(g, m);
            menuDrawGalRows(g, m, focus);
            break;
        default:
            cellOutline(g, px() + U(48), py() + U(62), U(200), U(44), pal.main);
            textCentered(g, "BACK TO CAMERA", px(), py() + U(76), pw(), textFit("BACK TO CAMERA", U(200) - U(12), TS(2)), pal.main);
            break;
    }
}

void menuDrawAll(Adafruit_GFX& g, const MenuModel& m, uint8_t tab, bool focus) {
    g.fillScreen(pal.blk);
    drawHeader(g, "MENU");
    for (int k = 0; k < N_TABS; k++) drawTab(g, k, k == tab);
    menuDrawPanel(g, m, tab, focus);
}

// ── viewfinder ──
int vfVisibleH() { return SCREEN_H - U(18); }

void vfDrawHud(Adafruit_GFX& g) {
    const int m = U(14), mb = vfVisibleH() - U(12), L = U(22), cx = SCREEN_W / 2, cy = vfVisibleH() / 2;
    uint16_t c = pal.main;
    for (int i = 0; i < 2; i++) {
        g.drawFastHLine(m, m + i, L, c);                 g.drawFastVLine(m + i, m, L, c);
        g.drawFastHLine(SCREEN_W - m - L, m + i, L, c);  g.drawFastVLine(SCREEN_W - m - 1 - i, m, L, c);
        g.drawFastHLine(m, mb - i, L, c);                g.drawFastVLine(m + i, mb - L, L, c);
        g.drawFastHLine(SCREEN_W - m - L, mb - i, L, c); g.drawFastVLine(SCREEN_W - m - 1 - i, mb - L, L, c);
    }
    int h = U(12);
    g.drawFastHLine(cx - h, cy, 2 * h + 1, c);
    g.drawFastVLine(cx, cy - h, 2 * h + 1, c);
    g.fillRect(cx - 1, cy - 1, 3, 3, pal.blk);
}

void vfDrawStatus(Adafruit_GFX& g, const MenuModel& m, const char* wifiShort) {
    char s[64] = "";
    int n = 0;
    int fxc = 0; for (int i = 0; i < FX_N; i++) if (m.fx[i] != 0) fxc++;
    if (m.hdOn)   n += snprintf(s + n, sizeof(s) - n, "HD ");
    if (m.expIdx) n += snprintf(s + n, sizeof(s) - n, "EXP %s ", SECS[m.expIdx]);
    if (m.tmrIdx) n += snprintf(s + n, sizeof(s) - n, "TMR %s ", SECS[m.tmrIdx]);
    if (fxc)      n += snprintf(s + n, sizeof(s) - n, "FX %d ", fxc);
    if (wifiShort) n += snprintf(s + n, sizeof(s) - n, "%s", wifiShort);
    int y = vfVisibleH();
    g.fillRect(0, y, SCREEN_W, SCREEN_H - y, pal.blk);
    int lw = U(7) < 4 ? 4 : U(7), lh = U(11) < 7 ? 7 : U(11);
    drawLogo(g, U(12), y + (SCREEN_H - y - lh) / 2, lw, lh, 2, 2, pal.dim, false);
    textAt(g, s, U(12) + logoWidth(lw, 2) + U(8), y + (SCREEN_H - y - 7) / 2, 1, pal.mid);
}

static int atLeast(int v, int lo) { return v < lo ? lo : v; }

// EV ruler at the foot of the image: one tick per step from -3 to +3, the 0 framed and the step
// chosen as a filled block (white if it overexposes), with the value written on the right.
void vfDrawEv(Adafruit_GFX& g, int ev) {
    const int top = U(196), pitch = U(42), firstX = U(34);
    const int tall = atLeast(U(11), 7);
    const uint16_t hot = ev > 0 ? pal.wht : pal.main;
    g.fillRect(0, top - 1, SCREEN_W, tall + 3, pal.blk);
    for (int slot = 0; slot < 7; slot++) {
        const int stop = slot - 3, cx = firstX + slot * pitch;
        if (stop == ev)
            g.fillRect(cx - U(4), top, atLeast(U(9), 3), tall, hot);
        else if (stop == 0)
            g.drawRect(cx - U(3), top + 1, atLeast(U(7), 3), tall - 2, pal.mid);
        else
            g.drawFastVLine(cx, top + 2, tall - 4, pal.mid);
    }
    char label[5];
    snprintf(label, sizeof(label), "%s%d", ev > 0 ? "+" : "", ev);
    textRight(g, label, SCREEN_W - U(6), top + 2, 1, hot);
}

// ── simple screens ──
void screenMessage(Adafruit_GFX& g, const char* title, const char* big, const char* small, uint16_t color) {
    g.fillScreen(pal.blk);
    drawHeader(g, title, color);
    cellOutline(g, px(), py(), pw(), ph(), color);
    uint8_t size = textFit(big, pw() - U(20), TS(3));
    textCentered(g, big, px(), py() + (small ? U(50) : U(68)), pw(), size, pal.wht);
    if (small) {
        // second line: split in two if it doesn't fit in one
        int maxc = (pw() - U(16)) / 6, len = (int)strlen(small);
        if (len <= maxc) textCentered(g, small, px(), py() + U(96), pw(), 1, pal.mid);
        else {
            int cutp = maxc;
            for (int i = maxc; i > 4; i--) if (small[i] == ' ') { cutp = i; break; }
            char a[64], b[64];
            snprintf(a, sizeof(a), "%.*s", cutp, small);
            snprintf(b, sizeof(b), "%.*s", (int)sizeof(b) - 1, small + cutp + (small[cutp] == ' ' ? 1 : 0));
            textCentered(g, a, px(), py() + U(90), pw(), 1, pal.mid);
            textCentered(g, b, px(), py() + U(104), pw(), 1, pal.mid);
        }
    }
}

} // namespace nxo
