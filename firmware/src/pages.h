// ============================================================================
//  pages.h  --  the two rendered pages (war-room dashboard + CLAWD miner game)
//
//  Faithful port of dashboard_push.py build()/build_game() PLUS the main-loop
//  animation block. The MicroPython base/work double-buffer is ENCAPSULATED here:
//  pages owns an internal PSRAM "base" (static layer) + a dirty flag. Each
//  renderX() call does the full MicroPython frame dance:
//     if (dirty) { rebuild static layer into base; dirty = false; }
//     memcpy(work.buf, base.buf);            // buf_work[:] = buf_base
//     <stamp per-frame animation onto work>  // crab bob / hero / bubbles / coins
//  The caller then blits `work`. `frame` is the animation tick (== MicroPython bi).
//
//  PAGE 0 (dashboard): header "CLAUDE OPS" + TODAY $, 270deg burn gauge w/ $burn
//    center + bouncing mini-crab, SPEND $cost, glowing TOKENS bar, magenta WINDOW
//    bar, models, and the aligned 4-row SYSTEM table (CPU/GPU/RAM/VRAM).
//  PAGE 1 (game): evolving Clawd hero (by g_stage), LV / COIN / stage name /
//    evolution bar, always-on animation (bob + claw wave + blink + rising bubbles),
//    status line, lifetime/live fuel, PLUS the live BTC-lottery panel (see below).
//    Clawd's MINING animation is driven by REAL hashing (miner poolConnected &&
//    khs>0), NOT gpu% -- falling coins + fast wave while hashing.
// ============================================================================
#pragma once
#include "display.h"
#include "shared_state.h"

// Allocate the internal static "base" canvas (PSRAM) and mark dirty. Call once in
// setup() after displayInit(). Returns false on OOM.
bool pagesInit();

// Force a static-layer rebuild on the next renderX(). Call when: a new push arrives
// (net handler), the page switches, or status transitions (e.g. live->stale).
void pagesMarkDirty();

// Render one dashboard frame (PAGE 0) into `work`: rebuild-if-dirty, copy base->work,
// then stamp the bouncing gauge crab (CRAB1/CRAB2 by BOUNCE[frame]). `s` is a
// render-owned snapshot (already copied out from g_state under lock).
void renderDashboard(Canvas& work, const SharedState& s, uint32_t frame);

// Render one game frame (PAGE 1) into `work`: rebuild-if-dirty (LV/name/evo bar/
// status/lifetime/BTC panel), copy base->work, then stamp the animated hero +
// bubbles + (while hashing) falling coins + blink + sweat/zZ overlays.
// Mining condition: minerIsHashing() (pool connected && khs>0), replacing gpu>=20.
void renderGame(Canvas& work, const SharedState& s, uint32_t frame);

// Draw the 2px page-switch border flash overlay onto `work` (C_PURPLE for dashboard,
// C_CLAW for game). Timing (250ms window) is owned by the render loop; it calls this
// each frame while the flash is active, after renderDashboard/renderGame.
void drawBorderFlash(Canvas& work, uint16_t color);
