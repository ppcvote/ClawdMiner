// ============================================================================
//  display.h  --  ST7789 bring-up + offscreen Canvas + drawing primitives
//
//  RENDER MODEL (faithful port of dashboard_push.py): draw into a full-screen
//  320x170 RGB565 offscreen framebuffer in PSRAM, then blit the WHOLE frame each
//  update. Two buffers are used (like buf_base / buf_work): pages own a static
//  "base" layer and composite it into the display "work" buffer + per-frame
//  animation, then displayBlit(work).
//
//  BYTE ORDER: a Canvas buffer holds PRE-BYTE-SWAPPED RGB565 (the C_* constants in
//  config.h are already swapped). displayBlit() pushes the raw little-endian bytes
//  as-is via Arduino_GFX draw16bitBeRGBBitmap() (big-endian-source path) so the
//  wire is big-endian-correct with NO per-pixel swap. Primitives below therefore
//  write color values verbatim -- never swap at draw time.
//
//  Arduino_GFX (moononournation) is used ONLY for (a) ST7789 init (custom pins,
//  offset 35, INVON, MADCTL-via-rotation, backlight) and (b) the whole-frame blit.
//  All primitives are hand-rolled here for a pixel-identical port of framebuf.
// ============================================================================
#pragma once
#include <Arduino.h>
#include "config.h"

// ---------------------------------------------------------------------------
//  Canvas -- a W*H pre-swapped RGB565 buffer in PSRAM with framebuf-style
//  primitives. Method names/semantics map 1:1 to MicroPython framebuf so the
//  ported layout math in pages.cpp is unchanged.
// ---------------------------------------------------------------------------
struct Canvas {
    uint16_t* buf;   // w*h pixels, MALLOC_CAP_SPIRAM; pre-swapped RGB565
    int16_t   w, h;

    // --- basic fills / shapes (framebuf equivalents) ---
    void fill    (uint16_t c);                                    // framebuf.fill
    void fillRect(int x, int y, int w, int h, uint16_t c);        // framebuf.fill_rect
    void rect    (int x, int y, int w, int h, uint16_t c);        // framebuf.rect (outline)
    void hline   (int x, int y, int w, uint16_t c);              // framebuf.hline
    void vline   (int x, int y, int h, uint16_t c);              // framebuf.vline
    void line    (int x0, int y0, int x1, int y1, uint16_t c);    // framebuf.line (Bresenham)
    void pixel   (int x, int y, uint16_t c);                      // framebuf.pixel (clipped)
    void fillCircle(int cx, int cy, int r, uint16_t c);           // filled disc (bubbles/dots)
    void ellipse (int cx, int cy, int rx, int ry, uint16_t c, bool fill = false); // framebuf.ellipse

    // --- scaled 8x8 text (port of txt/txtc). 8px char cell is LOAD-BEARING:
    //     every HUD coordinate assumes an 8*scale advance. Do NOT substitute a
    //     6x8 built-in font. Uses the FONT8X8 table below. ---
    void txt (const char* s, int x, int y, int scale, uint16_t c);   // top-left origin
    void txtc(const char* s, int cx, int y, int scale, uint16_t c);  // centered on cx

    // --- app widgets shared by both pages (ported from dashboard_push.py) ---
    // glow_bar: DIMP outline + filled inner bar to clamp(ratio,0..1).
    void glowBar(int x, int y, int w, int h, float ratio, uint16_t c);
    // draw_gauge: GAUGE_N radial segments from GAUGE_A0..GAUGE_A1 deg, 2px wide,
    // zones green<0.42 / amber<0.72 / red; filled up to `ratio`; DIMP when `dim`.
    void gauge(int cx, int cy, int orr, int irr, float ratio, bool dim);
    // draw_sprite/draw_crab: stamp a scaled char-grid sprite. Char legend:
    //   '.'/' ' skip | 'B'/'-' eye(black) | 'W' white | 'o'/'^' claw(C_CLAW) |
    //   anything else -> `body`. `sp` = array of `rows` row-strings.
    void drawSprite(const char* const* sp, int rows, int x, int y, int s, uint16_t body);
};

// ---------------------------------------------------------------------------
//  Module lifecycle
// ---------------------------------------------------------------------------
// Bring up the ST7789 via Arduino_GFX: Arduino_ESP32SPI(DC,CS,SCK,MOSI,MISO=-1,FSPI)
// + Arduino_ST7789(bus, RST, PANEL_ROTATION, ips=PANEL_INVERT, 170,320, 35,0,35,0),
// begin(SPI_HZ), drive PIN_BL HIGH, and ps_malloc the display "work" canvas.
// Returns false if PSRAM is missing (gate boot on this) or the panel fails to init.
bool displayInit();

// Allocate a Canvas buffer of w*h in PSRAM (MALLOC_CAP_SPIRAM). Used by pages for
// its static "base" layer. Returns false on OOM.
bool canvasAlloc(Canvas& out, int w, int h);

// The buffer displayBlit() sends (== MicroPython buf_work). Pages composite here.
Canvas& displayWork();

// Whole-frame push: set the ST7789 address window (col 0..W-1, row already offset by
// 35 inside the driver) and stream c.buf. Implement as
// gfx->draw16bitBeRGBBitmap(0,0,c.buf,W,H) (pre-swapped buffer -> big-endian wire);
// gfx->startWrite()+writeAddrWindow()+writeBytes((uint8_t*)c.buf,W*H*2)+endWrite() is
// an equivalent fallback. ~22ms. Caller must hold NO locks during this call.
void displayBlit(Canvas& c);

// Optional splash used before WiFi/tasks come up (mirrors the MicroPython
// "CLAUDE OPS / connecting <ssid>" screen). Draws + blits immediately.
void displaySplash(const char* line1, const char* line2);

// ---------------------------------------------------------------------------
//  8x8 glyph table (public-domain font8x8_basic). Implementer supplies font8x8.cpp
//  with the 128-glyph table. Row-major: FONT8X8[ch][row], bit (1<<col) set = lit,
//  col 0 = leftmost pixel. txt() advances 8*scale px per char.
// ---------------------------------------------------------------------------
extern const uint8_t FONT8X8[128][8];
