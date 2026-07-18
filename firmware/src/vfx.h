// ============================================================================
//  vfx.h  --  PAGE 1 effect engine (particles + floating text + one-shots)
//
//  The "juice" layer for the CLAWD auto-battler. A tiny, self-contained,
//  ZERO-HEAP, ZERO-RNG effect engine driven entirely by the frame counter + a
//  32-entry constexpr sin LUT (lives in vfx.cpp). page_game.cpp SPAWNS effects in
//  response to combat events surfaced by rpg.h, then UPDATES + DRAWS them around
//  the sprites, preserving the memcpy(base->work)+stamp model.
//
//  STORAGE (all file-static fixed arrays in vfx.cpp -- sized in config.h):
//    - unified particle pool  s_p[VFX_MAX]      : sparks / coins / embers
//    - floating-text pool     s_t[VFX_TEXT_MAX] : damage numbers / CRIT! / +XP
//    - singleton one-shots     : expanding ring, screen flash, screen shake
//  Nothing else. The hero AURA + hash-bolt + slash are drawn by page_game (they
//  track hero/enemy positions the page owns) -- vfx stays layout-agnostic.
//
//  DETERMINISM: spawn spread + all motion come from integer physics + the sin LUT
//  indexed by (frame, slot). NO esp_random()/rand() in spawn/update/draw. Two
//  identical states render identically -- looks intentional, costs nothing.
//
//  PERF (per-frame stamped budget, well under the "few hundred primitives" ceiling
//  for the ~11fps core-0-shared render that must keep yielding to the core-1
//  miner): update = bounded integer math over <=32 particles + <=8 texts (no
//  draw); drawUnder = <=~30 pixel writes (embers) + <=1 LUT-traced ring (24 px);
//  drawOver = <=~60 pixel/fillRect (sparks+coins) + <=~2 active txt (the priciest
//  primitive -> pool is small + strings <=9 chars); flash is a cheap outline
//  except the rare hard block flash. fillCircle/ellipse are NOT used here (rings
//  are traced as pixels from the LUT) so the expensive primitives stay budgeted
//  for page_game's aura.
//
//  SCREEN SHAKE is a FOREGROUND CAMERA: the real SPI blit origin lives in main.cpp
//  (untouchable), so vfxShakeX()/vfxShakeY() return an offset the caller ADDS to
//  hero+enemy+particle+HP-bar coords. Jittering the foreground over the static
//  baked grid reads convincingly as shake at zero extra draw cost.
// ============================================================================
#pragma once
#include <Arduino.h>
#include "display.h"
#include "config.h"

// ---------------------------------------------------------------------------
//  Particle kinds (one unified pool; physics branch on kind in vfxUpdate).
// ---------------------------------------------------------------------------
enum VfxKind : uint8_t {
    VP_SPARK = 0,   // hit burst: fast radial, slight gravity, short life
    VP_COIN,        // loot fountain: arcs up then falls (gravity), lands on floor
    VP_EMBER,       // ambient mote: rises slowly, lateral sway, long life
};

// ---------------------------------------------------------------------------
//  Unified particle. Position/velocity are Q4 fixed-point (px = v >> 4) so motion
//  is smooth and sub-pixel without floats. ~12 bytes; VFX_MAX*12 ~= 384 B.
// ---------------------------------------------------------------------------
struct VfxParticle {
    int16_t  x, y;      // Q4 fixed-point position  (screen px = x>>4, y>>4)
    int16_t  vx, vy;    // Q4 fixed-point velocity per frame
    uint16_t col;       // current color (pre-swapped C_*); dimmed on fade
    uint8_t  kind;      // VfxKind
    uint8_t  life;      // frames remaining (0 == dead slot)
    uint8_t  life0;     // initial life (fade ratio = life/life0)
    uint8_t  seed;      // per-particle LUT phase (sway / spin), set at spawn
};

// ---------------------------------------------------------------------------
//  Floating combat text (rises + decelerates + fades). char[10] holds up to a
//  9-char label ("CRIT!", "-1234", "+XP", "+LOOT"). txt() is the priciest draw
//  (scale^2 per lit font bit) -> keep this pool small + strings short.
// ---------------------------------------------------------------------------
struct VfxText {
    int16_t  x, y;      // Q4 fixed-point position
    int16_t  vy;        // Q4 rise velocity (decelerates via +gravity each frame)
    uint16_t col;
    uint8_t  scale;     // 1 or 2
    uint8_t  life;      // frames remaining (0 == free slot)
    uint8_t  life0;
    char     s[10];
};

// ===========================================================================
//  Lifecycle
// ===========================================================================
// Zero every pool + one-shot. Call once (guarded) on the first game frame. File-
// static arrays are already zero-inited, so this is belt-and-suspenders + lets a
// re-entry reset cleanly.
void vfxInit();

// Kill everything immediately (all particles/text/one-shots). Optional; used if a
// hard reset of the FX layer is ever wanted (particles otherwise expire by TTL).
void vfxClear();

// ===========================================================================
//  Spawners  (px/py are SCREEN pixels; vfx converts to Q4 internally). Every
//  spawner scans for a free/oldest slot and NEVER allocates; on a full pool it
//  overwrites the oldest slot. `n` is clamped to the pool.
// ===========================================================================
// Radial hit-burst of n sparks from (px,py). Direction fans out via the sin LUT
// indexed by slot so the spread is even + deterministic. col fades white->dim.
void vfxSparks(int px, int py, int n, uint16_t col);

// Coin/loot fountain: n coins launched up-and-out from (px,py) with gravity so
// they arc and fall to the dungeon floor. Gold, with a white glint pixel.
void vfxCoins(int px, int py, int n);

// One ambient ember/mote rising from (px,py) with lateral sway. col picks the
// mood (ember-orange while mining, mp-blue while idle). page_game drips these.
void vfxEmber(int px, int py, uint16_t col);

// Floating combat text at (px,py). scale 1 or 2. Copied into the pool (<=9 chars).
void vfxText(int px, int py, const char* s, uint16_t col, int scale);

// ---- one-shots (singletons; a new call retriggers/overrides the previous) ----
// Expanding ring centred at (cx,cy): traced as 24 pixels from the sin LUT each
// frame at a growing radius (NO ellipse) -> ~24 px/frame for its short life. Used
// on floor-clear / level-up / evolve.
void vfxRing(int cx, int cy, uint16_t col);

// Screen flash for `frames` frames. mode is inferred by caller intent:
//   soft (frames<=3): a bright 2px inset rect() frame  -> reads as a camera strobe
//   hard (block only): pass a large `frames` + call vfxDrawFlash which fills once
// Cheap either way; hard fill only on the astronomically-rare block frame.
void vfxFlash(uint16_t col, int frames);

// Screen-shake impulse (foreground camera). mag ~2..8; decays 1/frame to 0.
void vfxShake(int mag);

// ===========================================================================
//  Frame lifecycle  (called by renderGame in THIS order)
// ===========================================================================
// Advance ALL particle physics + text motion + one-shot timers. NO drawing.
// Integer-only; ~6 ops/live particle. Swap-removes dead slots.
void vfxUpdate(uint32_t frame);

// Foreground-camera shake offset for THIS frame. Caller adds to every foreground
// stamp coordinate (hero, enemy, particles-are-already-shaken? NO: particles are
// world-space; add shake only to sprites/bars/HUD you want to jitter together).
int  vfxShakeX();
int  vfxShakeY();

// Draw BEHIND the hero/enemy: ambient embers + the expanding ring (depth read).
void vfxDrawUnder(Canvas& w, uint32_t frame);

// Draw OVER the hero/enemy: sparks, coins, floating combat text (they pop in
// front). Call after the sprites are stamped.
void vfxDrawOver(Canvas& w, uint32_t frame);

// Full-screen flash overlay (drawn LAST, above everything except the block
// takeover). Returns whether a flash is currently active.
bool vfxFlashActive();
void vfxDrawFlash(Canvas& w);
