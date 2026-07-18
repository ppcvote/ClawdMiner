// ============================================================================
//  vfx.cpp  --  PAGE 1 pooled effect engine (implements vfx.h)
//
//  ZERO heap, ZERO RNG in the hot path. All motion is integer physics over Q4
//  fixed-point (px = v>>4) plus a 32-entry sin LUT filled ONCE (sinf only at
//  init, never in update/draw). Everything lives in file-static fixed arrays
//  sized from config.h (VFX_MAX / VFX_TEXT_MAX). Nothing here uses fillCircle or
//  ellipse -- rings are traced as 24 LUT pixels so page_game keeps the expensive
//  primitives for its aura. Draw calls use ONLY the documented Canvas API.
//
//  FRAME ORDER (called by page_game / renderGame):
//    vfxUpdate(frame)   -- advance physics + one-shot timers (no drawing)
//    vfxShakeX/Y()      -- foreground-camera offset the caller adds to sprites
//    vfxDrawUnder(w,f)  -- embers + expanding ring (behind sprites)
//    <sprites stamped>
//    vfxDrawOver(w,f)   -- sparks + coins + floating combat text (over sprites)
//    vfxFlashActive()/vfxDrawFlash(w) -- screen strobe / block pop (drawn last)
// ============================================================================
#include "vfx.h"
#include <string.h>
#include <math.h>

// ---------------------------------------------------------------------------
//  Sin LUT: 32 entries, amplitude 256 (value = sin(theta)*256, range -256..256).
//  cos(i) = sin(i + 8) since a quarter turn is 32/4 = 8 entries. Filled once in
//  vfxInit()/ensureLut() with sinf (the ONLY float-trig call, never per frame).
// ---------------------------------------------------------------------------
static int16_t s_sin[32];
static bool    s_lutReady = false;

static void ensureLut() {
    if (s_lutReady) return;
    for (int i = 0; i < 32; i++) {
        s_sin[i] = (int16_t)lroundf(sinf((float)i * 2.0f * (float)PI / 32.0f) * 256.0f);
    }
    s_lutReady = true;
}
// Masked LUT access -- unsigned mask keeps a negative index in range (0..31).
static inline int lsin(int i) { return s_sin[((unsigned)i) & 31]; }
static inline int lcos(int i) { return s_sin[((unsigned)(i + 8)) & 31]; }

// ---------------------------------------------------------------------------
//  Pools + one-shots (all zero-inited => life==0 slots are dead/free).
// ---------------------------------------------------------------------------
static VfxParticle s_p[VFX_MAX];
static VfxText     s_t[VFX_TEXT_MAX];

struct VfxRing  { int16_t cx, cy; uint16_t col; uint8_t life, life0; };
struct VfxFlash { uint16_t col; uint8_t life, life0; bool hard; };

static VfxRing  s_ring  = {0, 0, 0, 0, 0};
static VfxFlash s_flash = {0, 0, 0, false};
static int      s_shake = 0;        // current shake magnitude (px), decays to 0
static uint32_t s_frame = 0;        // last frame index (for LUT-driven jitter)

// ---------------------------------------------------------------------------
//  Slot allocation: prefer a free slot, else recycle the oldest (lowest life).
//  NEVER allocates; NEVER blocks. Deterministic scan.
// ---------------------------------------------------------------------------
static int allocP() {
    int oldest = 0; uint8_t minLife = 255;
    for (int i = 0; i < VFX_MAX; i++) {
        if (s_p[i].life == 0) return i;
        if (s_p[i].life < minLife) { minLife = s_p[i].life; oldest = i; }
    }
    return oldest;
}
static int allocT() {
    int oldest = 0; uint8_t minLife = 255;
    for (int i = 0; i < VFX_TEXT_MAX; i++) {
        if (s_t[i].life == 0) return i;
        if (s_t[i].life < minLife) { minLife = s_t[i].life; oldest = i; }
    }
    return oldest;
}

// ===========================================================================
//  Lifecycle
// ===========================================================================
void vfxInit() {
    ensureLut();
    memset(s_p, 0, sizeof(s_p));
    memset(s_t, 0, sizeof(s_t));
    s_ring.life = 0;
    s_flash.life = 0;
    s_shake = 0;
}

void vfxClear() {
    memset(s_p, 0, sizeof(s_p));
    memset(s_t, 0, sizeof(s_t));
    s_ring.life = 0;
    s_flash.life = 0;
    s_shake = 0;
}

// ===========================================================================
//  Spawners  (px/py in SCREEN pixels; stored Q4 internally)
// ===========================================================================
void vfxSparks(int px, int py, int n, uint16_t col) {
    if (n < 1) return;
    if (n > 12) n = 12;                 // clamp to keep the burst cheap
    for (int i = 0; i < n; i++) {
        VfxParticle& p = s_p[allocP()];
        p.x = (int16_t)(px << 4);
        p.y = (int16_t)(py << 4);
        int ang = (i * 32) / n + (int)(s_frame & 7);   // even fan-out + tiny spin
        int spd = 40 + ((i * 13 + (int)s_frame) & 31);  // Q4 speed 40..71 (~2.5..4.4px)
        p.vx = (int16_t)((lcos(ang) * spd) >> 8);
        p.vy = (int16_t)(((lsin(ang) * spd) >> 8) - 8); // slight upward bias
        p.col = col;
        p.kind = VP_SPARK;
        p.life = (uint8_t)(10 + (i & 3));
        p.life0 = p.life;
        p.seed = (uint8_t)(i * 7 + (int)s_frame);
    }
}

void vfxCoins(int px, int py, int n) {
    if (n < 1) return;
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        VfxParticle& p = s_p[allocP()];
        p.x = (int16_t)(px << 4);
        p.y = (int16_t)(py << 4);
        p.vx = (int16_t)(((i & 1) ? 1 : -1) * (16 + ((i * 8 + (int)(s_frame & 7)))));  // lateral spray
        p.vy = (int16_t)(-(64 + ((i * 6) & 31)));       // launch up (Q4)
        p.col = C_GOLD;
        p.kind = VP_COIN;
        p.life = (uint8_t)(26 + (i & 7));
        p.life0 = p.life;
        p.seed = (uint8_t)(i * 11);
    }
}

void vfxEmber(int px, int py, uint16_t col) {
    VfxParticle& p = s_p[allocP()];
    p.x = (int16_t)(px << 4);
    p.y = (int16_t)(py << 4);
    p.vx = 0;
    p.vy = (int16_t)(-6 - (int)(s_frame & 3));          // slow rise (Q4)
    p.col = col;
    p.kind = VP_EMBER;
    p.life = (uint8_t)(34 + (int)(s_frame & 15));
    p.life0 = p.life;
    p.seed = (uint8_t)(px + py + (int)s_frame);          // per-mote sway phase
}

void vfxText(int px, int py, const char* s, uint16_t col, int scale) {
    VfxText& t = s_t[allocT()];
    t.x = (int16_t)(px << 4);
    t.y = (int16_t)(py << 4);
    t.vy = -16;                                          // rise ~1px/frame, decelerates
    t.col = col;
    t.scale = (uint8_t)(scale < 1 ? 1 : (scale > 2 ? 2 : scale));
    t.life = (uint8_t)RPG_TEXT_TTL;
    t.life0 = t.life;
    strncpy(t.s, s ? s : "", 9);
    t.s[9] = 0;
}

void vfxRing(int cx, int cy, uint16_t col) {
    s_ring.cx = (int16_t)cx;
    s_ring.cy = (int16_t)cy;
    s_ring.col = col;
    s_ring.life = 12;
    s_ring.life0 = 12;
}

void vfxFlash(uint16_t col, int frames) {
    if (frames < 1) frames = 1;
    if (frames > 255) frames = 255;
    s_flash.col = col;
    s_flash.life = (uint8_t)frames;
    s_flash.life0 = (uint8_t)frames;
    s_flash.hard = frames > 4;          // large frames => hard full-screen pop
}

void vfxShake(int mag) {
    if (mag > s_shake) s_shake = mag;
    if (s_shake > 10) s_shake = 10;     // cap so the foreground jitter stays sane
}

// ===========================================================================
//  Update  (physics + timers; NO drawing)
// ===========================================================================
void vfxUpdate(uint32_t frame) {
    s_frame = frame;
    ensureLut();

    for (int i = 0; i < VFX_MAX; i++) {
        VfxParticle& p = s_p[i];
        if (!p.life) continue;
        switch (p.kind) {
            case VP_SPARK:
                p.vy += 4;                              // gravity
                break;
            case VP_COIN:
                p.vy += 6;                              // heavier gravity for a snappy arc
                if ((p.y >> 4) >= RPG_GROUND_Y) {       // rest on the dungeon floor
                    p.y = (int16_t)(RPG_GROUND_Y << 4);
                    p.vx = 0;
                    p.vy = 0;
                }
                break;
            case VP_EMBER: {
                int sway = lcos(p.seed + (int)frame);   // -256..256
                p.vx = (int16_t)(sway >> 6);            // gentle lateral drift (+-4 Q4)
                break;
            }
            default: break;
        }
        p.x += p.vx;
        p.y += p.vy;
        p.life--;
    }

    for (int i = 0; i < VFX_TEXT_MAX; i++) {
        VfxText& t = s_t[i];
        if (!t.life) continue;
        t.vy += 2;                                      // decelerate the rise, then drift down
        t.y += t.vy;
        t.life--;
    }

    if (s_ring.life)  s_ring.life--;
    if (s_flash.life) s_flash.life--;
    if (s_shake > 0)  s_shake--;
}

// ---------------------------------------------------------------------------
//  Foreground-camera shake offset (LUT-driven jitter; add to sprites/HUD only).
// ---------------------------------------------------------------------------
int vfxShakeX() {
    if (s_shake <= 0) return 0;
    return (lcos((int)(s_frame * 5u)) * s_shake) >> 8;  // +-s_shake px
}
int vfxShakeY() {
    if (s_shake <= 0) return 0;
    return (lsin((int)(s_frame * 7u)) * s_shake) >> 8;
}

// ===========================================================================
//  Draw BEHIND sprites: ambient embers + expanding ring (24 LUT pixels).
// ===========================================================================
void vfxDrawUnder(Canvas& w, uint32_t frame) {
    (void)frame;
    for (int i = 0; i < VFX_MAX; i++) {
        VfxParticle& p = s_p[i];
        if (!p.life || p.kind != VP_EMBER) continue;
        int x = p.x >> 4, y = p.y >> 4;
        uint16_t c = (p.life < p.life0 / 3) ? C_DIMP : p.col;
        w.pixel(x, y, c);
        if (p.life > (p.life0 * 3) / 4) w.pixel(x, y - 1, c);   // taller when fresh
    }

    if (s_ring.life) {
        int age = s_ring.life0 - s_ring.life;
        int r = 4 + age * 3;                                    // grows outward
        for (int k = 0; k < 24; k++) {
            int idx = (k * 32) / 24;                            // 24 pts from 32-LUT
            int x = s_ring.cx + ((lcos(idx) * r) >> 8);
            int y = s_ring.cy + ((lsin(idx) * r) >> 8);
            w.pixel(x, y, s_ring.col);
        }
    }
}

// ===========================================================================
//  Draw OVER sprites: sparks, coins, floating combat text.
// ===========================================================================
void vfxDrawOver(Canvas& w, uint32_t frame) {
    (void)frame;
    for (int i = 0; i < VFX_MAX; i++) {
        VfxParticle& p = s_p[i];
        if (!p.life) continue;
        int x = p.x >> 4, y = p.y >> 4;
        if (p.kind == VP_SPARK) {
            uint16_t c = (p.life > (p.life0 * 3) / 4) ? C_WHITE : p.col;   // white-hot then fade
            w.pixel(x, y, c);
            if (p.life > p.life0 / 2) {                                     // small cross when energetic
                w.pixel(x + 1, y, c);
                w.pixel(x, y + 1, c);
            }
        } else if (p.kind == VP_COIN) {
            w.fillRect(x, y, 2, 2, p.col);                                  // 2x2 coin
            w.pixel(x, y, C_WHITE);                                         // glint
        }
    }

    for (int i = 0; i < VFX_TEXT_MAX; i++) {
        VfxText& t = s_t[i];
        if (!t.life) continue;
        int x = t.x >> 4, y = t.y >> 4;
        uint16_t c = (t.life < t.life0 / 3) ? C_GREY : t.col;              // fade to grey
        w.txtc(t.s, x, y, t.scale, c);
    }
}

// ===========================================================================
//  Full-screen flash (drawn LAST). Soft = strobe border; hard = 2-frame pop.
// ===========================================================================
bool vfxFlashActive() { return s_flash.life > 0; }

void vfxDrawFlash(Canvas& w) {
    if (s_flash.life == 0) return;
    int age = s_flash.life0 - s_flash.life;
    if (s_flash.hard && age < 2) {
        w.fillRect(0, 0, W, H, s_flash.col);          // blinding pop (block-tier)
    } else {
        w.rect(0, 0, W, H, s_flash.col);              // 2px inset strobe border
        w.rect(1, 1, W - 2, H - 2, s_flash.col);
    }
}
