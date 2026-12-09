/*
 *   ███╗   ██╗██╗  ██╗ ██████╗
 *   ████╗  ██║╚██╗██╔╝██╔═══██╗
 *   ██╔██╗ ██║ ╚███╔╝ ██║   ██║
 *   ██║╚██╗██║ ██╔██╗ ██║   ██║
 *   ██║ ╚████║██╔╝ ██╗╚██████╔╝
 *   ╚═╝  ╚═══╝╚═╝  ╚═╝ ╚═════╝
 *
 *   NXO CAM — DIY camera with ESP32-S3
 */

#include <Arduino.h>
#include <JPEGDEC.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include "nxo_ui.h"
#include "nxo_boot.h"
#include "nxo_menu.h"
#include "nxo_capture.h"
#include "nxo_fx.h"
#include "nxo_qr.h"
#include "nxo_editor_page.h"
#include "nxo_longexp.h"
#include "nxo_gallery_page.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include "esp_camera.h"
#include "img_converters.h"
#include "SD_MMC.h"

DNSServer    dnsServer;
Preferences  uiPrefs;

// TFT
#define TFT_SCK  47
#define TFT_SDA  45
#define TFT_CS   43
#define TFT_DC   14
#define TFT_RST  21
// GPIO44 = U0RXD, free because Serial goes out over native USB (same as 43).
// The GMT020-06 module has its own driver (Q1 + 2k2 R): the pin only drives the
// transistor base, ~1.5 mA. Wired directly, no external transistor.
#define TFT_BL   44
#define BL_PWM_CH 4          // channel 0 is used by the camera's XCLK
uint8_t tftBrightness = 180; // 0-255, chosen in the menu and saved to NVS

// Idle power saving: dim first, then turn off. Only the light goes off;
// what's drawn stays on the panel, so nothing needs redrawing on wake.
static const unsigned long BL_DIM_MS = 20000;   // 20s without input -> dim
static const unsigned long BL_OFF_MS = 60000;   // 60s -> fully off
static const uint8_t       BL_DIM_PCT = 15;     // % of the chosen brightness when dimmed

// Controls
#define BTN_PIN  41           // shutter button
#define ENC_A     1           // encoder EC11
#define ENC_B     2
#define ENC_SW   42           // encoder push button

// RGB LED (WS2812 on GPIO48). With digitalWrite it ended up an arbitrary color
// (green) at full blast. Everything is scaled by LED_PCT so it doesn't dazzle.
#define LED_FLASH   48
static const uint8_t LED_PCT = 20;        // % global LED brightness

static void ledRGB(uint8_t r, uint8_t g, uint8_t b) {
    rgbLedWrite(LED_FLASH, r * LED_PCT / 100, g * LED_PCT / 100, b * LED_PCT / 100);
}
static void ledOff()   { rgbLedWrite(LED_FLASH, 0, 0, 0); }
// "Photo ready" signal: the LED doesn't light the scene, it only confirms at the end.
// Green if it was saved to the SD, red if it couldn't be saved.
static void ledDone(bool ok) {
    for (int i = 0; i < 2; i++) {
        ledRGB(ok ? 0 : 255, ok ? 255 : 0, 0);
        delay(70);
        ledOff();
        if (i == 0) delay(90);
    }
}

// SD (hardwired GOOUUU V1.3)
#define SD_CLK_PIN  39
#define SD_CMD_PIN  38
#define SD_D0_PIN   40

// Camera
#define PWDN_GPIO_NUM   -1
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM   15
#define SIOD_GPIO_NUM    4
#define SIOC_GPIO_NUM    5
#define Y9_GPIO_NUM     16
#define Y8_GPIO_NUM     17
#define Y7_GPIO_NUM     18
#define Y6_GPIO_NUM     12
#define Y5_GPIO_NUM     10
#define Y4_GPIO_NUM      8
#define Y3_GPIO_NUM      9
#define Y2_GPIO_NUM     11
#define VSYNC_GPIO_NUM   6
#define HREF_GPIO_NUM    7
#define PCLK_GPIO_NUM   13

// Last photo taken, in PSRAM: served by /photo and the editor even without an SD.
struct LastShot {
    uint8_t* jpg   = nullptr;
    size_t   len   = 0;
    bool     inRam = false;
};
static LastShot shot;
static int photoSeq = 0;   // number of the last PHOTO_NNNN.JPG used on the SD

static bool apOn = false;   // the NXO-CAM network is on

// ─── Screen backlight ────────────────────────────────────────────────────────
static unsigned long blLastActivity = 0;
static uint8_t       blCurrent      = 255;   // last value written to the PWM

static void blApply(uint8_t v) {
    if (v == blCurrent) return;              // avoids rewriting the PWM on every loop
    blCurrent = v;
    ledcWrite(TFT_BL, v);
}

// Any user input resets the countdown and brings the light back.
static void blNoteActivity() {
    blLastActivity = millis();
    blApply(tftBrightness);
}

static void blUpdate() {
    unsigned long idle = millis() - blLastActivity;
    if      (idle > BL_OFF_MS) blApply(0);
    else if (idle > BL_DIM_MS) blApply((uint16_t)tftBrightness * BL_DIM_PCT / 100);
    else                       blApply(tftBrightness);
}

static void blSave() {
    uiPrefs.begin("ui", false);
    uiPrefs.putUChar("bright", tftBrightness);
    uiPrefs.end();
}

static void blLoad() {
    uiPrefs.begin("ui", true);
    tftBrightness = uiPrefs.getUChar("bright", 180);
    uiPrefs.end();
    if (tftBrightness < 20) tftBrightness = 20;   // never leave the screen black
}
static bool sdMounted = false;

// What the dial drives: the viewfinder (EV), the tab row, the contents of a tab
// or the SD photo viewer.
enum UiMode : uint8_t { UI_VIEWFINDER, UI_TABS, UI_PANEL, UI_PHOTOS };

// The photo look (nxo_fx.h). Default: pixel sort alternating H/V,
// chromatic aberration and saturation. Saved to NVS on every menu change.
static nxo::FxSettings fx;
static void fxSave() {
    uiPrefs.begin("ui", false);
    uiPrefs.putBytes("fx", &fx, sizeof(fx));
    uiPrefs.end();
}
static void fxLoad() {
    uiPrefs.begin("ui", true);
    nxo::FxSettings tmp;
    if (uiPrefs.getBytesLength("fx") == sizeof(tmp) && uiPrefs.getBytes("fx", &tmp, sizeof(tmp)) == sizeof(tmp)) fx = tmp;
    uiPrefs.end();
    if (fx.sort >= nxo::SORT_MODES) fx.sort = nxo::SORT_H;
    if (fx.level > 3) fx.level = 0;
}
// Seconds for the menu's EXP and TIMER settings; 0 disables them.
static int  selfTimerSecs = 0;
static int  longExpSecs   = 0;
static UiMode   uiMode    = UI_VIEWFINDER;
static uint8_t  menuTab   = 0;          // active tab of the M2 menu
static nxo::MenuModel mm;               // menu drawing model (kept in sync by syncModel)
static bool     vfRepaint = true;       // the next viewfinder frame clears the panel first (coming from another screen)

// Viewfinder and photo at 2560x1920. Long exposure stacks XGA frames, so with it on
// the setting stays saved but doesn't apply.
static bool hdMode = false;
static bool hdActive() { return hdMode && longExpSecs == 0; }
// In HD the effects run at 1280x960 without the ×2 upscale: pixel measurements go ×2.5
// (1280/512) so the look keeps the same proportion as at 1024x768.
static const float HD_FX_SCALE = 2.5f;
static void hdSave() {
    uiPrefs.begin("ui", false);
    uiPrefs.putBool("hd", hdMode);
    uiPrefs.end();
}
static void hdLoad() {
    uiPrefs.begin("ui", true);
    hdMode = uiPrefs.getBool("hd", false);
    uiPrefs.end();
}
// ─── EC11 rotary encoder ───────────────────────────────────────────────────

static volatile int8_t encAccum   = 0;   // detents waiting to be consumed
static volatile int8_t encSubStep = 0;   // transitions within a detent
static volatile uint8_t encState  = 0;
// Only flagged when a detent completes, not on every transition: electrical
// noise from the long wires doesn't wake the screen on its own.
static volatile bool   encMoved   = false;

// Quadrature table decoding: ignores invalid transitions,
// which is how the EC11's mechanical bounce gets filtered.
static void IRAM_ATTR encoderISR() {
    static const int8_t TABLE[16] = {
         0, -1,  1,  0,
         1,  0,  0, -1,
        -1,  0,  0,  1,
         0,  1, -1,  0
    };
    uint8_t s = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
    if (s == (encState & 0x03)) return;
    encState = ((encState << 2) | s) & 0x0F;
    int8_t d = TABLE[encState];
    if (d == 0) return;
    encSubStep += d;
    if (encSubStep >= 4)       { if (encAccum <  8) encAccum++; encSubStep = 0; encMoved = true; }
    else if (encSubStep <= -4) { if (encAccum > -8) encAccum--; encSubStep = 0; encMoved = true; }
}

// Consumes one detent per call so each dial step is one movement.
// +1 / -1 depending on rotation direction, 0 if no steps are pending.
static inline int encStep() {
    noInterrupts();
    int8_t a = encAccum;
    if (a > 0) encAccum--; else if (a < 0) encAccum++;
    interrupts();
    return (a > 0) - (a < 0);
}

static int  evSteps = 0;   // EV chosen with the dial in the viewfinder, in whole steps between -3 and +3

// ─── Exposure ────────────────────────────────────────────────────────────────
// The viewfinder uses the OV5640's own AEC/AGC: it adjusts every frame, without jumps, and
// has a 50 Hz anti-banding filter. The software loop used before made
// 25 % steps every 1-3 s and looked like a brightness pulse.
//
// EV compensation doesn't switch the sensor to manual: it moves the AE's target
// luma windows (0x3A0F/0x3A10 stable, 0x3A1B/0x3A1E fast, 0x3A11/0x3A1F
// histogram) scaling them by 2^ev. That way the AE keeps metering the scene with the EV
// applied. The manual path was tried (read registers and scale): when dropping below
// an anti-flicker band (295 lines at 50 Hz) the sensor delivered black frames
// depending on the AE's previous state; with the windows that doesn't happen.
//
// sensorExp/sensorGain are still "the current exposure": they're read from the
// sensor registers every few frames. The photo and the FX in AUTO use them
// as before.
static int  sensorExp  = 600;   // sensor exposure in lines
static int  sensorGain = 15;    // sensor gain, in x (1..64)
static int  vfFrameNo  = 0;
static const int AEC_MAX = 1200;
static const bool AWB_SIMPLE = true;   // false = driver's advanced AWB
static uint8_t awbGains[6];            // 0x3400-0x3405: AWB R/G/B gains at sleep
static bool    awbSaved = false;

// Mean luma of a big-endian RGB565 frame sampling 1 of every 32 pixels, on the scale of the
// unexpanded channels (Rec. 709 weights ×256 over 5/6/5 bits, max ~13,700). Diagnostics only.
static int frameLuma(const uint8_t* be565, int w, int h) {
    const int pixels = w * h, every = 32;
    if (pixels <= 0) return 0;
    uint32_t acc = 0, samples = 0;
    for (int p = 0; p < pixels; p += every, samples++) {
        const uint16_t v = (uint16_t)((be565[2 * p] << 8) | be565[2 * p + 1]);
        acc += 54u * (v >> 11) + 182u * ((v >> 5) & 0x3F) + 18u * (v & 0x1F);
    }
    return (int)(acc / samples);
}

// Reads the exposure and gain the sensor is using (auto or manual).
// Exposure: 0x3500-0x3502, 20 bits in 1/16 line. Gain: 0x350A-0x350B,
// 10 bits in 1/16 x (the driver writes gain*16-1, hence the +1).
// Only call without a framebuffer held: SCCB competes with the DMA.
static bool camReadExposure(int& aecLines, int& gainX) {
    sensor_t* s = esp_camera_sensor_get();
    if (!s) return false;
    int e = s->get_reg(s, 0x3500, 0xFFFFFF);
    int g = s->get_reg(s, 0x350A, 0xFFFF);
    if (e < 0 || g < 0) return false;
    aecLines = max(1, (e & 0xFFFFF) >> 4);
    gainX    = constrain(((g & 0x3FF) + 8) >> 4, 1, 64);   // rounding: the AE uses fractional gains
    return true;
}

// Default AE target windows (esp32-camera driver) scaled by 2^ev.
static void aeSetTargets(int ev) {
    sensor_t* s = esp_camera_sensor_get();
    if (!s) return;
    auto sc = [ev](int v) -> int {
        long x = ev >= 0 ? ((long)v << ev) : ((long)v >> (-ev));
        return (int)constrain(x, 2L, 255L);
    };
    int hi = sc(0x30), lo = sc(0x28);                 // stable range
    if (hi - lo < 4) lo = max(1, hi - 4);             // when saturating at the top, keep a window
    int fhi = max(sc(0x30), hi), flo = min(sc(0x26), lo);   // fast range wraps the stable one
    int hhi = max(sc(0x60), hi), hlo = min(sc(0x14), lo);   // histogram
    s->set_reg(s, 0x3A0F, 0xFF, hi);  s->set_reg(s, 0x3A10, 0xFF, lo);
    s->set_reg(s, 0x3A1B, 0xFF, fhi); s->set_reg(s, 0x3A1E, 0xFF, flo);
    s->set_reg(s, 0x3A11, 0xFF, hhi); s->set_reg(s, 0x3A1F, 0xFF, hlo);
}

// AE exposure ceiling. Without night mode the AE doesn't go past one frame (VTS)
// and in low light the image converges to black. With night mode (0x3A00 bit2)
// the sensor stretches the frame with extra lines up to 0x3A02/0x3A03 (60 Hz) and
// 0x3A14/0x3A15 (50 Hz): more light at the cost of fps, only when needed.
static const int AE_NIGHT_FRAMES = 4;
static void aeSetNightLimits() {
    sensor_t* s = esp_camera_sensor_get();
    if (!s) return;
    int vts = s->get_reg(s, 0x380E, 0xFFFF);
    if (vts <= 0) return;
    int maxExp = min(vts * AE_NIGHT_FRAMES, 0xFFFF);
    s->set_reg(s, 0x3A02, 0xFF, maxExp >> 8); s->set_reg(s, 0x3A03, 0xFF, maxExp & 0xFF);
    s->set_reg(s, 0x3A14, 0xFF, maxExp >> 8); s->set_reg(s, 0x3A15, 0xFF, maxExp & 0xFF);
    s->set_reg(s, 0x3A00, 0x04, 0x04);
}

// Longest exposure the AE uses without stretching the frame: max bands × lines per band,
// the smaller of 50 Hz (0x3A0E, 0x3A08/09) and 60 Hz (0x3A0D, 0x3A0A/0B). 0 = couldn't read.
static int aeBandCap(sensor_t* s) {
    int step50 = s->get_reg(s, 0x3A08, 0xFFFF), max50 = s->get_reg(s, 0x3A0E, 0xFF);
    int step60 = s->get_reg(s, 0x3A0A, 0xFFFF), max60 = s->get_reg(s, 0x3A0D, 0xFF);
    if (step50 <= 0 || max50 <= 0 || step60 <= 0 || max60 <= 0) return 0;
    return min((step50 & 0x3FF) * max50, (step60 & 0x3FF) * max60);
}

// Viewfinder exposure: sensor AEC/AGC always on + windows according to EV.
static void vfApplyExposure() {
    sensor_t* s = esp_camera_sensor_get();
    if (!s) return;
    s->set_exposure_ctrl(s, 1);
    s->set_gain_ctrl(s, 1);
    aeSetNightLimits();
    aeSetTargets(evSteps);
}

// ─── Serial diagnostics (USB CDC) ────────────────────────────────────────────
// One-letter commands to evaluate the viewfinder image without reflashing:
//   d        dumps the raw RGB565 frame: "[DUMP] w h aec gain luma awb" + bytes + "[END]"
//   l N      logs "[L] luma aec gain" for N frames (default 40)
//   s        state: current aec/gain, register readout, VTS
//   v EV     sets EV compensation (-3..3) as the dial would
//   w0/w1    AWB off / on
//   c/t/b/p VAL   contrast / saturation / brightness / sharpness (-3..3)
//   r0/r1    gamma (raw_gma)      n0/n1  lens correction (lenc)
//   m VAL    driver ae_level (-5..5)   q VAL  wb_mode (0..4)
//   Q VAL    sensor JPEG quality (0..63, lower = better) live and for the next inits
//   x REG    reads a register (hex)        y REG VAL  writes a register (hex)
//   P        takes a photo (like the trigger)   j  dumps the last JPEG: "[JPEG] len" + bytes
//   A        plays the capture animation (negative + develop) without taking a photo, ~4 s
void shoot();
static bool  dbgDumpReq    = false;
static bool  dbgPhotoReq   = false;
static bool dbgAnimReq  = false;   // A: plays the capture animation without taking a photo
static int  photoDiscards = 0;     // frames discarded before the photo: the viewfinder already runs in the photo mode,
                                   // so AE/AWB have converged. D N over serial to test.
// Sensor JPEG quality (0..63, lower = better), the same for viewfinder and photo: the photo is a
// viewfinder frame and quality doesn't change fps (measured: 5 fps from 12 to 2). Ceiling: the driver
// reserves width*height/5 per frame (157 KB at XGA) and drops those that don't fit, so
// fb_get times out after 4 s and the viewfinder crawls. Measured at XGA: 4 weighs x2.2 vs 12 and
// 3 already x3.3, which with a bright scene (51 KB at 12) exceeds the ceiling. camAdaptQuality raises to
// CAM_QUALITY_SAFE (x1.5) when frames get close to the ceiling and returns when there's headroom;
// the thresholds are calibrated for 4 (with a lower Q N over serial it oscillates).
static uint8_t       camQuality       = 4;
static const uint8_t CAM_QUALITY_SAFE = 8;
static uint8_t       camQualityNow    = camQuality;   // the one currently set on the sensor
static size_t        camFbCap         = 0;            // bytes per frame the driver reserved

// Call with the framebuffer already returned (SCCB outside the DMA window). len=0: the frame
// didn't fit (fb_get returned null).
static void camAdaptQuality(size_t len) {
    if (camQuality >= CAM_QUALITY_SAFE || !camFbCap) return;
    uint8_t want = camQualityNow;
    if (len == 0 || len > camFbCap * 7 / 10)                                    want = CAM_QUALITY_SAFE;
    else if (camQualityNow == CAM_QUALITY_SAFE && len < camFbCap * 3 / 10)      want = camQuality;
    if (want == camQualityNow) return;
    sensor_t* s = esp_camera_sensor_get();
    if (!s) return;
    s->set_quality(s, want);
    camQualityNow = want;
    Serial.printf("[Q] quality %d (frame %u B)\n", want, (unsigned)len);
}
static int   dbgLumaFrames = 0;
static bool  dbgAwb        = true;

static void dbgPrintState(int luma) {
    int a = -1, g = -1; camReadExposure(a, g);
    sensor_t* s = esp_camera_sensor_get();
    int vts = s ? s->get_reg(s, 0x380E, 0xFFFF) : -1;
    Serial.printf("[S] aec=%d gain=%d | sensor aec=%d gain=%d vts=%d | luma=%d awb=%d ev=%d\n",
                  sensorExp, sensorGain, a, g, vts, luma, dbgAwb, evSteps);
}

static void serialDebugPoll() {
    if (!Serial.available()) return;
    char line[24]; size_t n = 0;
    uint32_t t0 = millis();
    while (millis() - t0 < 50) {
        while (Serial.available()) {
            char c = Serial.read();
            if (c == '\n' || c == '\r') { t0 = 0; break; }
            if (n < sizeof(line) - 1) line[n++] = c;
        }
        if (t0 == 0) break;
    }
    line[n] = 0;
    if (!n) return;
    sensor_t* s = esp_camera_sensor_get();
    int v = atoi(line + 1);
    switch (line[0]) {
        case 'd': dbgDumpReq = true; break;
        case 'P': dbgPhotoReq = true; break;
        case 'A': dbgAnimReq = true; break;
        case 'D': photoDiscards = constrain(atoi(line + 1), 0, 30); Serial.printf("[D] discards=%d\n", photoDiscards); break;
        case 'j': if (shot.jpg && shot.len) {
                      Serial.printf("[JPEG] %u\n", (unsigned)shot.len); Serial.flush();
                      for (size_t off = 0; off < shot.len; off += 4096) {
                          size_t n = min((size_t)4096, shot.len - off), w = 0;
                          while (w < n) w += Serial.write(shot.jpg + off + w, n - w);
                      }
                      Serial.flush(); Serial.print("\n[END]\n");
                  } else Serial.println("[JPEG] 0");
                  break;
        case 'L': if (sdMounted) {
                      File root = SD_MMC.open("/");
                      for (File f = root.openNextFile(); f; f = root.openNextFile())
                          if (!f.isDirectory()) Serial.printf("[F] %s %u\n", f.name(), (unsigned)f.size());
                      root.close();
                  }
                  Serial.println("[LEND]");
                  break;
        case 'F': { File f = sdMounted ? SD_MMC.open(line + 1) : File();
                    if (!f || f.isDirectory()) { Serial.println("[FILE] 0"); break; }
                    Serial.printf("[FILE] %u\n", (unsigned)f.size()); Serial.flush();
                    uint8_t buf[2048];
                    for (size_t r; (r = f.read(buf, sizeof(buf))) > 0;)
                        for (size_t w = 0; w < r;) w += Serial.write(buf + w, r - w);
                    f.close();
                    Serial.flush(); Serial.print("\n[END]\n");
                    break; }
        case 'l': dbgLumaFrames = v > 0 ? v : 40; break;
        case 'v': evSteps = constrain(v, -3, 3); vfApplyExposure(); break;
        case 'w': dbgAwb = v != 0; if (s) { s->set_whitebal(s, dbgAwb); s->set_awb_gain(s, dbgAwb); } break;
        case 'c': if (s) s->set_contrast(s, constrain(v, -3, 3));   break;
        case 't': if (s) s->set_saturation(s, constrain(v, -4, 4)); break;
        case 'b': if (s) s->set_brightness(s, constrain(v, -3, 3)); break;
        case 'p': if (s) s->set_sharpness(s, constrain(v, -3, 3));  break;
        case 'r': if (s) s->set_raw_gma(s, v != 0);  break;
        case 'n': if (s) s->set_lenc(s, v != 0);     break;
        case 'm': if (s) s->set_ae_level(s, constrain(v, -5, 5)); break;
        case 'q': if (s) s->set_wb_mode(s, constrain(v, 0, 4));   break;
        case 'Q': camQuality = camQualityNow = (uint8_t)constrain(v, 0, 63); if (s) s->set_quality(s, camQuality);
                  Serial.printf("[Q] quality=%d\n", camQuality); break;
        case 'x': { int reg = (int)strtol(line + 1, nullptr, 16);
                    if (s) Serial.printf("[R] %04X = %02X\n", reg, s->get_reg(s, reg, 0xFF)); break; }
        case 'y': { char* e; int reg = (int)strtol(line + 1, &e, 16); int val = (int)strtol(e, nullptr, 16);
                    if (s) { s->set_reg(s, reg, 0xFF, val); Serial.printf("[W] %04X = %02X\n", reg, val); } break; }
        default: break;
    }
    dbgPrintState(-1);
}

static void serialDebugFrame(const uint8_t* buf, int w, int h, int luma) {
    if (dbgLumaFrames > 0) {
        dbgLumaFrames--;
        Serial.printf("[L] %d %d %d\n", luma, sensorExp, sensorGain);
    }
    if (!dbgDumpReq) return;
    dbgDumpReq = false;
    Serial.printf("[DUMP] %u %u %d %d %d %d\n", (unsigned)w, (unsigned)h, sensorExp, sensorGain, luma, dbgAwb);
    Serial.flush();
    const size_t CH = 4096, len = (size_t)w * h * 2;
    for (size_t off = 0; off < len; off += CH) {
        size_t n = min(CH, len - off);
        size_t sent = 0;
        while (sent < n) { sent += Serial.write(buf + off + sent, n - sent); }
    }
    Serial.flush();
    Serial.print("\n[END]\n");
}

SPIClass        tftSPI(FSPI);

// The UI (nxo_ui/nxo_boot/nxo_menu) draws straight into the panel pixels:
// it's already designed for 320x240, so there's no need for the scaling layer that
// adapted the old 160x128 interface.
Adafruit_ST7789 tft(&tftSPI, TFT_CS, TFT_DC, TFT_RST);
WebServer server(80);

// Adafruit_GFX canvas over the camera's big-endian RGB565 framebuffer. The
// coordinates are screen coordinates of the visible area; y0 is the frame row
// where the crop starts. Lets the HUD be drawn inside the frame.
class FbCanvas : public Adafruit_GFX {
public:
    FbCanvas() : Adafruit_GFX(320, 240) {}
    void attach(uint8_t* b, int frameW, int cropY0, int visW, int visH) {
        buf = b; bw = frameW; y0 = cropY0; _width = visW; _height = visH;
    }
    void drawPixel(int16_t x, int16_t y, uint16_t c) override {
        if (!buf || x < 0 || y < 0 || x >= _width || y >= _height) return;
        uint8_t* p = buf + ((size_t)(y + y0) * bw + x) * 2;
        p[0] = c >> 8; p[1] = c & 0xFF;
    }
    void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override {
        if (!buf || y < 0 || y >= _height) return;
        if (x < 0) { w += x; x = 0; }
        if (x + w > _width) w = _width - x;
        if (w <= 0) return;
        uint8_t* p = buf + ((size_t)(y + y0) * bw + x) * 2;
        uint8_t hi = c >> 8, lo = c & 0xFF;
        for (int i = 0; i < w; i++) { *p++ = hi; *p++ = lo; }
    }
    void drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override {
        if (!buf || x < 0 || x >= _width) return;
        if (y < 0) { h += y; y = 0; }
        if (y + h > _height) h = _height - y;
        if (h <= 0) return;
        uint8_t* p = buf + ((size_t)(y + y0) * bw + x) * 2;
        uint8_t hi = c >> 8, lo = c & 0xFF;
        for (int i = 0; i < h; i++, p += (size_t)bw * 2) { p[0] = hi; p[1] = lo; }
    }
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override {
        for (int i = 0; i < h; i++) drawFastHLine(x, y + i, w, c);
    }
private:
    uint8_t* buf = nullptr;
    int bw = 320, y0 = 0;
};
static FbCanvas fbCanvas;

// ─── Camera ───────────────────────────────────────────────────────────────────

// The sensor is only needed in the viewfinder. In the menu and preview it's off: stopping
// XCLK cuts most of the power draw and lowers thermal noise for the next photo.
static bool camAwake = false;

// Viewfinder mode. camFmt/camSize = mode the sensor was left in by the last init.
// It's the same as the photo's: when shooting there's no need to reinit the sensor or wait for it to converge.
static const pixformat_t VF_FMT = PIXFORMAT_JPEG;
static framesize_t vfSize() { return hdActive() ? FRAMESIZE_QSXGA : FRAMESIZE_XGA; }
static pixformat_t camFmt;
static framesize_t camSize;

bool initCamera(pixformat_t fmt, framesize_t size, uint8_t quality, uint8_t fbCount) {
    esp_camera_deinit();
    camAwake = false;
    camFmt = fmt; camSize = size;
    camera_config_t cfg = {};
    cfg.ledc_channel  = LEDC_CHANNEL_0;
    cfg.ledc_timer    = LEDC_TIMER_0;
    cfg.pin_d0        = Y2_GPIO_NUM;
    cfg.pin_d1        = Y3_GPIO_NUM;
    cfg.pin_d2        = Y4_GPIO_NUM;
    cfg.pin_d3        = Y5_GPIO_NUM;
    cfg.pin_d4        = Y6_GPIO_NUM;
    cfg.pin_d5        = Y7_GPIO_NUM;
    cfg.pin_d6        = Y8_GPIO_NUM;
    cfg.pin_d7        = Y9_GPIO_NUM;
    cfg.pin_xclk      = XCLK_GPIO_NUM;
    cfg.pin_pclk      = PCLK_GPIO_NUM;
    cfg.pin_vsync     = VSYNC_GPIO_NUM;
    cfg.pin_href      = HREF_GPIO_NUM;
    cfg.pin_sccb_sda  = SIOD_GPIO_NUM;
    cfg.pin_sccb_scl  = SIOC_GPIO_NUM;
    cfg.pin_pwdn      = PWDN_GPIO_NUM;
    cfg.pin_reset     = RESET_GPIO_NUM;

    // 10 MHz for everything. At 20 MHz the OV5640 overheats and, with the flex and the wires
    // on this board, XGA capture came out with color noise (purple/yellow dots).
    // The viewfinder already ran at 10 MHz and looked clean: unified on that value.
    cfg.xclk_freq_hz = 10000000;

    cfg.pixel_format = fmt;
    cfg.frame_size   = size;
    cfg.jpeg_quality = quality;
    cfg.fb_count     = fbCount;
    cfg.grab_mode    = CAMERA_GRAB_LATEST;
    cfg.fb_location  = CAMERA_FB_IN_PSRAM;
    if (esp_camera_init(&cfg) != ESP_OK) return false;
    camQualityNow = quality;
    camFbCap = (size_t)resolution[size].width * resolution[size].height / 5;
    delay(200);

    sensor_t* s = esp_camera_sensor_get();
    if (s) {
        static bool idLogged = false;
        if (!idLogged) {
            idLogged = true;
            Serial.printf("[CAM] sensor PID=0x%04X\n", s->id.PID);
        }
        // Orientation: with hmirror=1 the viewfinder came out mirrored horizontally.
        // It lives in initCamera, so it fixes both viewfinder and photo.
        s->set_hmirror(s, 0);
        s->set_vflip(s, 1);
        // brightness(1) lifted the blacks: the image looked washed out.
        s->set_gainceiling(s, GAINCEILING_128X);
        // Neutral chroma on the sensor: with +2 the green floor in the shadows already reached
        // the JPEG amplified and nxo_fx's black point couldn't remove it. Saturation
        // is applied by grade() after color correction.
        s->set_saturation(s, 0);
        // AWB always: without it the RGB565 comes out green (the Bayer has twice as many
        // green pixels and the default gains don't compensate for it).
        s->set_whitebal(s, dbgAwb);
        s->set_awb_gain(s, dbgAwb);
        s->set_wb_mode(s, 0);
        // "Simple" AWB (mid grey) instead of the driver's advanced one: measured on a
        // white wall, the advanced one left G/B=1.5 (green-yellow) and the simple one 1.05.
        if (AWB_SIMPLE) s->set_reg(s, 0x5183, 0x80, 0x80);

        // The sensor starts from scratch after every init (photo, and every return from the menu to
        // the viewfinder). AE and AWB are seeded with the last measurement so the first half second
        // doesn't look green and blown out while they converge.
        // Exposure stays below the band cap: seeded at the cap or above, the AE
        // switches to night mode and climbs to the multi-frame ceiling even with plenty of light. In HD those
        // blown-out frames don't fit in the JPEG buffer and the viewfinder is left without an image.
        int cap = aeBandCap(s);
        s->set_aec_value(s, cap > 1 ? min(sensorExp, cap - 1) : sensorExp);
        s->set_agc_gain(s, sensorGain);
        if (awbSaved) for (int i = 0; i < 6; i++) s->set_reg(s, 0x3400 + i, 0xFF, awbGains[i]);
        vfApplyExposure();   // sensor AEC/AGC + windows according to EV, in viewfinder and photo
    }
    camAwake = true;
    return true;
}

// Turns the sensor off. Safe only if the framebuffer was already returned with
// esp_camera_fb_return(): deinit frees that memory.
static void camSleep() {
    if (!camAwake) return;

    // 1) OV5640: software standby (SYSTEM CTRL0, reg 0x3008 bit6). PWDN
    //    isn't wired on this board (-1), so this is the only way to
    //    power down the analog part — which keeps drawing current even with the clock
    //    stopped. It goes BEFORE deinit: deinit takes down the SCCB bus and after that
    //    the sensor can't be written to.
    sensor_t* s = esp_camera_sensor_get();
    if (s && s->id.PID == 0x5640) {
        // save the AWB gains to seed the next init
        bool ok = true;
        for (int i = 0; i < 6 && ok; i++) { int v = s->get_reg(s, 0x3400 + i, 0xFF); if (v < 0) ok = false; else awbGains[i] = (uint8_t)v; }
        awbSaved = ok;
        s->set_reg(s, 0x3008, 0x40, 0x40);
        delay(10);
    }

    // Measured: deinit already stops XCLK on its own (ledc_stop returned
    // "LEDC is not initialized"). What lowers the temperature is the standby.
    esp_camera_deinit();
    pinMode(XCLK_GPIO_NUM, INPUT);

    camAwake = false;
    Serial.println("[CAM] sleep");
}

// Powers back up in viewfinder mode. Takes ~250ms, so it's only called when returning to the VF.
static bool camInVfMode() { return camAwake && camFmt == VF_FMT && camSize == vfSize(); }

// In HD the 5 MP frames don't fit in the driver's ceiling at camQuality: starting there makes the
// first fb_get time out (~4 s) until camAdaptQuality switches to CAM_QUALITY_SAFE.
static uint8_t vfStartQuality() { return hdActive() ? max(camQuality, CAM_QUALITY_SAFE) : camQuality; }

static bool camWake() {
    if (camInVfMode()) return true;
    Serial.println("[CAM] wake");
    return initCamera(VF_FMT, vfSize(), vfStartQuality(), 2);
}

// ─── Viewfinder / VF ─────────────────────────────────────────────────────────

static void syncModel();
static const char* wifiShort();

// Status line under the viewfinder image. Only the network can change it without going through the
// menu (it turns itself off when idle), so it's redrawn when that changes.
static void vfStatusRefresh() {
    static const char* lastW = (const char*)1;
    const char* w = wifiShort();
    if (w != lastW) { lastW = w; syncModel(); nxo::vfDrawStatus(tft, mm, w); }
}

// ─── Forward declarations ──────────────────────────────────────────────────────

static void webIndex();
static void webLastPhoto();
static void webGallery();
static void webEditor();
static void webSdFile();
static void handleEditUpload();
static void handleEditDone();
static void handlePhotoList();
static void handlePhotoDelete();
static void handlePhotoRotate();

// ─── Web server ───────────────────────────────────────────

// OS connectivity checks. The first time for each phone they're
// redirected to the gallery: the OS takes it for a captive portal and opens it by itself.
// Once seen, iOS gets "real internet" and stays on the network. Android gets no
// answer: it also checks over HTTPS, which the camera can't pass, and with only
// HTTP passing it marks it "limited connection" and routes traffic over mobile data; with
// neither, it treats it as a network without internet and offers to stay.
static const char* PORTAL_URL = "http://192.168.4.1/gallery?portal=1";
static IPAddress portalSeen[8];
static int portalSeenCount = 0;

static bool portalVisited() {
    const IPAddress ip = server.client().remoteIP();
    for (int i = 0; i < portalSeenCount; i++) if (portalSeen[i] == ip) return true;
    return false;
}

static void markPortalVisited() {
    if (portalVisited()) return;
    portalSeen[portalSeenCount % 8] = server.client().remoteIP();
    if (portalSeenCount < 8) portalSeenCount++;
}

static void redirectToPortal() {
    server.sendHeader("Location", PORTAL_URL);
    server.send(302, "text/html", "");
}

static void appleCheck() {
    if (!portalVisited()) { redirectToPortal(); return; }
    server.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
}

static void androidCheck() {
    if (!portalVisited()) { redirectToPortal(); return; }
    server.send(404, "text/plain", "not found");
}

static void serveConnectivityChecks() {
    server.on("/hotspot-detect.html",       appleCheck);         // iOS / macOS
    server.on("/library/test/success.html", appleCheck);
    server.on("/generate_204",              androidCheck);       // Android
    server.on("/gen_204",                   androidCheck);
    server.on("/connecttest.txt", [] { server.send(200, "text/plain", "Microsoft Connect Test"); });
    server.on("/ncsi.txt",        [] { server.send(200, "text/plain", "Microsoft NCSI"); });
}

// Routes the pages request (nxo_gallery_page.h, nxo_editor_page.h) and the connectivity
// checks; anything else falls through to webSdFile, which serves /sd/<photo>.
static void webStart() {
    struct Page { const char* uri; void (*fn)(); };
    static const Page pages[] = {
        { "/gallery",    webGallery },
        { "/editor",     webEditor },
        { "/photo",      webLastPhoto },
        { "/api/photos", handlePhotoList },
        { "/",           webIndex },
    };
    for (const Page& p : pages) server.on(p.uri, p.fn);
    server.on("/api/delete", HTTP_POST, handlePhotoDelete);
    server.on("/api/rotate", HTTP_POST, handlePhotoRotate);
    server.on("/upload-edit", HTTP_POST, handleEditDone, handleEditUpload);
    serveConnectivityChecks();
    server.onNotFound(webSdFile);
    server.begin();
    Serial.printf("http://%s\n", WiFi.softAPIP().toString().c_str());
}

// ─── SD ──────────────────────────────────────────────────────────────────────

// Next free photo number; 0 if there's no SD.
// From PHOTO_MAX on, it no longer checks whether the file exists.
static const int PHOTO_MAX = 9999;
static int nextPhotoNumber() {
    if (!sdMounted) return 0;
    for (int n = photoSeq + 1;; n++) {
        char path[32];
        snprintf(path, sizeof(path), "/PHOTO_%04d.JPG", n);
        if (n >= PHOTO_MAX || !SD_MMC.exists(path)) return photoSeq = n;
    }
}

// note goes in as a COM segment (FF FE) right after the SOI: any JPEG reader
// ignores it and exiftool / PIL show it.
static bool writeJpeg(const char* path, const uint8_t* buf, size_t len, const char* note) {
    File f = SD_MMC.open(path, FILE_WRITE);
    if (!f) return false;
    size_t noteLen = note ? strlen(note) : 0;
    bool ok;
    if (noteLen && len > 2 && buf[0] == 0xFF && buf[1] == 0xD8) {
        const uint8_t com[4] = { 0xFF, 0xFE, (uint8_t)((noteLen + 2) >> 8), (uint8_t)(noteLen + 2) };
        ok = f.write(buf, 2) == 2 && f.write(com, 4) == 4
          && f.write((const uint8_t*)note, noteLen) == noteLen && f.write(buf + 2, len - 2) == len - 2;
    } else {
        ok = f.write(buf, len) == len;
    }
    f.close();
    return ok;
}

// ─── FX intensity (0 = subtle, 1 = aggressive) ───────────────────────────────
// The menu's LOW / MED / HIGH are fixed values. AUTO derives it from how much light the
// sensor lacked: exposure and gain, each over its cap, mixed 35/65. Clamped so it's
// never off nor at maximum.
static const float FX_FIXED_LEVEL[3] = { 0.30f, 0.60f, 0.92f };
static const float FX_AUTO_EXP_W = 0.35f, FX_AUTO_GAIN_W = 0.65f;
static const float FX_AUTO_GAIN_TOP = 30.0f;
static const float FX_AUTO_MIN = 0.05f, FX_AUTO_MAX = 0.95f;

static float fxIntensity() {
    if (fx.level >= 1 && fx.level <= 3) return FX_FIXED_LEVEL[fx.level - 1];
    const float expUsed  = (float)sensorExp / (float)AEC_MAX;
    const float gainUsed = (float)sensorGain / FX_AUTO_GAIN_TOP;
    const float mix = expUsed * FX_AUTO_EXP_W + gainUsed * FX_AUTO_GAIN_W;
    return mix < FX_AUTO_MIN ? FX_AUTO_MIN : mix > FX_AUTO_MAX ? FX_AUTO_MAX : mix;
}

// ─── Capture ─────────────────────────────────────────────────────────────────

// Shutter button or encoder click: either one dismisses a blocking screen.
static bool exitPressed() { return digitalRead(BTN_PIN) == LOW || digitalRead(ENC_SW) == LOW; }
static void waitRelease() { while (exitPressed()) delay(10); }

// Exit of an error path: releases the reticle and turns the sensor off. The
// camWake() in the loop powers it back up in viewfinder mode, so the viewfinder config
// (RGB565/QVGA) lives in a single place.
static void abortCapture() {
    nxo::capWaitStop();
    camSleep();
    vfRepaint = true;
}

// Photo scaled to the panel (320x240 big-endian RGB565) for the negative and the develop.
static uint16_t* capBuf = nullptr;

// ─── JPEG preview on the TFT ────────────────────────────────────────────────────

static JPEGDEC  _jpeg;

// Full-screen preview: the JPEG is decoded downscaled (at most PV_W x PV_H)
// into a PSRAM buffer and then scaled to the panel's 320x240.
static const int PV_W = 320, PV_H = 240;
static uint16_t* _pvBuf = nullptr;
static int _pvW = 0, _pvH = 0;     // decoded size in _pvBuf

// JPEGDEC scale with the largest decoded width that doesn't exceed PV_W: decoding more
// only costs time, because it's then reduced to the panel. 1024 → 1/4, 2560 → 1/8.
static int jpegScaleFor(int width) {
    for (int s : { 0, JPEG_SCALE_HALF, JPEG_SCALE_QUARTER }) if (width / (s ? s : 1) <= PV_W) return s;
    return JPEG_SCALE_EIGHTH;
}

// Copies each decoded block to _pvBuf row by row, cropped to _pvW x _pvH (the JPEG
// may be rounded up to whole MCUs and spill past the edge).
static int pvBlockCb(JPEGDRAW* blk) {
    if (!_pvBuf) return 1;
    const int x0 = blk->x < 0 ? -blk->x : 0;
    const int x1 = min(blk->iWidth, _pvW - blk->x);
    if (x1 <= x0) return 1;
    for (int row = 0; row < blk->iHeight; row++) {
        const int y = blk->y + row;
        if (y < 0 || y >= _pvH) continue;
        memcpy(_pvBuf + y * _pvW + blk->x + x0, blk->pPixels + row * blk->iWidth + x0,
               (size_t)(x1 - x0) * sizeof(uint16_t));
    }
    return 1;
}

// Decodes buf into dst (PV_W x PV_H) at jpegScaleFor's scale and leaves the decoded size
// in w/h. BIG_ENDIAN on purpose: it's drawn with writePixels(..., bigEndian=true).
static bool pvDecode(const uint8_t* buf, size_t len, uint16_t* dst, int& w, int& h) {
    if (!_jpeg.openRAM((uint8_t*)buf, (int)len, pvBlockCb)) return false;
    const int s = jpegScaleFor(_jpeg.getWidth()), d = s ? s : 1;
    w = min(_jpeg.getWidth() / d, PV_W);
    h = min(_jpeg.getHeight() / d, PV_H);
    _pvBuf = dst; _pvW = w; _pvH = h;
    _jpeg.setPixelType(RGB565_BIG_ENDIAN);
    _jpeg.decode(0, 0, s);
    _jpeg.close();
    _pvBuf = nullptr;
    return true;
}

// Scales src (w x h) to dst (full panel) by nearest neighbor.
static void pvScaleToPanel(const uint16_t* src, int w, int h, uint16_t* dst) {
    const int W = nxo::SCREEN_W, H = nxo::SCREEN_H;
    for (int y = 0; y < H; y++) {
        const uint16_t* row = src + (size_t)(y * h / H) * w;
        uint16_t* out = dst + (size_t)y * W;
        for (int x = 0; x < W; x++) out[x] = row[x * w / W];
    }
}

// Viewfinder frame: the downscaled decoded JPEG (vfDec, without HUD) upscaled to the panel in vfFrame,
// where the HUD is then composited. Big-endian RGB565.
static uint16_t* vfDec   = nullptr;
static int       vfDecW  = 0, vfDecH = 0;
static uint16_t* vfFrame = nullptr;

static bool vfDecodeJpeg(const uint8_t* buf, size_t len) {
    if (!vfDec)   vfDec   = (uint16_t*)ps_malloc((size_t)PV_W * PV_H * 2);
    if (!vfFrame) vfFrame = (uint16_t*)ps_malloc((size_t)nxo::SCREEN_W * nxo::SCREEN_H * 2);
    if (!vfDec || !vfFrame) return false;
    if (!pvDecode(buf, len, vfDec, vfDecW, vfDecH)) return false;
    pvScaleToPanel(vfDec, vfDecW, vfDecH, vfFrame);
    return true;
}

static bool capEnsureBuf() {
    if (!capBuf) capBuf = (uint16_t*)ps_malloc((size_t)nxo::SCREEN_W * nxo::SCREEN_H * 2);
    return capBuf != nullptr;
}

// Capture animation timings (ms).
static const int CAP_HOLD_MS = 60, CAP_SCAN_MS = 225, CAP_GAP_MS = 40, CAP_REVEAL_STEP_MS = 15;

// Fills capBuf with the JPEG in buf. false = out of memory or broken JPEG.
static bool capPreviewFromJpeg(uint8_t* buf, size_t len) {
    uint16_t* dec = (uint16_t*)ps_malloc((size_t)PV_W * PV_H * 2);
    if (!dec) return false;
    memset(dec, 0, (size_t)PV_W * PV_H * 2);
    int w, h;
    bool ok = pvDecode(buf, len, dec, w, h) && capEnsureBuf();
    if (ok) pvScaleToPanel(dec, w, h, capBuf);
    free(dec);
    return ok;
}

// Fills capBuf with the last viewfinder frame, without HUD. In HD decompressing the photo's 5 MP
// for the preview would take longer than the whole animation; the frame is from an instant earlier.
static bool capPreviewFromVf() {
    if (!vfDec || !vfDecW || !capEnsureBuf()) return false;
    pvScaleToPanel(vfDec, vfDecW, vfDecH, capBuf);
    return true;
}

// Negative of capBuf, scan and develop.
static void capAnimate() {
    nxo::capBegin(tft, capBuf, nxo::SCREEN_W, nxo::vfVisibleH());
    delay(CAP_HOLD_MS);
    nxo::capScan(tft, CAP_SCAN_MS);
    nxo::capEnd(tft);
    delay(CAP_GAP_MS);
    nxo::capReveal(tft, capBuf, nxo::SCREEN_W, nxo::SCREEN_H, CAP_REVEAL_STEP_MS);
}

// Negative of capBuf and scan while another task works: the bar advances by time up to 95 %
// of expectMs and waits there for done. Never shorter than the fixed scan, so the animation reads the same.
// Ends with the bar at 100 %: from there capBuf is no longer read and can be overwritten with the final photo.
static void capAnimateWhile(volatile bool& done, uint32_t expectMs) {
    nxo::capBegin(tft, capBuf, nxo::SCREEN_W, nxo::vfVisibleH());
    delay(CAP_HOLD_MS);
    const uint32_t floorMs = CAP_SCAN_MS, spanMs = expectMs > floorMs ? expectMs : floorMs, t0 = millis();
    for (uint32_t pct = 0; pct < 100; delay(CAP_SCAN_MS / 12)) {
        uint32_t t = millis() - t0, p = 100 * t / spanMs;
        if (p > 95) p = 95;
        if (done) { uint32_t f = 100 * t / floorMs; if (f > p) p = f > 100 ? 100 : f; }
        if (p > pct) { pct = p; nxo::capStep(tft, (int)pct, nullptr); }
    }
}

// Negative of the real photo, scan and develop. false = couldn't decode (the screen stays black).
static bool capAnimatePhoto() {
    bool ok = capPreviewFromJpeg(shot.jpg, shot.len);
    nxo::capWaitStop();                 // the reticle releases the panel
    if (ok) capAnimate();
    return ok;
}

// Label in the bottom band (the same area as the viewfinder status line).
static void vfBandLabel(const char* text) {
    tft.fillRect(0, nxo::vfVisibleH(), nxo::SCREEN_W, nxo::SCREEN_H - nxo::vfVisibleH(), nxo::pal.blk);
    nxo::textAt(tft, text, nxo::U(12), nxo::vfVisibleH() + nxo::U(6), 1, nxo::pal.mid);
}

// Serial demo ('A'): replays the animation over the last photo in RAM, without saving anything.
static void capDemo() {
    if (!shot.jpg) { Serial.println("[A] no photo in RAM: take one with P"); return; }
    nxo::capWaitStart(tft, "SENSOR"); delay(1000);
    for (int i = 1; i <= photoDiscards; i++) { nxo::capWaitPhase("EXPOSE"); delay(380); }
    nxo::capWaitPhase("SHOT"); delay(400); nxo::capWaitPhase("FX"); delay(300);
    if (capAnimatePhoto()) {
        vfBandLabel("DEMO");
    }
    delay(1500);
}

// Fills capBuf with the already processed photo (RGB888 at half resolution), without going through JPEG.
static bool capPreviewFromFx(const nxo::FxImage& img) {
    if (!capEnsureBuf()) return false;
    const int W = nxo::SCREEN_W, H = nxo::SCREEN_H;
    for (int y = 0; y < H; y++) {
        const uint8_t* row = img.rgb + (size_t)(y * img.h / H) * img.w * 3;
        uint16_t* out = capBuf + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            const uint8_t* p = row + (size_t)(x * img.w / W) * 3;
            out[x] = __builtin_bswap16(nxo::rgb565(p[0], p[1], p[2]));
        }
    }
    return true;
}

// Look compression and SD save on core 0 while core 1 animates.
// While it runs, shot.jpg belongs only to this task.
static nxo::FxImage*     sdFx;
static char              sdFilename[32];
static char              sdNote[160];
static int               sdNoteTail;      // where the part shared by the photo and its original starts in sdNote
static bool              sdSaved;
static SemaphoreHandle_t sdDone;

static void storePhoto() {
    int n = nextPhotoNumber();
    if (n) sprintf(sdFilename, "/PHOTO_%04d.JPG", n);
    char tail[sizeof(sdNote)];
    strlcpy(tail, sdNote + sdNoteTail, sizeof(tail));
    // With scale > 1 the photo with effects comes out smaller than the sensor's: the original is written
    // first as _O, before fxEncode replaces it in shot.jpg.
    char orig[32] = "";
    if (n && sdFx && sdFx->scale > 1.0f) {
        char note[sizeof(sdNote)];
        snprintf(note, sizeof(note), "NXO fx=OFF%s", tail);
        sprintf(orig, "/PHOTO_%04d_O.JPG", n);
        if (!writeJpeg(orig, shot.jpg, shot.len, note)) { SD_MMC.remove(orig); orig[0] = '\0'; }
    }
    const bool hadLook = sdFx;
    bool look = sdFx && nxo::fxEncode(*sdFx, &shot.jpg, &shot.len);
    sdFx = nullptr;
    // If compression failed, shot.jpg is still the raw one and is saved as the photo.
    if (hadLook && !look) snprintf(sdNote, sizeof(sdNote), "NXO fx=FAIL%s", tail);
    sdSaved = n && writeJpeg(sdFilename, shot.jpg, shot.len, sdNote);
    // Without effects the _O is redundant. If the photo couldn't be written (with or without effects), the _O becomes
    // the photo, so it always shows up in the galleries; anything left half-written is deleted first.
    if (orig[0] && (!look || !sdSaved)) {
        if (sdSaved) SD_MMC.remove(orig);
        else { SD_MMC.remove(sdFilename); sdSaved = SD_MMC.rename(orig, sdFilename); }
    }
}

static void storeTask(void*) {
    storePhoto();
    xSemaphoreGive(sdDone);
    vTaskDelete(nullptr);
}

// shoot()'s effects on core 0 while core 1 animates, and then compression and saving
// in the same task. Same priority as the loop: the half of the effects that fxProcess sends to
// core 1 shares time with the animation, which is almost always in delay(). Its own JPEGDEC
// lets the raw photo's preview be decoded at the same time with _jpeg. shot.jpg isn't replaced or
// freed while it runs.
static JPEGDEC fxJpeg;
static struct {
    nxo::FxImage* out; float gf, scale; bool ok; uint32_t ms;
    volatile bool done;
    bool parked, store;             // parked: waits for go to save (store) or finish
} fxJob;
static SemaphoreHandle_t fxGo;
static uint32_t fxExpectMs[2] = { 1500, 3000 };  // how long the effects task took on the previous photo, normal / HD

static void fxTask(void*) {
    uint32_t t0 = millis();
    fxJob.ok = nxo::fxDecodeProcess(fxJpeg, shot.jpg, shot.len, fx, fxJob.gf, fxJob.scale, *fxJob.out);
    fxJob.ms = millis() - t0;
    fxJob.done = true;
    xSemaphoreTake(fxGo, portMAX_DELAY);    // finishCapture already copied the preview: fxEncode frees rgb
    if (fxJob.store) { storePhoto(); xSemaphoreGive(sdDone); }
    vTaskDelete(nullptr);
}

// Compression and saving on core 0: in the effects task if it's waiting, otherwise in a new one.
static bool storeStart() {
    if (fxJob.parked) { fxJob.parked = false; fxJob.store = true; xSemaphoreGive(fxGo); return true; }
    return xTaskCreatePinnedToCore(storeTask, "store", 24576, nullptr, 1, nullptr, 0) == pdPASS;
}

// Common ending for shoot() and long exposure. fx = processed photo still to be compressed
// (nullptr: shot.jpg is already the final photo). animT0 = millis() of the negative if it was already scanned with the
// raw photo in capBuf (0: the whole animation is still pending). Develops the photo bottom to top while it
// compresses and saves, shows the name and waits for the shutter button (or 6 s).
// The sensor stays in viewfinder mode: no need to reinit it when returning.
static void finishCapture(nxo::FxImage* fx = nullptr, uint32_t animT0 = 0) {
    if (!shot.jpg) {
        if (fx) free(fx->rgb);
        if (fxJob.parked) { fxJob.parked = false; xSemaphoreGive(fxGo); }
        nxo::capWaitStop(); vfRepaint = true; return;
    }
    // Taking a photo counts as activity: long exposure can take
    // longer than the dim timeout and would come back with the screen already off.
    blNoteActivity();

    // What settings the photo was taken with, to compare later. Null fx with effects on = the look failed.
    static const char* LEVEL_NAME[] = { "AUTO", "LOW", "MED", "HIGH" };
    const nxo::FxSettings& s = fx ? fx->s : ::fx;
    int n = fx ? snprintf(sdNote, sizeof(sdNote), "NXO fx sort=%s%s chroma=%d sat=%d 8bit=%d noir=%d inv=%d lvl=%s gf=%.2f",
                          nxo::SORT_NAMES[s.sort], s.sort == nxo::SORT_ALT ? (fx->vertical ? ":V" : ":H") : "",
                          s.chroma, s.sat, s.eight, s.noir, s.invert, LEVEL_NAME[s.level & 3], fx->gf)
               : snprintf(sdNote, sizeof(sdNote), "NXO fx=%s", ::fx.any() ? "FAIL" : "OFF");
    sdNoteTail = n;
    snprintf(sdNote + n, sizeof(sdNote) - n, " aec=%d gain=%d ev=%d q=%d le=%d",
             sensorExp, sensorGain, evSteps, camQualityNow, longExpSecs);
    Serial.printf("[NOTE] %s\n", sdNote);

    uint32_t tA = animT0 ? animT0 : millis();
    bool shown = fx ? capPreviewFromFx(*fx) : animT0 || (hdActive() ? capPreviewFromVf() : capPreviewFromJpeg(shot.jpg, shot.len));
    if (!sdDone) sdDone = xSemaphoreCreateBinary();
    sdFx = fx;
    sdFilename[0] = '\0';
    bool async = sdDone && storeStart();
    if (!async) storePhoto();
    nxo::capWaitStop();                 // the reticle releases the panel
    if (shown && animT0) {              // the scan was already done: the ending runs together with the save
        nxo::capEnd(tft);
        delay(CAP_GAP_MS);
        nxo::capReveal(tft, capBuf, nxo::SCREEN_W, nxo::SCREEN_H, CAP_REVEAL_STEP_MS);
    } else if (shown) capAnimate();
    uint32_t tB = millis();
    if (async) xSemaphoreTake(sdDone, portMAX_DELAY);
    Serial.printf("[T] anim=%lu sd wait=%lu ms\n", (unsigned long)(tB - tA), (unsigned long)(millis() - tB));
    bool savedSD = sdSaved;
    const char* filename = sdFilename;
    ledDone(savedSD);               // the only use of the LED during capture: "done"
    if (!shown) { vfRepaint = true; return; }

    // file name in the bottom band (same area as the viewfinder status line)
    const char* label = savedSD ? filename + 1 : "RAM (no SD)";
    vfBandLabel(label);

    // The photo stays on screen for up to 6 s or until something is pressed
    for (const unsigned long shownAt = millis(); millis() - shownAt < 6000; delay(10))
        if (exitPressed()) { delay(180); break; }
    vfRepaint = true;
}

// ─── Long exposure ───────────────────────────────────────────────────────────
// XGA frames stacked over longExpSecs with the sensor's AE free-running (nxo_longexp);
// the average goes through the same look and the same ending as a normal photo. The viewfinder
// already runs in XGA JPEG with converged exposure: it stacks without reinitializing the sensor.

static const int LE_W = 1024, LE_H = 768;

// Adds frames until the time is up; the reticle shows the remaining seconds.
static void leCollect(unsigned long ms) {
    const unsigned long t0 = millis();
    int shown = -1;
    for (unsigned long el = 0; el < ms; el = millis() - t0) {
        const int left = (int)((ms - el + 999) / 1000);
        if (left != shown) {
            char tag[10];
            snprintf(tag, sizeof(tag), "EXP %dS", left);
            nxo::capWaitPhase(tag);
            shown = left;
        }
        camera_fb_t* fb = esp_camera_fb_get();
        if (!fb) { camAdaptQuality(0); delay(5); continue; }
        if (fb->format == PIXFORMAT_JPEG && fb->len) nxo::stackAddJpeg(_jpeg, fb->buf, fb->len);
        esp_camera_fb_return(fb);
        delay(1);                       // lets the RTOS and the watchdog run
    }
}

// Develops the stack into bgr (allocated before the accumulator: 2.4 MB contiguous isn't
// always free afterwards) and leaves it as shot.jpg. Frees bgr and the accumulator.
static bool leDevelop(uint8_t* bgr) {
    const size_t bytes = (size_t)LE_W * LE_H * 3;
    bool ok = nxo::stackDevelop(bgr);
    nxo::stackEnd();
    uint8_t* jpg = nullptr;
    size_t len = 0;
    if (ok) ok = fmt2jpg(bgr, bytes, LE_W, LE_H, PIXFORMAT_RGB888, 90, &jpg, &len) && len;
    free(bgr);
    uint8_t* keep = ok ? (uint8_t*)ps_malloc(len) : nullptr;
    if (keep) memcpy(keep, jpg, len);
    free(jpg);
    if (!keep) return false;
    free(shot.jpg);
    shot.jpg = keep; shot.len = len; shot.inRam = true;
    return true;
}

// Copies the sensor frame as the current photo. The previous one is released before allocating
// so both aren't in PSRAM at the same time.
static void shotFromFrame(const camera_fb_t* fb) {
    free(shot.jpg);
    shot.jpg = (uint8_t*)ps_malloc(fb->len);
    if (!shot.jpg) return;
    memcpy(shot.jpg, fb->buf, fb->len);
    shot.len   = fb->len;
    shot.inRam = true;
}

void shootLongExposure() {
    nxo::capWaitStart(tft, "SENSOR");
    if (!camWake()) { abortCapture(); return; }
    uint8_t* bgr = (uint8_t*)ps_malloc((size_t)LE_W * LE_H * 3);
    if (!bgr || !nxo::stackBegin(LE_W, LE_H)) {
        free(bgr);
        nxo::capWaitStop();             // the reticle releases the panel before the message
        nxo::screenMessage(tft, "ERROR", "PSRAM ERROR", nullptr, nxo::pal.accent);
        delay(2000);
        abortCapture(); return;
    }
    leCollect((unsigned long)longExpSecs * 1000UL);
    nxo::capWaitPhase("SHOT");
    if (!nxo::stackFrames()) { free(bgr); nxo::stackEnd(); abortCapture(); return; }
    if (!leDevelop(bgr)) { abortCapture(); return; }

    nxo::FxImage look;
    bool hasLook = false;
    if (fx.any()) {
        nxo::capWaitPhase("FX");
        hasLook = nxo::fxDecodeProcess(_jpeg, shot.jpg, shot.len, fx, fxIntensity(), 1.0f, look);
    }
    finishCapture(hasLook ? &look : nullptr);
}

void shoot() {
    if (longExpSecs > 0) { shootLongExposure(); return; }

    nxo::capWaitStart(tft, "SENSOR");   // shutter: animated reticle on core 0
    uint32_t tT0 = millis();

    // the viewfinder already leaves the sensor in the photo JPEG: only reinit if it was off
    if (!camWake()) {
        nxo::screenMessage(tft, "ERROR", "CAMERA ERROR", nullptr, nxo::pal.accent);
        delay(2000);
        abortCapture(); return;
    }

    uint32_t tInit = millis();
    for (int i = 0; i < photoDiscards; i++) {
        camera_fb_t* w = esp_camera_fb_get();
        if (w) esp_camera_fb_return(w);
        nxo::capWaitPhase("EXPOSE");           // each discarded frame closes the reticle corners one step
    }
    uint32_t tDisc = millis();

    camera_fb_t* fb = esp_camera_fb_get();
    // frame that didn't fit in the buffer: lower the quality and retry (the one already coming may
    // still be large, hence two attempts)
    for (int i = 0; i < 2 && !fb; i++) { camAdaptQuality(0); fb = esp_camera_fb_get(); }
    nxo::capWaitPhase("SHOT");
    Serial.printf("[T] init=%lu discards=%lu(x%d) capture=%lu ms jpeg=%u B\n", (unsigned long)(tInit - tT0), (unsigned long)(tDisc - tInit), photoDiscards, (unsigned long)(millis() - tDisc), fb ? (unsigned)fb->len : 0u);

    if (!fb) {
        nxo::screenMessage(tft, "ERROR", "CAPTURE ERROR", nullptr, nxo::pal.accent);
        delay(2000);
        abortCapture(); return;
    }

    shotFromFrame(fb);
    esp_camera_fb_return(fb);

    // The look (nxo_fx): decodes, filters and recompresses. If it fails, the photo stays raw.
    // The effects start first; the raw photo's preview is decoded at the same time and the
    // negative is animated until they finish. In HD the preview comes from the viewfinder and the effects run scaled.
    nxo::FxImage look;
    bool hasLook = false;
    uint32_t animT0 = 0;
    if (shot.jpg && fx.any()) {
        const bool hd = hdActive();
        if (!sdDone) sdDone = xSemaphoreCreateBinary();
        if (!fxGo) fxGo = xSemaphoreCreateBinary();
        fxJob.out = &look; fxJob.gf = fxIntensity(); fxJob.scale = hd ? HD_FX_SCALE : 1.0f; fxJob.ok = false; fxJob.done = false; fxJob.store = false;
        fxJob.parked = sdDone && fxGo && xTaskCreatePinnedToCore(fxTask, "fx", 24576, nullptr, 1, nullptr, 0) == pdPASS;
        if (fxJob.parked) {
            bool pv = hd ? capPreviewFromVf() : capPreviewFromJpeg(shot.jpg, shot.len);
            nxo::capWaitStop();                 // the reticle releases the panel
            if (pv) { animT0 = millis(); capAnimateWhile(fxJob.done, fxExpectMs[hd]); }
            else while (!fxJob.done) delay(5);
            hasLook = fxJob.ok;
            if (hasLook) fxExpectMs[hd] = fxJob.ms;
        } else {
            nxo::capWaitPhase("FX");
            hasLook = nxo::fxDecodeProcess(_jpeg, shot.jpg, shot.len, fx, fxJob.gf, fxJob.scale, look);
        }
    }

    finishCapture(hasLook ? &look : nullptr, animT0);
}

// ─── Web editor ──────────────────────────────────────────────────────────────
// The page edits on the phone and uploads the result; here it's only served and saved
// as <original>_E.JPG, next to the original photo in the gallery.

static void webEditor() {
    server.send_P(200, "text/html", EDITOR_HTML);
}

static File   editFile;
static String editPath;
static bool   editOk = false;

static String editTargetPath() {
    String base;
    if (server.hasArg("ram")) {
        char b[16]; snprintf(b, sizeof(b), "PHOTO_%04d", photoSeq); base = b;
    } else {
        base = server.arg("name");
        int dot = base.lastIndexOf('.');
        if (dot > 0) base = base.substring(0, dot);
    }
    String clean;
    for (char c : base) if (isalnum((unsigned char)c) || c == '_' || c == '-') clean += c;
    if (!clean.length()) clean = "EDIT";
    return "/" + clean + "_E.JPG";
}

static void handleEditUpload() {
    HTTPUpload& up = server.upload();
    switch (up.status) {
        case UPLOAD_FILE_START:
            editPath = editTargetPath();
            editOk = sdMounted;
            if (editOk) {
                SD_MMC.remove(editPath);            // re-editing replaces the previous copy
                editFile = SD_MMC.open(editPath, FILE_WRITE);
                editOk = (bool)editFile;
            }
            break;
        case UPLOAD_FILE_WRITE:
            if (editOk && editFile.write(up.buf, up.currentSize) != up.currentSize) editOk = false;
            break;
        case UPLOAD_FILE_END:
        case UPLOAD_FILE_ABORTED:
            if (editFile) editFile.close();
            if (up.status == UPLOAD_FILE_ABORTED) editOk = false;
            if (!editOk && sdMounted) SD_MMC.remove(editPath);
            break;
        default: break;
    }
}

static void handleEditDone() {
    if (editOk) server.send(200, "text/plain", editPath.substring(1));
    else        server.send(500, "text/plain", "save failed");
}

// Scans the SD root for PHOTO_NNNN.JPG. Returns the highest number; if
// have isn't null, marks in it (one bit per number, PHOTO_MAX + 1 bits) the ones that exist.
static int sdScanPhotos(uint8_t* have) {
    int top = 0;
    File root = SD_MMC.open("/");
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
        int n = 0;
        if (!f.isDirectory() && (sscanf(f.name(), "/PHOTO_%d.JPG", &n) == 1 || sscanf(f.name(), "PHOTO_%d.JPG", &n) == 1)
            && n > 0 && n <= PHOTO_MAX) {
            if (n > top) top = n;
            if (have) have[n >> 3] |= (uint8_t)(1 << (n & 7));
        }
        f.close();
    }
    root.close();
    return top;
}

// ─── Web gallery ─────────────────────────────────────────────────────────────
// The page (nxo_gallery_page.h) is static; the list comes from /api/photos.

// Only plain photo names: no slashes or "..", so it can't escape the SD root.
static bool photoNameOk(const String& n) {
    if (n.length() < 5 || n.length() > 31 || n[0] == '.') return false;
    for (char c : n)
        if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.') return false;
    return n.endsWith(".JPG") || n.endsWith(".jpg");
}

static void webIndex() {
    server.sendHeader("Location", "/gallery");
    server.send(302, "text/plain", "");
}

static void webGallery() {
    if (server.hasArg("portal")) markPortalVisited();
    server.send_P(200, "text/html", GALLERY_HTML);
}

// ?dl requests the photo as an attachment: that way Android's "sign in" window also saves it
static void sendAsDownload(const char* name) {
    if (server.hasArg("dl")) server.sendHeader("Content-Disposition", String("attachment; filename=\"") + name + "\"");
}

static void webLastPhoto() {
    if (!shot.inRam) { server.send(404, "text/plain", "no photo"); return; }
    sendAsDownload("LAST.JPG");
    server.send_P(200, "image/jpeg", (const char*)shot.jpg, shot.len);
}

static int byNameDesc(const void* a, const void* b) { return strcmp((const char*)b, (const char*)a); }

static void handlePhotoList() {
    static char names[512][32];         // fixed 16 KB in BSS: listing doesn't touch the heap
    int count = 0;
    if (sdMounted) {
        File dir = SD_MMC.open("/");
        for (File f = dir.openNextFile(); f && count < 512; f = dir.openNextFile()) {
            String n = f.name();
            if (!f.isDirectory() && photoNameOk(n)) strlcpy(names[count++], n.c_str(), sizeof(names[0]));
            f.close();
        }
        dir.close();
        qsort(names, count, sizeof(names[0]), byNameDesc);   // newest first
    }
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    char head[48];
    snprintf(head, sizeof(head), "{\"sd\":%s,\"ram\":%s,\"photos\":[",
             sdMounted ? "true" : "false", shot.inRam ? "true" : "false");
    server.sendContent(head);
    for (int i = 0; i < count; i++) {
        char item[40];
        snprintf(item, sizeof(item), "%s\"%s\"", i ? "," : "", names[i]);
        server.sendContent(item);
    }
    server.sendContent("]}");
    server.sendContent("");
}

// Rotation without recompressing: our own APP1 with the EXIF orientation (tag 0x0112) right after
// the SOI. The first time it's inserted by copying the file; after that only one byte changes.
// Each request rotates 90° clockwise: 1 → 6 → 3 → 8 → 1.
static const uint8_t EXIF_ROT[36] = {
    0xFF, 0xE1, 0x00, 0x22, 'E', 'x', 'i', 'f', 0, 0,       // APP1, length 34, "Exif\0\0"
    'M', 'M', 0x00, 0x2A, 0, 0, 0, 8,                       // big-endian TIFF, IFD0 at 8
    0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 1, 0, 0,         // 1 entry: Orientation, SHORT, value
    0, 0, 0, 0 };                                           // no next IFD
static const int EXIF_ROT_VALUE = 29;                       // low byte of the value

static int rotateNext(int v) { return v == 1 ? 6 : v == 6 ? 3 : v == 3 ? 8 : 1; }

static bool rotatePhoto(const String& path) {
    File f = SD_MMC.open(path, "r+");
    if (!f) return false;
    uint8_t head[sizeof(EXIF_ROT) + 2];
    size_t n = f.read(head, sizeof(head));
    if (n >= sizeof(head) && memcmp(head + 2, EXIF_ROT, EXIF_ROT_VALUE) == 0) {
        uint8_t v = (uint8_t)rotateNext(head[2 + EXIF_ROT_VALUE]);
        bool ok = f.seek(2 + EXIF_ROT_VALUE) && f.write(&v, 1) == 1;
        f.close();
        return ok;
    }
    if (n < 2 || head[0] != 0xFF || head[1] != 0xD8) { f.close(); return false; }
    const String tmp = "/ROTATE.TMP";
    File o = SD_MMC.open(tmp, FILE_WRITE);
    uint8_t* buf = (uint8_t*)malloc(4096);
    bool ok = o && buf;
    if (ok) {
        uint8_t seg[sizeof(EXIF_ROT)];
        memcpy(seg, EXIF_ROT, sizeof(seg));
        seg[EXIF_ROT_VALUE] = (uint8_t)rotateNext(1);
        ok = o.write(head, 2) == 2 && o.write(seg, sizeof(seg)) == sizeof(seg) && f.seek(2);
        for (size_t r; ok && (r = f.read(buf, 4096)) > 0; ) ok = o.write(buf, r) == r;
    }
    free(buf);
    f.close();
    if (o) o.close();
    if (ok) ok = SD_MMC.remove(path) && SD_MMC.rename(tmp, path);
    else SD_MMC.remove(tmp);
    return ok;
}

static void handlePhotoRotate() {
    const String name = server.arg("name");
    if (!sdMounted || !photoNameOk(name)) { server.send(400, "text/plain", "bad name"); return; }
    if (!rotatePhoto("/" + name)) { server.send(500, "text/plain", "rotate failed"); return; }
    server.send(200, "text/plain", "ok");
}

static void handlePhotoDelete() {
    const String name = server.arg("name");
    if (!sdMounted || !photoNameOk(name)) { server.send(400, "text/plain", "bad name"); return; }
    if (!SD_MMC.remove("/" + name)) { server.send(404, "text/plain", "not found"); return; }
    server.send(200, "text/plain", "ok");
}

static void webSdFile() {
    const String uri = server.uri();
    const String name = uri.startsWith("/sd/") ? uri.substring(4) : String();
    if (!sdMounted || !photoNameOk(name)) { server.send(404, "text/plain", "not found"); return; }
    File f = SD_MMC.open("/" + name, FILE_READ);
    if (!f) { server.send(404, "text/plain", "not found"); return; }
    server.sendHeader("Cache-Control", "max-age=86400");
    sendAsDownload(name.c_str());
    server.streamFile(f, "image/jpeg");
    f.close();
}

// ─── Initialization ───────────────────────────────────────────────────────────

void setup() {
    Serial.begin(115200);
    Serial.printf("[BOOT] reason=%d heap=%u\n", esp_reset_reason(), esp_get_free_heap_size());
    pinMode(BTN_PIN,   INPUT_PULLUP);
    ledOff();
    pinMode(ENC_SW,  INPUT_PULLUP);
    pinMode(ENC_A,   INPUT_PULLUP);
    pinMode(ENC_B,   INPUT_PULLUP);
    // Interrupt-driven: the loop runs at ~4 fps and would miss dial steps
    attachInterrupt(digitalPinToInterrupt(ENC_A), encoderISR, CHANGE);
    attachInterrupt(digitalPinToInterrupt(ENC_B), encoderISR, CHANGE);

    // Before drawing anything: if the pin is left floating the light doesn't turn on.
    blLoad();                                        // brightness chosen last time
    fxLoad();                                        // look chosen last time
    hdLoad();                                        // before the first initCamera
    ledcAttachChannel(TFT_BL, 5000, 8, BL_PWM_CH);   // 5 kHz: no flicker or whine
    ledcWrite(TFT_BL, tftBrightness);                // direct: blApply would skip it if it matches
    blCurrent      = tftBrightness;
    blLastActivity = millis();

    tftSPI.begin(TFT_SCK, -1, TFT_SDA, -1);
    tft.init(240, 320);           // ST7789 240x320
    tft.setSPISpeed(40000000);
    // Rotation 3 = rotation 1 flipped. The module ended up mounted upside down in the
    // enclosure, so the whole panel is rotated at once: UI and viewfinder together.
    tft.setRotation(3);
    tft.fillScreen(ST77XX_BLACK);

    Serial.printf("[TFT] canvas=%dx%d rot=%d\n", tft.width(), tft.height(), (int)tft.getRotation());

    nxo::uiInit(tft.width(), tft.height());

    // ── NXO boot: CRT + interlaced title + CAM / MEM / SD / WIFI check ──
    nxo::bootTitle(tft);
    nxo::bootCellsInit(tft);

    nxo::bootCheckBegin(tft, nxo::CHK_CAM);
    bool camOK = initCamera(VF_FMT, vfSize(), vfStartQuality(), 2);
    nxo::bootCheckEnd(tft, nxo::CHK_CAM, camOK);

    nxo::bootCheckBegin(tft, nxo::CHK_MEM);
    bool memOK = psramFound() && ESP.getPsramSize() >= 4u * 1024 * 1024;
    nxo::bootCheckEnd(tft, nxo::CHK_MEM, memOK);

    nxo::bootCheckBegin(tft, nxo::CHK_SD);
    SD_MMC.setPins(SD_CLK_PIN, SD_CMD_PIN, SD_D0_PIN);
    sdMounted = SD_MMC.begin("/sdcard", true);
    if (sdMounted) photoSeq = sdScanPhotos(nullptr);
    nxo::bootCheckEnd(tft, nxo::CHK_SD, sdMounted);

    // The radio starts off: the camera's own network is turned on from the WIFI menu.
    nxo::bootCheckBegin(tft, nxo::CHK_WIFI);
    nxo::bootCheckEnd(tft, nxo::CHK_WIFI, true);

    nxo::bootFinish(tft);

    if (!camOK) {
        nxo::screenMessage(tft, "ERROR", "CAMERA FAIL", "CHECK SENSOR CABLE", nxo::pal.accent);
        while (true) delay(1000);
    }

    tft.fillScreen(ST77XX_BLACK);
    vfRepaint = true;
}

// ─── Timer ───────────────────────────────────────────────────────────────────

// Countdown meant to be watched from the front for a selfie: big centered digit and
// the LED blinking faster and faster (800 ms cycle at the start, 100 ms at the end),
// green while 3 s or more remain, amber at 2 and red at 1.

static void timerDigit(int secs) {
    char txt[4];
    snprintf(txt, sizeof(txt), "%d", secs);
    tft.fillRect(0, nxo::U(70), nxo::SCREEN_W, nxo::U(130), ST77XX_BLACK);
    nxo::textCentered(tft, txt, 0, nxo::U(88), nxo::SCREEN_W, nxo::TS(8), nxo::pal.wht);
}

static void timerLedOn(int secs) {
    if (secs >= 3)      ledRGB(0, 255, 0);
    else if (secs == 2) ledRGB(255, 140, 0);
    else                ledRGB(255, 0, 0);
}

static void runSelfTimer() {
    const unsigned long spanMs = (unsigned long)selfTimerSecs * 1000;
    const unsigned long endsAt = millis() + spanMs;
    tft.fillScreen(ST77XX_BLACK);
    nxo::drawHeader(tft, "TIMER");
    int onScreen = -1;
    for (unsigned long now = millis(); now < endsAt; now = millis()) {
        const unsigned long left = endsAt - now;
        const int secs = (int)((left + 999) / 1000);   // rounded up: the first digit is selfTimerSecs
        if (secs != onScreen) { timerDigit(secs); onScreen = secs; }
        const unsigned long halfMs = (100 + 700UL * left / spanMs) / 2;
        timerLedOn(secs);
        delay(halfMs);
        if (millis() >= endsAt) break;   // the last half cycle isn't completed: shoot now
        ledOff();
        delay(halfMs);
    }
    ledOff();
}

// ─── Own network (SoftAP without password) ───────────────────────────────────

static const char* AP_SSID = "NXO-CAM";

// Releases the server and the SoftAP; what the radio does afterwards is up to the caller.
static void apTeardown() {
    server.stop();
    WiFi.softAPdisconnect(true);
}

static void apClose() {
    dnsServer.stop();
    apTeardown();
    WiFi.mode(WIFI_OFF);
    apOn = false;
}

// The DNS answers everything with the camera's IP: that way the phones' connectivity
// checks reach the server and open the captive portal.
static void apOpen() {
    apTeardown();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID);
    apOn = true;
    portalSeenCount = 0;
    delay(200);
    dnsServer.start(53, "*", WiFi.softAPIP());
    webStart();
}


// The network turns itself off after this long without any phone connected, counted
// from leaving its screen or from when the last one leaves.
static const unsigned long AP_IDLE_MS = 3UL * 60 * 1000;
static unsigned long apLastActive = 0;

static bool apHasClients() { return WiFi.softAPgetStationNum() > 0; }

// Serves the network while a blocking screen is open.
static void apService() {
    dnsServer.processNextRequest();
    server.handleClient();
    apLastActive = millis();
    blNoteActivity();
}

static void startAp() {
    if (!apOn) apOpen();      // already on: don't cut off the connected phone
    apLastActive = millis();
}

// The QR joins the network; on joining, the captive portal opens the gallery.
static void drawApQr() {
    char wifiQr[48];
    snprintf(wifiQr, sizeof(wifiQr), "WIFI:T:nopass;S:%s;;", AP_SSID);

    tft.fillScreen(nxo::pal.blk);
    nxo::drawHeader(tft, "WIFI");
    const int top  = nxo::headerH() + nxo::U(4);
    const int side = nxo::SCREEN_H - top - nxo::U(4);
    nxo::drawQR(tft, wifiQr, nxo::U(8), top, side);

    const int tx = nxo::U(8) + side + nxo::U(12);
    nxo::textAt(tft, "JOIN",   tx, top + nxo::U(8),  nxo::TS(3), nxo::pal.main);
    nxo::textAt(tft, AP_SSID,  tx, top + nxo::U(40), nxo::TS(2), nxo::pal.wht);
    nxo::textAt(tft, "THEN TAP",  tx, top + nxo::U(70), 1, nxo::pal.mid);
    nxo::textAt(tft, "\"SIGN IN\"", tx, top + nxo::U(82), 1, nxo::pal.mid);
    nxo::textAt(tft, "ON A PC OPEN", tx, top + nxo::U(106), 1, nxo::pal.mid);      // a computer doesn't open the portal by itself
    nxo::textAt(tft, WiFi.softAPIP().toString().c_str(), tx, top + nxo::U(118), 1, nxo::pal.wht);
    nxo::textAt(tft, "CLICK: EXIT", tx, nxo::SCREEN_H - nxo::U(16), 1, nxo::pal.mid);
}

static void showApQr() {
    waitRelease();
    drawApQr();
    while (!exitPressed()) { apService(); delay(20); }
    waitRelease();
}

// Called from the loop: turns the network off after AP_IDLE_MS without phones.
static void apIdleCheck() {
    if (!apOn) return;
    if (apHasClients()) { apLastActive = millis(); return; }
    if (millis() - apLastActive < AP_IDLE_MS) return;
    Serial.println("[WIFI] network off due to inactivity");
    apClose();
    vfRepaint = true;
}


// ─── M2 menu + encoder ───────────────────────────────────────────────────────
// Two levels: UI_TABS = the dial moves the tab; UI_PANEL = the dial
// acts inside the panel (value, cursor). Short click enters/confirms, long
// click goes back one level. The shutter button in the menu equals a short click.

static const int SECS_VAL[4] = { 0, 3, 5, 10 };
static int secsIdx(int v) { for (int i = 0; i < 4; i++) if (SECS_VAL[i] == v) return i; return 0; }
// FX tab rows ↔ FxSettings. Row 0 (PIXEL SORT) cycles OFF/H/V/ALT, the rest are ON/OFF.
static uint8_t fxRowGet(int i) {
    switch (i) {
        case 0: return fx.sort;
        case 1: return fx.chroma;
        case 2: return fx.sat;
        case 3: return fx.eight;
        case 4: return fx.noir;
        default: return fx.invert;
    }
}
static void fxRowNext(int i) {
    switch (i) {
        case 0: fx.sort = (uint8_t)((fx.sort + 1) % nxo::SORT_MODES); break;
        case 1: fx.chroma = !fx.chroma; break;
        case 2: fx.sat    = !fx.sat;    break;
        case 3: fx.eight  = !fx.eight;  break;
        case 4: fx.noir   = !fx.noir;   break;
        default: fx.invert = !fx.invert; break;
    }
}

// Brightness in steps: each click goes up to the next one and after 100% wraps to the first.
static const uint8_t BRI_LEVELS[] = { 64, 128, 191, 255 };   // 25 50 75 100 %
static void briNext() {
    uint8_t next = BRI_LEVELS[0];
    for (uint8_t v : BRI_LEVELS) if (v > tftBrightness) { next = v; break; }
    tftBrightness = next;
    blApply(tftBrightness);
    blSave();
}

static void syncModel() {
    mm.expIdx  = secsIdx(longExpSecs);
    mm.tmrIdx  = secsIdx(selfTimerSecs);
    for (int i = 0; i < nxo::FX_N; i++) mm.fx[i] = fxRowGet(i);
    mm.fxLevel = fx.level;
    mm.bright  = tftBrightness;
    mm.hd      = hdMode;
    mm.hdOn    = hdActive();
    mm.wifiStatus = apOn ? "AP MODE" : "OFFLINE";
}

static const char* wifiShort() {
    return apOn ? "AP" : nullptr;
}

static void goVF()        { uiMode = UI_VIEWFINDER; vfRepaint = true; }

// ─── Photo viewer (GALLERY → VIEW PHOTOS) ───────────────────────────────────
// Starts at the last photo and the dial goes through the earlier ones. View only: no editing or deleting.
static uint8_t* viewHave = nullptr;    // sdScanPhotos bitmap
static int viewTop = 0, viewCur = 0;

static bool viewExists(int n) { return n >= 1 && n <= viewTop && (viewHave[n >> 3] & (1 << (n & 7))); }

static void viewShow() {
    const int W = nxo::SCREEN_W, H = nxo::SCREEN_H;
    char name[24]; snprintf(name, sizeof(name), "/PHOTO_%04d.JPG", viewCur);
    bool ok = false;
    File f = SD_MMC.open(name, FILE_READ);
    if (f) {
        size_t len = f.size();
        uint8_t* buf = (uint8_t*)ps_malloc(len);
        if (buf && f.read(buf, len) == len) ok = capPreviewFromJpeg(buf, len);
        free(buf);
        f.close();
    }
    if (ok) {
        tft.startWrite();
        tft.setAddrWindow(0, 0, W, H);
        tft.writePixels(capBuf, W * H, true, true);
        tft.endWrite();
    } else {
        tft.fillScreen(nxo::pal.blk);
        nxo::textCentered(tft, "READ ERROR", 0, H / 2 - nxo::U(8), W, nxo::TS(2), nxo::pal.accent);
    }
    int idx = 0, total = 0;
    for (int n = 1; n <= viewTop; n++) if (viewExists(n)) { total++; if (n <= viewCur) idx++; }
    char lbl[24]; snprintf(lbl, sizeof(lbl), "%04d  %d/%d", viewCur, idx, total);
    tft.fillRect(0, 0, nxo::U(12) + (int)strlen(lbl) * 6 + nxo::U(4), nxo::U(18), nxo::pal.blk);
    nxo::textAt(tft, lbl, nxo::U(8), nxo::U(5), 1, nxo::pal.main);
}

static void viewOpen() {
    const int bytes = PHOTO_MAX / 8 + 1;
    if (!viewHave) viewHave = (uint8_t*)ps_malloc(bytes);
    uiMode = UI_PHOTOS;
    if (viewHave) { memset(viewHave, 0, bytes); viewTop = sdMounted ? sdScanPhotos(viewHave) : 0; }
    viewCur = viewHave ? viewTop : 0;
    if (!viewCur) { nxo::screenMessage(tft, "GALLERY", "NO PHOTOS", nullptr, nxo::pal.main); return; }
    viewShow();
}

// dir > 0 = older. Skips missing numbers (deleted photos); stays put at the ends.
static void viewTurn(int dir) {
    if (!viewCur) return;
    int n = viewCur;
    for (int steps = dir < 0 ? -dir : dir; steps > 0; steps--) {
        int m = n;
        do m += dir > 0 ? -1 : 1; while (m >= 1 && m <= viewTop && !viewExists(m));
        if (!viewExists(m)) break;
        n = m;
    }
    if (n != viewCur) { viewCur = n; viewShow(); }
}
static void redrawPanel() { syncModel(); nxo::menuDrawPanel(tft, mm, menuTab, uiMode == UI_PANEL); }
static void openMenu()    { uiMode = UI_TABS; syncModel(); nxo::menuDrawAll(tft, mm, menuTab, false); }

static void leaveFocus() {
    uiMode = UI_TABS;
    if (menuTab == nxo::T_FX || menuTab == nxo::T_SET || menuTab == nxo::T_GAL) redrawPanel();   // turns the cursor off
    else nxo::menuDrawFocus(tft, menuTab, false);
}

// Dial rotation. dir = +1 next / -1 previous
static void menuTurn(int dir) {
    using namespace nxo;
    if (uiMode == UI_TABS) {
        uint8_t prev = menuTab;
        menuTab = (uint8_t)((menuTab + N_TABS + dir) % N_TABS);
        menuDrawTabs(tft, prev, menuTab);
        redrawPanel();
        return;
    }
    switch (menuTab) {
        case T_SET: {
            uint8_t p = mm.setSel;
            mm.setSel = (uint8_t)((mm.setSel + SET_N + dir) % SET_N);
            menuDrawSetRows(tft, mm, p, true);
            break;
        }
        case T_FX: {
            uint8_t p = mm.fxSel;
            mm.fxSel = (uint8_t)((mm.fxSel + FX_ROWS + dir) % FX_ROWS);
            menuDrawFxRows(tft, mm, p, true);
            break;
        }
        case T_GAL:
            mm.galSel ^= 1;
            menuDrawGalRows(tft, mm, true);
            break;
        default: break;
    }
}

// Short click (encoder or shutter button)
static void menuClick() {
    using namespace nxo;
    if (uiMode == UI_PHOTOS) return;
    if (uiMode == UI_TABS) {
        if (menuTab == T_EXIT) { goVF(); return; }
        uiMode = UI_PANEL;
        redrawPanel();
        return;
    }
    switch (menuTab) {
        case T_SET:
            switch (mm.setSel) {
                case 0: longExpSecs = SECS_VAL[(mm.expIdx + 1) % 4]; vfApplyExposure(); break;
                case 1: selfTimerSecs = SECS_VAL[(mm.tmrIdx + 1) % 4]; break;
                case 2: hdMode = !hdMode; hdSave(); break;
                default: briNext(); break;
            }
            syncModel(); menuDrawSetRows(tft, mm, mm.setSel, true);
            break;
        case T_FX:
            if (mm.fxSel == FX_N) fx.level = (fx.level + 1) % 4;    // AUTO → LOW → MED → HIGH
            else fxRowNext(mm.fxSel);
            fxSave();
            syncModel(); menuDrawFxRows(tft, mm, mm.fxSel, true);
            break;
        case T_GAL:
            if (mm.galSel == 0) viewOpen();
            else { startAp(); showApQr(); goVF(); }   // own screen: returns to the viewfinder with the network on
            break;
        default: break;
    }
}

// Long click: one level back. Does nothing in the viewfinder.
static void menuLong() {
    if (uiMode == UI_PANEL) leaveFocus();
    else if (uiMode == UI_TABS) goVF();
    else if (uiMode == UI_PHOTOS) openMenu();
}

// ─── Encoder push button: short confirms, long goes back ────────────────────
enum EncClick : uint8_t { ENC_NONE, ENC_SHORT, ENC_LONG };

static EncClick readEncoderClick() {
    static bool          prev     = HIGH;
    static unsigned long downAt   = 0;
    static bool          longDone = false;
    EncClick r = ENC_NONE;
    bool sw = digitalRead(ENC_SW);

    if (sw == LOW && prev == HIGH) { downAt = millis(); longDone = false; }
    else if (sw == LOW && !longDone && millis() - downAt > 600) {
        longDone = true; r = ENC_LONG;
    } else if (sw == HIGH && prev == LOW && !longDone && millis() - downAt > 30) {
        r = ENC_SHORT;
    }
    prev = sw;
    return r;
}

void handleEncoderClick() {
    EncClick c = readEncoderClick();
    if (c == ENC_NONE) return;
    if (c == ENC_LONG) { menuLong(); return; }
    if (uiMode == UI_VIEWFINDER) openMenu();
    else menuClick();
}

// Shutter button: acts on release, if it was held more than 30 ms (bounce). In the viewfinder it takes
// the photo (with the countdown first if TIMER is on); on any other screen it
// returns to the viewfinder.
static void pollShutter() {
    static bool          held   = false;
    static unsigned long downAt = 0;
    const bool down = digitalRead(BTN_PIN) == LOW;
    if (down == held) return;
    held = down;
    if (down) { downAt = millis(); return; }
    if (millis() - downAt <= 30) return;
    if (uiMode != UI_VIEWFINDER) { goVF(); return; }
    if (selfTimerSecs) runSelfTimer();
    shoot();
}

// Dial outside the viewfinder. In the photo viewer loading an image takes a while, so the steps that
// arrived in the meantime are applied together; in the menu it goes one at a time, with 30 ms between steps.
static void menuDial() {
    if (uiMode == UI_PHOTOS) {
        int steps = 0;
        while (int d = encStep()) steps += d;
        if (steps) viewTurn(-steps);
        return;
    }
    static unsigned long stepAt = 0;
    if (millis() - stepAt < 30) return;
    if (int d = encStep()) { menuTurn(-d); stepAt = millis(); }
}

// Dial in the viewfinder: EV compensation one step at a time between -3 and +3, with 60 ms between steps. It's
// called without a framebuffer held, so it can write the sensor over SCCB.
static void vfDial() {
    static unsigned long stepAt = 0;
    if (uiMode != UI_VIEWFINDER || millis() - stepAt < 60) return;
    const int turned = evSteps + encStep();
    const int ev = turned < -3 ? -3 : turned > 3 ? 3 : turned;
    if (ev == evSteps) return;
    evSteps = ev;
    stepAt = millis();
    vfApplyExposure();
}

// ─── Main loop ───────────────────────────────────────────────────────────────

// Serial heartbeat once per second with the viewfinder loop count in that second (the fps).
// If it stops coming out, fb_get hung.
static void vfHeartbeat() {
    static uint32_t frames = 0;
    static unsigned long windowAt = 0;
    ++frames;
    if (millis() - windowAt < 1000) return;
    Serial.printf("[DBG] heap:%u fps:%u\n", esp_get_free_heap_size(), frames);
    frames = 0;
    windowAt = millis();
}

void loop() {
    serialDebugPoll();
    if (apOn) {
        dnsServer.processNextRequest();
        server.handleClient();
        apIdleCheck();
    }

    // User activity: turning the dial or holding any button down.
    // Read straight from the pin so it doesn't interfere with the edge detectors.
    if (encMoved) { encMoved = false; blNoteActivity(); }
    if (digitalRead(BTN_PIN) == LOW || digitalRead(ENC_SW) == LOW) blNoteActivity();
    blUpdate();

    pollShutter();
    handleEncoderClick();

    // The sensor only runs in the viewfinder: in the menu it's off.
    if (uiMode != UI_VIEWFINDER) {
        camSleep();
        menuDial();
        // Without the camera nothing paces the loop. Without this the CPU spins
        // idle at 240 MHz. The dial is interrupt-driven, so it doesn't miss steps.
        delay(10);
        return;
    }
    camWake();   // before vfDial, which writes sensor registers
    vfDial();

    vfHeartbeat();

    if (vfRepaint) {
        vfRepaint = false;
        tft.fillScreen(ST77XX_BLACK);
        syncModel(); nxo::vfDrawStatus(tft, mm, wifiShort());
    }

    // Counts consecutive nulls: isolated ones are already absorbed by camAdaptQuality.
    static int nullCount = 0;
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) {
        camAdaptQuality(0);
        if (++nullCount >= 10) {
            nullCount = 0;
            Serial.println("[CAM] reinit");
            camSleep();   // the next loop powers it back up via camWake()
        }
        delay(5);  // avoids busy-looping when the camera returns null
        return;
    }
    nullCount = 0;

    // measure luma before processing: SCCB goes AFTER fb_return so it doesn't block the DMA
    bool doAE = (++vfFrameNo % 6 == 0);   // every 6 frames, re-read what the sensor measured
    bool needLuma = dbgLumaFrames > 0 || dbgDumpReq;
    uint8_t* px = fb->buf;                             // big-endian RGB565, fw×fh
    int fw = (int)fb->width, fh = (int)fb->height;
    if (fb->format == PIXFORMAT_JPEG) {
        size_t fbLen = fb->len;
        bool ok = vfDecodeJpeg(fb->buf, fb->len);
        esp_camera_fb_return(fb); fb = nullptr;        // the frame is already copied: the DMA keeps going
        camAdaptQuality(fbLen);
        if (!ok) return;
        px = (uint8_t*)vfFrame; fw = nxo::SCREEN_W; fh = nxo::SCREEN_H;
    }
    int  aeLuma = needLuma ? frameLuma(px, fw, fh) : 0;

    // The frame is already panel-sized: 1:1 blit, no scaling or centering.
    // Only the first VF_H_VIS rows: the status line sits below.
    const int vfW   = fw;
    const int vfH   = min(fh, nxo::vfVisibleH());
    const int srcY0 = (fh - vfH) / 2;                  // centered crop of the frame

    static bool dumped = false;
    if (!dumped) {
        dumped = true;
        Serial.printf("[VF] frame=%dx%d  blit=%dx%d\n", fw, fh, vfW, vfH);
    }

    // HUD composited into the frame BEFORE the blit. Drawing it on the panel
    // afterwards made the corners and crosshair disappear ~30 ms per frame (they flickered).
    fbCanvas.attach(px, fw, srcY0, vfW, vfH);
    nxo::vfDrawHud(fbCanvas);
    if (evSteps != 0) nxo::vfDrawEv(fbCanvas, evSteps);
    serialDebugFrame(px, fw, fh, aeLuma);   // the dump includes the HUD, so it can be verified

    tft.startWrite();
    tft.setAddrWindow(0, 0, vfW, vfH);
    // Contiguous buffer: a single transfer for the visible rows
    tft.writePixels((uint16_t*)px + (size_t)srcY0 * fw, vfW * vfH, true, true);
    tft.endWrite();

    if (fb) esp_camera_fb_return(fb);   // frees the DMA before any SCCB call

    // With EV=0 the sensor is in charge: its exposure is copied for the photo and the AUTO FX.
    if (doAE) camReadExposure(sensorExp, sensorGain);   // SCCB outside the DMA window
    if (dbgPhotoReq) { dbgPhotoReq = false; shoot(); return; }
    if (dbgAnimReq)  { dbgAnimReq = false; capDemo(); vfRepaint = true; return; }

    vfStatusRefresh();
}
