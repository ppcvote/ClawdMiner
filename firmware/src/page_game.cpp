// ============================================================================
//  page_game.cpp  --  PAGE 1: "CLAWD: CRYPTO DUNGEON"  (full-width auto-battler)
//
//  Clawd, an evolving crab hero, endlessly duels a rotating cast of crypto-dungeon
//  foes on a side-view stage while descending an ever-climbing floor counter. EVERY
//  number is REAL: mining == combat (live hashrate = MP, Claude $/hr burn = ATK),
//  a found SHARE = a CRIT loot chunk, evolution stage = hero tier + biome, a found
//  BLOCK = a legendary full-screen takeover, a hot GPU = an OVERHEAT debuff, idle +
//  no fresh data = RESTING (gains bank server-side).
//
//  This file is a pure VIEW. rpg.cpp owns ALL game state/logic (rpgUpdate() folds
//  the stat formulas + combat sim + event/toast/log layer); vfx.cpp owns the pooled
//  pixel FX. page_game translates rpg's semantic events into vfx spawns and stamps
//  the scene.
//
//  RENDER MODEL (unchanged contract; same as the dashboard page):
//    renderGame():
//      rpgUpdate(s, frame);                    // brain first (derives its own preds)
//      vfxUpdate(frame);                       // advance FX physics
//      if (events & EVOLVE) pagesMarkDirty();  // biome changed -> rebuild base
//      if (pagesDirty()) { buildStatic(base); pagesClearDirty(); }
//      memcpy(work.buf, base.buf);             // buf_work[:] = buf_base
//      <stamp per-frame FX onto work>          // HUD/enemy/hero/vfx/sheet/ledger
//
//  PERF DISCIPLINE (core-0 shared w/ WiFi+stratum+http, ~11fps, must yield to the
//  core-1 SHA256d miner): HEAVY static content (biome gradient, starfield, torches,
//  ledge, panel frames, divider, top-HUD chrome) is BAKED into pagesBase() and only
//  rebuilt on dirty (push / level-up / evolve / page-switch). Per-frame work stays
//  light: 2 drawSprite, ~90 HUD/sheet/ledger/log chars, 3-4 glowBar, the pooled vfx
//  (<=32 particles), and the EXPENSIVE primitives (fillCircle/ellipse/line) are
//  hard-capped <=6/frame: <=2 aura ellipse + <=1 hash-bolt fillCircle + <=3 lines
//  (weapon handle + slash). No heap, no RNG in the render path.
//
//  Signature/contract preserved: void renderGame(Canvas&, const SharedState&,
//  uint32_t). page_dashboard / main / border-flash / dirty model untouched.
// ============================================================================
#include "pages.h"
#include "pages_internal.h"
#include "display.h"
#include "shared_state.h"
#include "miner.h"
#include "config.h"
#include "sprites.h"        // CLAWD_IDLE / CLAWD_MINE / CLAWD_SLEEP
#include "sprites_rpg.h"    // GEAR_* overlays (foe sprites are owned by rpg.cpp)
#include "rpg.h"            // rpgUpdate + accessors (the game brain)
#include "vfx.h"            // pooled particle / text / one-shot FX

#include <string.h>
#include <stdio.h>
#include <math.h>

// ---------------------------------------------------------------------------
//  Derived layout constants (all anchors come from config.h RPG_*).
// ---------------------------------------------------------------------------
static constexpr int ARENA_CX  = W / 2;              // 160 (banner + status center)
static constexpr int HERO_CX   = RPG_HERO_CX;        // 64
static constexpr int FOE_CX    = RPG_ENEMY_CX;       // 256
static constexpr int GROUND_Y  = RPG_GROUND_Y;       // 110 (sprite feet baseline)

// ---------------------------------------------------------------------------
//  Breathing tables (deterministic bob; indexed by frame).
// ---------------------------------------------------------------------------
static const int BOB_FAST[] = { 0, 1, 2, 4, 5, 6, 6, 5, 4, 2, 1, 0 };
static const int BOB_SLOW[] = { 0, 1, 2, 3, 4, 4, 3, 2, 1, 0 };
static constexpr int BOB_FAST_N = (int)(sizeof(BOB_FAST) / sizeof(BOB_FAST[0]));
static constexpr int BOB_SLOW_N = (int)(sizeof(BOB_SLOW) / sizeof(BOB_SLOW[0]));
static const int FOE_BOB[] = { 0, 1, 2, 2, 1, 0, -1, -1 };
static constexpr int FOE_BOB_N = (int)(sizeof(FOE_BOB) / sizeof(FOE_BOB[0]));

// ===========================================================================
//  Small formatters
// ===========================================================================
static void fmtDiff(double d, char* o, size_t n) {
    if (d >= 1e6)      snprintf(o, n, "%.1fM", d / 1e6);
    else if (d >= 1e3) snprintf(o, n, "%.1fK", d / 1e3);
    else if (d >= 1.0) snprintf(o, n, "%.2f",  d);
    else               snprintf(o, n, "%.4f",  d);
}
static void fmtCoins(uint32_t v, char* o, size_t n) {
    if (v >= 1000000UL)   snprintf(o, n, "%.1fM", (double)v / 1e6);
    else if (v >= 10000U) snprintf(o, n, "%.1fK", (double)v / 1e3);
    else                  snprintf(o, n, "%lu",   (unsigned long)v);
}

// ===========================================================================
//  BAKED static layer  (dungeon biome + chrome). Rebuilt ONLY on dirty.
//  Reads the current stage's DUNGEON_THEME + hero scale so the shadow fits.
// ===========================================================================
static void buildStatic(Canvas& fb, const RpgStats& r) {
    const DungeonTheme& th = DUNGEON_THEME[r.stage];

    fb.fill(C_BG);

    // ---- arena vertical gradient (biome mood: ceil -> mid -> floor) --------
    const int aTop = RPG_ARENA_TOP;
    const int aH   = GROUND_Y - aTop;                 // arena air column height
    fb.fillRect(0, aTop,                W, aH / 3,             th.ceilc);
    fb.fillRect(0, aTop + aH / 3,       W, aH / 3,             th.midc);
    fb.fillRect(0, aTop + 2 * (aH / 3), W, aH - 2 * (aH / 3),  th.floorc);

    // ---- deterministic starfield + ore-vein gem sparkle (no RNG) ----------
    for (int i = 0; i < 40; i++) {
        int x = 4 + (i * 79 + 13) % (W - 8);
        int y = aTop + 2 + (i * i * 31 + i * 17) % (aH - 8);
        uint16_t c = (i % 7 == 0) ? th.gemA : ((i % 5 == 0) ? th.gemB : C_STAR);
        fb.pixel(x, y, c);
    }

    // ---- faint stone pillars for depth ------------------------------------
    fb.vline(24,     aTop, aH, C_STONE_D);
    fb.vline(W - 24, aTop, aH, C_STONE_D);

    // ---- two wall torches (baked glow discs + flame pip) ------------------
    fb.fillCircle(16,     aTop + 10, 3, C_TORCH); fb.pixel(16,     aTop + 10, C_AMBER);
    fb.fillCircle(W - 16, aTop + 10, 3, C_TORCH); fb.pixel(W - 16, aTop + 10, C_AMBER);

    // ---- ground ledge (y110..117) + accent top edge + drop shadows --------
    fb.fillRect(0, GROUND_Y, W, RPG_ARENA_BOT - GROUND_Y, C_GROUND);
    fb.hline(0, GROUND_Y, W, th.accent);
    for (int x = 6; x < W; x += 20) fb.vline(x, GROUND_Y + 1, 3, C_STONE_D);   // mortar
    int hs    = STAGE_STYLE[r.stage].scale;
    int hHalf = (hs ? CLAWD_COLS * hs : 44) / 2;
    fb.ellipse(HERO_CX, GROUND_Y + 3, hHalf, 3, C_STONE_D, true);
    fb.ellipse(FOE_CX,  GROUND_Y + 3, 26,    3, C_STONE_D, true);

    // ---- top HUD chrome: biome accent tab + divider -----------------------
    fb.fillRect(0, 0, 6, RPG_TOPBAR_H - 1, th.accent);
    fb.hline(0, RPG_TOPBAR_H - 1, W, C_DIMP);

    // ---- bottom HUD panel: bg + sheet|ledger divider ----------------------
    fb.fillRect(0, RPG_HUD_Y, W, H - RPG_HUD_Y, C_PANEL);
    fb.hline(0, RPG_HUD_Y - 1, W, C_STEEL_D);
    fb.vline(RPG_SHEET_DIV_X, RPG_HUD_Y, 39, C_GRID);
}

// ===========================================================================
//  Translate this-frame rpg events into pooled vfx spawns (at world coords).
// ===========================================================================
static void spawnEventFx(uint32_t ev, int hitDmg, const RpgStats& r) {
    const int foeMidY  = RPG_ENEMY_MIDY;
    const int heroMidY = GROUND_Y - 30;

    if (ev & RPG_EV_ULTIMATE) {        // player long-press nuke -- big magenta blast
        vfxFlash(C_MAGENTA, 6);
        vfxShake(7);
        vfxSparks(FOE_CX, foeMidY, 14, C_MAGENTA);
        vfxSparks(FOE_CX, foeMidY, 10, C_CRIT);
        vfxRing(FOE_CX, foeMidY, C_MAGENTA);
        vfxCoins(FOE_CX, GROUND_Y - 22, 8);
        vfxText(ARENA_CX, foeMidY - 18, "ULTIMATE!", C_MAGENTA, 2);
        if (hitDmg > 0) {
            char d[12]; snprintf(d, sizeof(d), "-%d", hitDmg);
            vfxText(FOE_CX, foeMidY, d, C_CRIT, 2);
        }
    }
    if (ev & RPG_EV_BLOCK) {           // legendary -- hard flash + hard shake
        vfxFlash(C_LEGEND, 12);
        vfxShake(8);
    }
    if (ev & RPG_EV_CRIT) {            // real share = crit loot burst
        vfxSparks(FOE_CX, foeMidY, 10, C_CRIT);
        vfxCoins (FOE_CX, GROUND_Y - 22, 6);
        vfxText  (FOE_CX, foeMidY - 12, "CRIT!", C_CRIT, 2);
        vfxRing  (FOE_CX, foeMidY, C_CRIT);
        vfxFlash (C_CRIT, 3);
        vfxShake (4);
    } else if (ev & RPG_EV_STRIKE) {   // ordinary auto-attack tick
        vfxSparks(FOE_CX, foeMidY, 4, C_WHITE);
        if (hitDmg > 0) {
            char d[10]; snprintf(d, sizeof(d), "-%d", hitDmg);
            vfxText(FOE_CX + 6, foeMidY - 6, d, C_WHITE, 1);
        }
    }
    if (ev & RPG_EV_FLOORCLEAR) {      // foe felled -> loot rain + ring
        vfxCoins(FOE_CX, GROUND_Y - 22, 8);
        vfxRing (FOE_CX, foeMidY, DUNGEON_THEME[r.stage].accent);
        vfxText (FOE_CX, foeMidY - 4, "CLEAR!", C_AMBER, 1);
        vfxShake(3);
    }
    if (ev & RPG_EV_ACCEPT)  vfxText(HERO_CX, heroMidY, "+LOOT", C_GREEN, 1);
    if (ev & RPG_EV_LEVELUP) { vfxRing(HERO_CX, heroMidY, C_PURPLE);  vfxFlash(C_PURPLE, 3); }
    if (ev & RPG_EV_EVOLVE)  { vfxRing(HERO_CX, heroMidY, C_MAGENTA); vfxFlash(C_MAGENTA, 4); vfxShake(3); }
}

// ===========================================================================
//  Top HUD (live): depth | foe name / status | LV + coins.  (jitters w/ shake)
// ===========================================================================
static void drawTopHud(Canvas& fb, const RpgStats& r, const RpgEnemy& en,
                       int depth, int sx, int sy) {
    const DungeonTheme& th = DUNGEON_THEME[r.stage];

    // depth (dungeon floor) at the left, in biome accent
    char db[10]; snprintf(db, sizeof(db), "B%d", depth);
    fb.txt(db, 10 + sx, 3 + sy, 1, th.accent);

    // center: foe name while fighting, else the current status
    if (en.active) {
        fb.txtc(en.name, ARENA_CX + sx, 3 + sy, 1, en.isBoss ? C_BOSS : th.accent);
    } else {
        const char* stt; uint16_t stc;
        if (r.stage == 0)   { stt = "INCUBATING..."; stc = C_CLAW; }
        else if (r.resting) { stt = "RESTING zzz";   stc = C_BLUE; }
        else                { stt = "SCOUTING...";   stc = C_GREY; }
        fb.txtc(stt, ARENA_CX + sx, 3 + sy, 1, stc);
    }

    // right: coins (amber) hard-right, LV (purple) just left of it
    char cb[12]; fmtCoins(r.coins, cb, sizeof(cb));
    int clen = (int)strlen(cb);
    int cx = W - clen * 8 - 2;
    fb.txt(cb, cx + sx, 3 + sy, 1, C_AMBER);
    char lb[10]; snprintf(lb, sizeof(lb), "LV%d", r.lvl);
    int llen = (int)strlen(lb);
    fb.txt(lb, cx - 4 - llen * 8 + sx, 3 + sy, 1, C_PURPLE);
}

// ===========================================================================
//  Enemy HP bar (y16..22).  Stamped only while a foe is active.
// ===========================================================================
static void drawEnemyHp(Canvas& fb, const RpgEnemy& en, int sx, int sy) {
    if (!en.active) return;
    if (en.isBoss) fb.txt("!", 100 + sx, RPG_EHP_Y + 1 + sy, 1, C_BOSS);
    fb.txt("HP", 118 + sx, RPG_EHP_Y + 1 + sy, 1, C_GREY);
    uint16_t c = en.isBoss ? C_BOSS : C_HPBAR;
    fb.glowBar(140 + sx, RPG_EHP_Y + sy, 170, 7, en.hpRatio, c);
}

// ===========================================================================
//  Hero: evolving Clawd + gear + aura + weapon-swing + blink.  (feet at GROUND_Y)
// ===========================================================================
static void drawHero(Canvas& w, const RpgStats& r, int frame,
                     bool resting, bool casting, int sx, int sy) {
    // ---- EGG (stage 0): pulsing egg with a crack, no gear ----------------
    if (r.stage == 0) {
        const uint16_t body = STAGE_STYLE[0].body;
        int ex = HERO_CX + sx;
        int pulse = (frame % 12) < 6 ? (frame % 12) : (12 - (frame % 12));
        int ey = GROUND_Y - 26 + sy - pulse / 3;
        w.ellipse(ex, ey, 16, 22, body, true);
        w.ellipse(ex, ey, 16, 22, C_WHITE);
        w.line(ex - 3, ey - 8, ex + 2, ey,     C_WHITE);
        w.line(ex + 2, ey,     ex - 2, ey + 8, C_WHITE);
        if ((frame / 6) % 2) w.txtc("?", ex, ey - 34, 2, C_GREY);
        return;
    }

    const int hs   = STAGE_STYLE[r.stage].scale;
    const uint16_t body = STAGE_STYLE[r.stage].body;
    const int spw  = CLAWD_COLS * hs;
    const int sprH = CLAWD_ROWS * hs;

    // lunge toward the foe (right) on the strike beat
    int lunge = (casting && (frame % RPG_ATK_PERIOD) < 2) ? RPG_STRIKE_LUNGE : 0;
    const int hx  = HERO_CX - spw / 2 + sx + lunge;
    const int bob = resting ? BOB_SLOW[(frame / 2) % BOB_SLOW_N] : BOB_FAST[frame % BOB_FAST_N];
    const int hy  = GROUND_Y - sprH + bob + sy;
    const int hcx = hx + spw / 2, hcy = hy + sprH / 2;

    // ---- aura ring(s) behind the hero (<=2 ellipse; unlock by stage) ------
    if (r.auraTier > 0 && !resting) {
        int pulse = (frame % 12) < 6 ? (frame % 12) : (12 - (frame % 12));
        int rr = spw / 2 + 4 + pulse;
        uint16_t ac = r.auraTier >= 3 ? C_MAGENTA : (r.auraTier == 2 ? C_AMBER : C_STEEL);
        w.ellipse(hcx, hcy, rr, rr - 6, ac);
        if (r.auraTier >= 3) w.ellipse(hcx, hcy, rr + 3, rr - 3, C_PURPLE);
    }

    // ---- hero body frame --------------------------------------------------
    const char* const* sp;
    if (resting) {
        sp = CLAWD_SLEEP;
        if ((frame / 5) % 2) {
            w.txt("z", hx + spw - 2, hy - 6,  2, C_BLUE);
            w.txt("Z", hx + spw + 8, hy - 16, 3, C_BLUE);
        }
    } else {
        int period = casting ? 2 : 6;               // fast hammer while hashing
        sp = ((frame / period) % 2) ? CLAWD_MINE : CLAWD_IDLE;
    }
    w.drawSprite(sp, CLAWD_ROWS, hx, hy, hs, body);

    // ---- gear overlays (unlock by LEVEL; tinted by tier) ------------------
    if (!resting) {
        uint16_t gc = rpgGearColor(r.gearTier);
        if (r.gearTier == 2)      w.drawSprite(GEAR_HELM_BAND, CLAWD_ROWS, hx, hy, hs, gc);
        else if (r.gearTier >= 3) w.drawSprite(GEAR_HELM_FULL, CLAWD_ROWS, hx, hy, hs, gc);
        if (r.gearTier >= 4)      w.drawSprite(GEAR_PAULDRONS, CLAWD_ROWS, hx, hy, hs, gc);
    }

    // ---- blink ------------------------------------------------------------
    if (!resting && (frame % 22) < 2) {
        w.fillRect(hx + 5 * hs, hy + 5 * hs, hs, hs, body);
        w.fillRect(hx + 9 * hs, hy + 5 * hs, hs, hs, body);
        w.hline(hx + 5 * hs, hy + 6 * hs, hs, C_BLACK);
        w.hline(hx + 9 * hs, hy + 6 * hs, hs, C_BLACK);
    }

    // ---- pickaxe swing toward the foe (1 line + fillRect; cheap) ----------
    if (casting) {
        int rx = hx + spw - 2;
        int ry = hy + sprH - 8;
        int phase = (frame / 2) % 4;
        int lift  = (phase == 0) ? 0 : (phase == 1 ? 5 : (phase == 2 ? 11 : 14));
        int px = rx - 8, py = ry - 9 - lift;
        uint16_t wc = rpgGearColor(r.gearTier);
        w.line(px + 8, py + lift, px, py, wc);          // handle (1 expensive line)
        int hw = 8 + (r.gearTier >= 3 ? 2 : 0);
        w.fillRect(px - 3, py - 2, hw, 3, C_WHITE);     // head (cheap)
        w.fillRect(px - 3, py - 2, 2, 3, wc);
    }

    // ---- sweat "!" when overheating or grinding hard ----------------------
    if ((r.overheat || casting) && (frame / 3) % 2)
        w.txt("!", hcx + spw / 2 - 2, hy - 12, 3, r.overheat ? C_RED : C_AMBER);
}

// ===========================================================================
//  Enemy sprite: hit-flash (white body) + recoil knockback + a slash on STRIKE.
// ===========================================================================
static void drawEnemy(Canvas& w, const RpgEnemy& en, uint32_t ev, int frame, int sx, int sy) {
    if (!en.active) return;
    const int es = en.scale;
    const int ew = en.cols * es, eh = en.rows * es;
    int knock = en.flash > 0 ? RPG_STRIKE_LUNGE : 0;        // pushed away from hero (+x)
    const int ex = FOE_CX - ew / 2 + sx + knock;
    const int ey = GROUND_Y - eh + FOE_BOB[(frame / 2) % FOE_BOB_N] + sy;

    uint16_t body = en.flash > 0 ? C_WHITE : en.color;
    w.drawSprite(en.sprite, en.rows, ex, ey, es, body);

    // slash arc on a strike beat (<=2 expensive lines)
    if (ev & (RPG_EV_STRIKE | RPG_EV_CRIT)) {
        uint16_t sc = (ev & RPG_EV_CRIT) ? C_CRIT : C_WHITE;
        w.line(ex - 2, ey + 2, ex + ew - 2, ey + eh - 4, sc);
        w.line(ex - 2, ey + 8, ex + ew - 6, ey + eh - 2, sc);
    }
}

// ===========================================================================
//  Hash-bolt: a mana projectile crossing hero -> foe while casting (1 fillCircle).
// ===========================================================================
static void drawHashBolt(Canvas& w, bool casting, int frame) {
    if (!casting) return;
    int t = frame % 10;                                     // 0..9 sweep
    int bx = HERO_CX + 14 + (FOE_CX - HERO_CX - 28) * t / 9;
    int by = (GROUND_Y - 30) + (RPG_ENEMY_MIDY - (GROUND_Y - 30)) * t / 9;
    w.fillCircle(bx, by, 2, C_CYAN);
    w.pixel(bx, by, C_WHITE);
}

// ===========================================================================
//  Character sheet (bottom-left, x2..154).  Live values, cheap chars/glowBar.
// ===========================================================================
static void drawSheet(Canvas& fb, const RpgStats& r) {
    char b[12];
    // HP (green>.5 / amber>.25 / red)
    uint16_t hpc = r.hpRatio > 0.5f ? C_GREEN : (r.hpRatio > 0.25f ? C_AMBER : C_HPBAR);
    fb.txt("HP", 4, 121, 1, C_GREY);
    fb.glowBar(28, 120, 90, 8, r.hpRatio, hpc);
    snprintf(b, sizeof(b), "%d", r.hp); fb.txt(b, 122, 121, 1, C_WHITE);
    // EN (mana == live hashrate)
    fb.txt("EN", 4, 131, 1, C_GREY);
    fb.glowBar(28, 130, 90, 8, r.mpRatio, C_MPBAR);
    snprintf(b, sizeof(b), "%d", r.mp); fb.txt(b, 122, 131, 1, C_WHITE);
    // ATK (crit-gold while casting) | DEF
    snprintf(b, sizeof(b), "ATK %d", r.atk); fb.txt(b, 4,  141, 1, r.casting ? C_CRIT : C_WHITE);
    snprintf(b, sizeof(b), "DEF %d", r.def); fb.txt(b, 86, 141, 1, C_WHITE);
    // LCK | SPD | CR% (compact)
    snprintf(b, sizeof(b), "LCK%d", r.luck); fb.txt(b, 4,  149, 1, C_WHITE);
    snprintf(b, sizeof(b), "SPD%d", r.spd);  fb.txt(b, 60, 149, 1, C_WHITE);
    snprintf(b, sizeof(b), "CR%d%%", r.critPct); fb.txt(b, 108, 149, 1, C_CRIT);
}

// ===========================================================================
//  BTC "DUNGEON" ledger (bottom-right, x160..318).  Live miner publish ~1x/sec.
// ===========================================================================
static void drawLedger(Canvas& fb, const SharedState& s, bool hashing) {
    const int bx = 162;
    const char* pool; uint16_t pc;
    if (s.poolConnected && s.jobActive) { pool = "DUNGEON: OPEN"; pc = C_GREEN; }
    else if (s.poolConnected)           { pool = "DUNGEON: SYNC"; pc = C_AMBER; }
    else                                { pool = "DUNGEON: SHUT"; pc = C_RED;   }
    fb.txt(pool, bx, 121, 1, pc);

    char b[24];
    snprintf(b, sizeof(b), "%.1f KH/s", (double)s.khs);
    fb.txt(b, bx, 131, 1, hashing ? C_GREEN : C_GREY);

    snprintf(b, sizeof(b), "S%lu A%lu R%lu",
             (unsigned long)s.shares, (unsigned long)s.accepted, (unsigned long)s.rejected);
    fb.txt(b, bx, 141, 1, C_WHITE);

    char d[16]; fmtDiff(s.bestDiff, d, sizeof(d));
    snprintf(b, sizeof(b), "BEST %s", d);
    fb.txt(b, bx, 149, 1, C_MAGENTA);
}

// ===========================================================================
//  EVO bar + scrolling combat-log ticker (y158..169).
// ===========================================================================
static void drawEvoAndLog(Canvas& fb, const RpgStats& r, bool casting, int frame) {
    // EVO / evolution progress track
    if (r.maxForm) fb.txtc("* MAX FORM *", ARENA_CX, 158, 1, C_CRIT);
    else           fb.glowBar(2, 158, 316, 4, r.xpRatio, C_MAGENTA);

    // build a ticker from the combat-log ring (newest -> oldest)
    char ticker[96]; ticker[0] = '\0';
    int used = 0;
    for (int i = 0; i < RPG_LOG_LINES; i++) {
        const char* ln = rpgLog(i);
        if (!ln || !ln[0]) continue;
        int n = snprintf(ticker + used, sizeof(ticker) - used, "%s  //  ", ln);
        if (n <= 0) break;
        used += n;
        if (used >= (int)sizeof(ticker) - 1) break;
    }
    if (used > 0) {
        uint16_t tc = casting ? DUNGEON_THEME[r.stage].accent : C_DIMP;
        int span = used * 8 + W;                            // pixel loop length
        int sxo  = W - (int)((frame * 2) % span);           // scroll right->left
        fb.txt(ticker, sxo, 161, 1, tc);
    }
}

// ===========================================================================
//  Achievement badge strip (arena top-left) + toast/banner (center of arena).
// ===========================================================================
static void drawBadgesAndToast(Canvas& w, const RpgStats& r) {
    uint32_t mask = rpgAchMask();
    int bx = 2, by = RPG_TOPBAR_H + 1;
    for (int i = 0; i < ACH_COUNT; i++) {
        bool got = mask & (1u << i);
        w.txt(rpgAchIcon(i), bx, by, 1, got ? C_CRIT : C_DIMP);
        bx += 8;
    }

    const RpgToast& t = rpgActiveToast();
    if (t.kind == RPG_T_NONE || t.kind == RPG_T_BLOCK) return;   // block = full-screen

    const int by2 = 40;
    switch (t.kind) {
        case RPG_T_LEVELUP:
            w.fillRect(ARENA_CX - 70, by2 - 3, 140, 20, C_DIMP);
            w.rect(ARENA_CX - 70, by2 - 3, 140, 20, C_CRIT);
            w.txtc(t.line1, ARENA_CX, by2, 2, C_CRIT);
            break;
        case RPG_T_EVOLVE:
            w.fillRect(ARENA_CX - 84, by2 - 4, 168, 30, C_PURPLE);
            w.txtc(t.line1, ARENA_CX, by2, 2, C_WHITE);
            w.txtc(t.line2, ARENA_CX, by2 + 16, 1, C_CRIT);
            break;
        case RPG_T_FLOOR:
            w.fillRect(ARENA_CX - 60, by2, 120, 18, C_STONE);
            w.rect(ARENA_CX - 60, by2, 120, 18, DUNGEON_THEME[r.stage].accent);
            w.txtc(t.line1, ARENA_CX, by2 + 5, 2, C_WHITE);
            break;
        case RPG_T_ACH:
            w.fillRect(ARENA_CX - 74, RPG_TOPBAR_H + 2, 148, 12, C_GRID);
            w.rect(ARENA_CX - 74, RPG_TOPBAR_H + 2, 148, 12, C_CRIT);
            w.txtc(t.line1, ARENA_CX, RPG_TOPBAR_H + 5, 1, C_CRIT);
            break;
        default: break;
    }
}

// ===========================================================================
//  LEGENDARY BLOCK takeover -- full-screen, drawn LAST (over everything).
//  Radiating gold rings animated from the frame counter (rare state; 3 ellipse ok).
// ===========================================================================
static void drawBlockTakeover(Canvas& w, const SharedState& s, uint32_t frame) {
    w.fillRect(0, 0, W, H, C_BLACK);
    for (int k = 0; k < 3; k++) {
        int rr = 12 + (int)((frame * 6 + k * 22) % 96);
        w.ellipse(W / 2, H / 2, rr, rr - 4, (k & 1) ? C_LEGEND : C_AMBER);
    }
    if ((frame / 2) % 2) w.txtc("!! BLOCK FOUND !!", W / 2, 34, 2, C_LEGEND);
    w.txtc("LEGENDARY BOSS SLAIN", W / 2, 66, 1, C_CRIT);
    char d[16]; fmtDiff(s.bestDiff, d, sizeof(d));
    char l[28]; snprintf(l, sizeof(l), "DIFF %s", d);
    w.txtc(l, W / 2, 86, 1, C_WHITE);
    w.txtc("+ EPIC LOOT MINTED +", W / 2, 104, 1, C_AMBER);
}

// ===========================================================================
//  renderGame()  --  the frame. Signature/contract preserved.
// ===========================================================================
void renderGame(Canvas& work, const SharedState& s, uint32_t frame) {
    // 1) advance the game brain FIRST (derives casting/fresh internally), then FX.
    rpgUpdate(s, frame);
    vfxUpdate(frame);

    const RpgStats& r  = rpgStats();
    const RpgEnemy& en = rpgEnemy();
    const uint32_t  ev = rpgEvents();
    const int    depth = rpgDepth();
    const bool casting = r.casting;
    const bool resting = r.resting;

    // 2) an evolution changed the biome -> force a base rebuild THIS frame.
    if (ev & RPG_EV_EVOLVE) pagesMarkDirty();

    // 3) rebuild the heavy static layer only on dirty (push/level/evo/switch).
    Canvas& base = pagesBase();
    if (pagesDirty()) { buildStatic(base, r); pagesClearDirty(); }

    // 4) buf_work[:] = buf_base
    memcpy(work.buf, base.buf, (size_t)work.w * (size_t)work.h * sizeof(uint16_t));

    // 5) turn semantic events into pooled particle FX (world-space).
    spawnEventFx(ev, rpgHitDmg(), r);

    // 6) ambient embers: ember-orange while grinding, mp-blue while idle (drip).
    if ((frame % 8) == 0 && r.stage > 0) {
        uint16_t mc = casting ? C_EMBER : C_MPBAR;
        vfxEmber(HERO_CX - 10 + (int)(frame % 20), GROUND_Y - 4, mc);
    }

    // 7) foreground-camera shake offset (add to sprites/HUD only, NOT particles).
    const int sx = vfxShakeX(), sy = vfxShakeY();

    // 8) top HUD + enemy HP bar (jitter together under shake).
    drawTopHud (work, r, en, depth, sx, sy);
    drawEnemyHp(work, en, sx, sy);

    // 9) FX behind the sprites (embers + expanding ring).
    vfxDrawUnder(work, frame);

    // 10) hero + foe + projectiles (2 drawSprite + capped expensive primitives).
    drawHero    (work, r, (int)frame, resting, casting, sx, sy);
    drawEnemy   (work, en, ev, (int)frame, sx, sy);
    drawHashBolt(work, casting, (int)frame);

    // 11) FX over the sprites (sparks + coins + floating combat text).
    vfxDrawOver(work, frame);

    // 12) bottom HUD: character sheet | BTC ledger | EVO bar + log ticker.
    drawSheet    (work, r);
    drawLedger   (work, s, casting);
    drawEvoAndLog(work, r, casting, (int)frame);

    // 13) achievement badges + toast/banner overlays.
    drawBadgesAndToast(work, r);

    // 14) full-screen flash (block-tier strobe), then the legendary takeover last.
    if (vfxFlashActive() && !rpgBlockActive()) vfxDrawFlash(work);
    if (rpgBlockActive()) drawBlockTakeover(work, s, frame);
}
