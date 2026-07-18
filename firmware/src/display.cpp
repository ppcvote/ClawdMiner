// ============================================================================
//  display.cpp  --  ST7789 bring-up + offscreen PSRAM Canvas + drawing primitives
//
//  Faithful C++ port of dashboard_push.py's framebuf rendering. Arduino_GFX
//  (moononournation) is used ONLY for (a) ST7789 init (custom pins, offset 35,
//  INVON, MADCTL-via-rotation, backlight) and (b) the whole-frame blit. Every
//  drawing primitive below is hand-rolled over a raw uint16_t PSRAM buffer that
//  holds PRE-BYTE-SWAPPED RGB565 (the C_* constants in config.h are already
//  swapped via sw()). Nothing is ever swapped at draw time.
//
//  Byte-order note: a C_* value == sw(N) where N is the "normal" RGB565 color.
//  Stored little-endian, the two memory bytes come out as [hi(N), lo(N)] == the
//  big-endian representation of N -- exactly what the ST7789 wants on the wire.
//  displayBlit() pushes that buffer via draw16bitBeRGBBitmap() (big-endian
//  source path) so the wire is correct with ZERO per-pixel swap.
// ============================================================================
#include "display.h"
#include <Arduino_GFX_Library.h>
#include <math.h>
#include <string.h>
#include <esp_heap_caps.h>

// ---------------------------------------------------------------------------
//  Arduino_GFX objects (bring-up + blit only)
// ---------------------------------------------------------------------------
static Arduino_DataBus* s_bus = nullptr;
static Arduino_GFX*     s_gfx = nullptr;

// The single display "work" canvas (== MicroPython buf_work). pages.cpp owns a
// separate "base" canvas via canvasAlloc().
static Canvas s_work = { nullptr, 0, 0 };

// ===========================================================================
//  Canvas primitives  (1:1 port of MicroPython framebuf semantics, incl. the
//  implicit clipping framebuf applies to every draw call)
// ===========================================================================

void Canvas::pixel(int x, int y, uint16_t c) {
    if (!buf || x < 0 || y < 0 || x >= w || y >= h) return;
    buf[(int)y * w + x] = c;
}

void Canvas::fillRect(int x, int y, int rw, int rh, uint16_t c) {
    if (!buf || rw <= 0 || rh <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + rw;  if (x1 > w) x1 = w;
    int y1 = y + rh;  if (y1 > h) y1 = h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; ++yy) {
        uint16_t* row = buf + (int)yy * w;
        for (int xx = x0; xx < x1; ++xx) row[xx] = c;
    }
}

void Canvas::fill(uint16_t c) {
    if (!buf) return;
    const int n = (int)w * h;
    for (int i = 0; i < n; ++i) buf[i] = c;
}

void Canvas::hline(int x, int y, int len, uint16_t c) { fillRect(x, y, len, 1, c); }
void Canvas::vline(int x, int y, int len, uint16_t c) { fillRect(x, y, 1, len, c); }

// framebuf.rect() = 1px outline
void Canvas::rect(int x, int y, int rw, int rh, uint16_t c) {
    if (rw <= 0 || rh <= 0) return;
    hline(x, y, rw, c);
    hline(x, y + rh - 1, rw, c);
    vline(x, y, rh, c);
    vline(x + rw - 1, y, rh, c);
}

// framebuf.line() -- Bresenham, per-pixel clipped
void Canvas::line(int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

// filled disc (bubbles/dots). Not a MicroPython primitive; standard span fill.
void Canvas::fillCircle(int cx, int cy, int r, uint16_t c) {
    if (r < 0) return;
    for (int dy = -r; dy <= r; ++dy) {
        int dxf = (int)(sqrtf((float)(r * r - dy * dy)) + 0.5f);
        hline(cx - dxf, cy + dy, 2 * dxf + 1, c);
    }
}

// framebuf.ellipse(cx, cy, rx, ry, c, fill) -- center-based.
// Fill: horizontal spans. Outline: sweep both axes so the ring is gap-free
// (shape may differ trivially from MicroPython's midpoint variant; positions
// and radii are identical, which is all the layout needs).
void Canvas::ellipse(int cx, int cy, int rx, int ry, uint16_t c, bool fill) {
    if (rx < 0 || ry < 0) return;
    if (rx == 0 && ry == 0) { pixel(cx, cy, c); return; }
    if (fill) {
        if (ry == 0) { hline(cx - rx, cy, 2 * rx + 1, c); return; }
        for (int dy = -ry; dy <= ry; ++dy) {
            float k = 1.0f - (float)(dy * dy) / (float)(ry * ry);
            if (k < 0.0f) k = 0.0f;
            int dxf = (int)((float)rx * sqrtf(k) + 0.5f);
            hline(cx - dxf, cy + dy, 2 * dxf + 1, c);
        }
        return;
    }
    // outline
    if (ry > 0) {
        for (int dy = -ry; dy <= ry; ++dy) {
            float k = 1.0f - (float)(dy * dy) / (float)(ry * ry);
            if (k < 0.0f) k = 0.0f;
            int dxf = (int)((float)rx * sqrtf(k) + 0.5f);
            pixel(cx - dxf, cy + dy, c);
            pixel(cx + dxf, cy + dy, c);
        }
    }
    if (rx > 0) {
        for (int dx = -rx; dx <= rx; ++dx) {
            float k = 1.0f - (float)(dx * dx) / (float)(rx * rx);
            if (k < 0.0f) k = 0.0f;
            int dyf = (int)((float)ry * sqrtf(k) + 0.5f);
            pixel(cx + dx, cy - dyf, c);
            pixel(cx + dx, cy + dyf, c);
        }
    }
}

// ---------------------------------------------------------------------------
//  Scaled 8x8 text (port of txt / txtc).
//  For each glyph row 0..7, col 0..7: bit (1<<col) set -> stamp a scale x scale
//  block. 8*scale px advance per char (LOAD-BEARING for every HUD coordinate).
// ---------------------------------------------------------------------------
void Canvas::txt(const char* s, int x, int y, int scale, uint16_t c) {
    if (!s || scale <= 0) return;
    int cx = x;
    for (const char* p = s; *p; ++p, cx += 8 * scale) {
        uint8_t ch = (uint8_t)*p & 0x7F;  // built-in font is ASCII 0..127
        const uint8_t* glyph = FONT8X8[ch];
        for (int row = 0; row < 8; ++row) {
            uint8_t bits = glyph[row];
            if (!bits) continue;
            int py = y + row * scale;
            for (int col = 0; col < 8; ++col) {
                if (bits & (1 << col)) {
                    fillRect(cx + col * scale, py, scale, scale, c);
                }
            }
        }
    }
}

void Canvas::txtc(const char* s, int cx, int y, int scale, uint16_t c) {
    if (!s) return;
    int len = (int)strlen(s);
    txt(s, cx - (len * 8 * scale) / 2, y, scale, c);
}

// ---------------------------------------------------------------------------
//  glow_bar: DIMP outline + inner fill to clamp(ratio, 0..1)
// ---------------------------------------------------------------------------
void Canvas::glowBar(int x, int y, int w_, int h_, float ratio, uint16_t c) {
    rect(x, y, w_, h_, C_DIMP);
    float r = ratio;
    if (r < 0.0f) r = 0.0f;
    if (r > 1.0f) r = 1.0f;
    int fw = (int)((float)(w_ - 2) * r);
    if (fw > 0) fillRect(x + 1, y + 1, fw, h_ - 2, c);
}

// ---------------------------------------------------------------------------
//  draw_gauge: GAUGE_N radial segments from GAUGE_A0..GAUGE_A1 deg (270deg arc,
//  gap at bottom), 2px wide. Zones green<0.42 / amber<0.72 / red; filled up to
//  `ratio`; DIMP when `dim`. (Port of draw_gauge; GA0=135 GA1=405 GN=30.)
// ---------------------------------------------------------------------------
void Canvas::gauge(int cx, int cy, int orr, int irr, float ratio, bool dim) {
    for (int i = 0; i < GAUGE_N; ++i) {
        float frac = (float)i / (float)(GAUGE_N - 1);
        float deg  = (float)GAUGE_A0 + (float)(GAUGE_A1 - GAUGE_A0) * frac;
        float t    = deg * 0.017453f;
        float ct = cosf(t), st = sinf(t);
        int x0 = (int)((float)cx + (float)irr * ct);
        int y0 = (int)((float)cy + (float)irr * st);
        int x1 = (int)((float)cx + (float)orr * ct);
        int y1 = (int)((float)cy + (float)orr * st);
        uint16_t zone = frac < GAUGE_Z_GREEN ? C_GREEN
                      : (frac < GAUGE_Z_AMBER ? C_AMBER : C_RED);
        uint16_t col = dim ? C_DIMP : (frac <= ratio ? zone : C_GRID);
        line(x0,     y0, x1,     y1, col);
        line(x0 + 1, y0, x1 + 1, y1, col);
    }
}

// ---------------------------------------------------------------------------
//  draw_sprite / draw_crab: stamp a scaled char-grid sprite.
//  Legend: '.'/' ' skip | 'B'/'-' eye(black) | 'W' white | 'o'/'^' claw(C_CLAW)
//          | anything else -> `body`.
// ---------------------------------------------------------------------------
void Canvas::drawSprite(const char* const* sp, int rows, int x, int y, int s, uint16_t body) {
    if (!sp || s <= 0) return;
    for (int ry = 0; ry < rows; ++ry) {
        const char* row = sp[ry];
        if (!row) continue;
        for (int rx = 0; row[rx]; ++rx) {
            char ch = row[rx];
            if (ch == '.' || ch == ' ') continue;
            uint16_t c;
            if (ch == 'B' || ch == '-')      c = C_BLACK;
            else if (ch == 'W')              c = C_WHITE;
            else if (ch == 'o' || ch == '^') c = C_CLAW;
            else                             c = body;
            fillRect(x + rx * s, y + ry * s, s, s, c);
        }
    }
}

// ===========================================================================
//  Module lifecycle
// ===========================================================================

bool canvasAlloc(Canvas& out, int cw, int ch) {
    out.w = (int16_t)cw;
    out.h = (int16_t)ch;
    out.buf = (uint16_t*)heap_caps_malloc((size_t)cw * ch * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!out.buf) { out.buf = nullptr; return false; }
    return true;
}

Canvas& displayWork() { return s_work; }

bool displayInit() {
    // Gate boot on PSRAM: the whole render model lives in OCTAL PSRAM.
    if (!psramFound()) {
        Serial.println("[display] FATAL: PSRAM not found");
        return false;
    }

    // Backlight on (active-high).
    pinMode(PIN_BL, OUTPUT);
    digitalWrite(PIN_BL, BL_ACTIVE_HIGH ? HIGH : LOW);

    // Arduino_GFX bring-up: ESP32 FSPI, our pins, no MISO.
    // Arduino_ST7789(bus, rst, rotation, ips, w=170, h=320, col_off1=35, row_off1=0,
    //                col_off2=35, row_off2=0) -> landscape 320x170, GRAM offset 35,
    //                ips=true emits INVON (0x21). Init also issues SWRESET/SLPOUT/
    //                COLMOD 0x55(RGB565)/DISPON, matching the MicroPython sequence.
    s_bus = new Arduino_ESP32SPI(PIN_DC, PIN_CS, PIN_SCLK, PIN_MOSI, PIN_MISO, FSPI);
    s_gfx = new Arduino_ST7789(
        s_bus, PIN_RST, PANEL_ROTATION, PANEL_INVERT,
        170, 320, COL_OFFSET, ROW_OFFSET, COL_OFFSET, ROW_OFFSET);

    if (!s_gfx->begin(SPI_HZ)) {
        Serial.println("[display] FATAL: ST7789 begin() failed");
        return false;
    }
    // Clear the panel once (driver applies the 35px offset window internally).
    s_gfx->fillScreen(C_BLACK);

    // Allocate the display "work" canvas in PSRAM.
    if (!canvasAlloc(s_work, W, H)) {
        Serial.println("[display] FATAL: work canvas ps_malloc failed");
        return false;
    }
    s_work.fill(C_BG);
    return true;
}

// Whole-frame push. The buffer holds pre-swapped RGB565 whose memory bytes are
// already big-endian; draw16bitBeRGBBitmap() takes the big-endian-source path so
// the wire is correct with no per-pixel swap. The driver applies the row offset
// (35) inside writeAddrWindow, so we pass (0,0).
void displayBlit(Canvas& c) {
    if (!s_gfx || !c.buf) return;
    s_gfx->draw16bitBeRGBBitmap(0, 0, c.buf, c.w, c.h);
}

// Splash before WiFi/tasks come up: grid bg + big purple line1 + grey line2,
// mirroring the MicroPython "CLAUDE OPS / connecting <ssid>" screen.
void displaySplash(const char* line1, const char* line2) {
    Canvas& fb = s_work;
    if (!fb.buf) return;
    // draw_grid: fill BG then 22px grid lines.
    fb.fill(C_BG);
    for (int x = 0; x < W; x += GRID_STEP) fb.vline(x, 0, H, C_GRID);
    for (int y = 0; y < H; y += GRID_STEP) fb.hline(0, y, W, C_GRID);
    if (line1) fb.txtc(line1, 160, 60, 3, C_PURPLE);
    if (line2) fb.txtc(line2, 160, 100, 1, C_GREY);
    displayBlit(fb);
}
