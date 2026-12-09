// nxo_menu.h — M2 menu "cell tabs + large value" and viewfinder HUD.
// Controls on the EC11 encoder:
//   turn   = move (tab, option, cursor)       short click = enter / confirm / toggle
//   long click = go back one level (panel -> tabs -> viewfinder)
// This module ONLY draws. State and actions live in main.cpp (struct MenuModel).
#pragma once
#include <Adafruit_GFX.h>

namespace nxo {

enum Tab : uint8_t { T_FX = 0, T_SET, T_GAL, T_EXIT, N_TABS };

constexpr int FX_N    = 6;          // PIXEL SORT, CHROMA AB, SATURATE, 8-BIT, NOIR, INVERT
constexpr int FX_ROWS = FX_N + 1;   // + INTENSITY row
constexpr int FX_VIS  = 4;          // rows visible at a time (large text): the list scrolls
constexpr int SET_N   = 4;          // LONG EXP, TIMER, HD, BRIGHTNESS

extern const char* SECS[4];         // OFF 3S 5S 10S
extern const char* FX_NAMES[FX_N];
extern const char* FX_LEVELS[4];    // AUTO LOW MED HIGH

struct MenuModel {
    uint8_t     expIdx = 0, tmrIdx = 0;   // index into SECS
    uint8_t     fx[FX_N] = { 1, 1, 1, 0, 0, 0 };   // 0 = OFF; row 0 (PIXEL SORT) uses SORT_NAMES
    uint8_t     fxLevel = 0;
    uint8_t     bright = 180;             // 0..255
    bool        hd = false;               // HD setting of the menu
    bool        hdOn = false;             // HD applies in the viewfinder (long exposure overrides it)
    const char* wifiStatus = "OFFLINE";   // network status in the GALLERY panel (AP MODE / OFFLINE)
    uint8_t     fxSel = 0, setSel = 0;    // cursors
    uint8_t     fxTop = 0;                // first visible FX row (window of FX_VIS rows)
    uint8_t     galSel = 0;               // GALLERY: 0 = VIEW PHOTOS, 1 = WIFI QR
};

// full menu screen (header + tabs + panel)
void menuDrawAll(Adafruit_GFX& g, const MenuModel& m, uint8_t tab, bool focus);
// only the two affected tabs
void menuDrawTabs(Adafruit_GFX& g, uint8_t prev, uint8_t tab);
// full panel of a tab. focus = white border (the dial acts inside the panel)
void menuDrawPanel(Adafruit_GFX& g, const MenuModel& m, uint8_t tab, bool focus);
// only the panel border (when entering/leaving focus)
void menuDrawFocus(Adafruit_GFX& g, uint8_t tab, bool focus);
// moves the window if the cursor left it (that's why the model is not const)
void menuDrawFxRows(Adafruit_GFX& g, MenuModel& m, uint8_t prevSel, bool focus);
void menuDrawSetRows(Adafruit_GFX& g, const MenuModel& m, uint8_t prevSel, bool focus);
void menuDrawGalRows(Adafruit_GFX& g, const MenuModel& m, bool focus);

// ── viewfinder ──
int  vfVisibleH();                  // visible image rows; the status line goes below
void vfDrawHud(Adafruit_GFX& g);    // corners + cross (over the image, every frame)
// bottom status line: only what's active. wifiShort: nullptr = nothing
void vfDrawStatus(Adafruit_GFX& g, const MenuModel& m, const char* wifiShort);
void vfDrawEv(Adafruit_GFX& g, int ev);   // the viewfinder shows it only when ev != 0

// ── simple screens with the same aesthetic ──
// header + a large centered message (+ optional small second line)
void screenMessage(Adafruit_GFX& g, const char* title, const char* big, const char* small, uint16_t color);

} // namespace nxo
