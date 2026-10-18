// nxo_boot.h — NXO boot animation: CRT turning on, interlaced title,
// divider and 4 check cells (CAM / MEM / SD / WIFI). Port of boot-D-core.js + boot-D6-cells.html.
//
// Usage in setup():
//   nxo::bootTitle(tft);                    // ~2.1 s
//   nxo::bootCellsInit(tft);
//   nxo::bootCheckBegin(tft, nxo::CHK_CAM);  bool ok = initCamera(...);  nxo::bootCheckEnd(tft, nxo::CHK_CAM, ok);
//   ... (MEM, SD, WIFI)
//   nxo::bootFinish(tft);
#pragma once
#include <Adafruit_GFX.h>

namespace nxo {

enum BootCheck { CHK_CAM = 0, CHK_MEM = 1, CHK_SD = 2, CHK_WIFI = 3, CHK_COUNT = 4 };

void bootTitle(Adafruit_GFX& g);
void bootCellsInit(Adafruit_GFX& g);
void bootCheckBegin(Adafruit_GFX& g, int k);
void bootCheckEnd(Adafruit_GFX& g, int k, bool ok, uint32_t minMs = 200);
void bootTick(Adafruit_GFX& g);                       // fades cells already resolved (call while waiting)
void bootFinish(Adafruit_GFX& g);                     // remaining fades + tube "refresh" + pause

} // namespace nxo
