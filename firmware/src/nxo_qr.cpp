#include "nxo_qr.h"
#include "nxo_ui.h"
#include "qrcode.h"

namespace nxo {

// esp_qrcode_generate does not pass context to the draw callback.
static Adafruit_GFX* s_g = nullptr;
static int  s_x, s_y, s_side;
static bool s_ok;

static void drawModules(esp_qrcode_handle_t qr) {
    const int n     = esp_qrcode_get_size(qr);
    const int quiet = 4;                        // white margin required by the standard: on a black background readers need it
    const int px    = s_side / (n + 2 * quiet);
    if (px < 2) return;
    const int full = px * (n + 2 * quiet);
    const int x0 = s_x + (s_side - full) / 2, y0 = s_y + (s_side - full) / 2;
    s_g->fillRect(x0, y0, full, full, pal.wht);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (esp_qrcode_get_module(qr, x, y))
                s_g->fillRect(x0 + (x + quiet) * px, y0 + (y + quiet) * px, px, px, pal.blk);
    s_ok = true;
}

bool drawQR(Adafruit_GFX& g, const char* text, int x, int y, int side) {
    s_g = &g; s_x = x; s_y = y; s_side = side; s_ok = false;
    esp_qrcode_config_t cfg = { drawModules, 6, ESP_QRCODE_ECC_MED };
    return esp_qrcode_generate(&cfg, text) == ESP_OK && s_ok;
}

} // namespace nxo
