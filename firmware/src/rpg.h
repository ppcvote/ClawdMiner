// ============================================================================
//  rpg.h  --  PAGE 1 GAME BRAIN: the stateful RPG + auto-battler model
//
//  ONE module owns all game STATE + LOGIC for "CLAWD: CRYPTO DUNGEON"; page_game
//  .cpp is a pure VIEW that reads the accessors below and stamps pixels. This is
//  the reconciliation of design lenses #2 (RPG systems/progression), #3 (mining-
//  as-combat auto-battler) and the event/toast layer into a single frame-driven
//  brain, so the renderer never invents numbers or holds combat state.
//
//  ENTRY POINT (called once per frame, FIRST, by renderGame):
//      rpgUpdate(const SharedState& s, uint32_t frame);
//  It derives its own predicates internally -- hashing = minerIsHashing()
//  (rpg.cpp includes miner.h) and fresh = stateIsFresh(s) -- advances the
//  character sheet, the combat simulation, the toast/banner queue and the combat
//  log, then the page reads the const accessors. Everything is DETERMINISTIC:
//  motion/spread come from the frame counter + small LUTs, never esp_random().
//
//  AUTHORITY MODEL
//    PC-authoritative (read only, never invented): g_lvl, g_stage, g_coins,
//    g_prog, g_ltok, g_nxt. DERIVED locally + deterministically: HP/MP/ATK/DEF/
//    LUCK/SPD, gear/aura tier, prestige, achievements, AND the board-local combat
//    flavor (enemy roster, per-floor HP, depth). Coins/XP keep banking server-side
//    while idle, so the game truly plays itself; GPIO0 only flips pages.
//
//  REAL METRIC -> STAT MAP (exact formulas in rpg.cpp; tunables in config.h):
//    LV    = g_lvl                                   (PC-authoritative)
//    STAGE = g_stage 0..5 -> evolution tier+title    (PC-authoritative)
//    HPmax = RPG_HP_BASE + LV*RPG_HP_PER_LVL + STAGE*RPG_HP_PER_STG
//    HP    = HPmax * overheat-debuff  (gtemp>=GAME_SWEAT_TEMP drains the bar)
//    MP    = 100 * clamp(khs / RPG_KHS_FULL)         (mana/energy = REAL hashrate)
//    ATK   = RPG_ATK_BASE + LV*2 + burn*RPG_BURN_ATK (DPS = REAL Claude $/hr burn)
//    DEF   = RPG_DEF_BASE + LV + STAGE*6
//    LUCK  = clamp(log10(bestDiff)*12 + STAGE*2)     (crit/luck = REAL best share)
//    SPD   = 8 + STAGE*2 + khs*0.4 ; CRIT% = clamp(5 + LUCK/2)
//    XP    = g_prog toward g_nxt (g_nxt==0 => MAX FORM)
//
//  MINING-AS-COMBAT (why the fight is ALIVE despite rare real shares):
//    Clawd auto-battles a rotating dungeon foe. Damage accrues CONTINUOUSLY from
//    real activity -- dps = ATK*RPG_DMG_ATK_K + MP*RPG_DMG_MP_K, applied every
//    frame while hashing -- so a foe visibly loses HP even between shares. A real
//    SHARE is the spice: a CRIT that removes RPG_SHARE_CHUNK of maxHP. Fell a foe
//    -> depth++ + next roster entry (HP scales powf(RPG_HP_GROWTH, depth)); every
//    RPG_BOSS_INTERVAL floors is a boss (RPG_BOSS_HP_MULT HP). A real BLOCK
//    (bestDiff >= RPG_BLOCK_DIFF, astronomically rare) = a LEGENDARY world-boss
//    takeover. gtemp high = OVERHEAT (dps *= RPG_OVERHEAT_MULT + HP bar drains);
//    no work + no fresh data = RESTING (combat frozen, hero sleeps).
//
//  This header declares PODs + pure/stateful functions only. rpg.cpp owns the
//  tables + all file-static session state (no NVS on this board; combat + achieve-
//  ments re-derive from the live counters within seconds after a reboot).
// ============================================================================
#pragma once
#include <Arduino.h>
#include "shared_state.h"

// ===========================================================================
//  1) DERIVED CHARACTER SHEET (rpgStats()). Plain value type; rebuilt each frame.
// ===========================================================================
struct RpgStats {
    int         lvl;            // = g_lvl (>=1)                 PC-authoritative
    int         stage;          // = g_stage clamped 0..5        PC-authoritative
    const char* title;          // epic evolution title  (e.g. "STEEL REAVER")
    const char* klass;          // short class tag        (e.g. "REAVER")

    int   hp,  hpMax;           // vitality (level+form), drained by overheat
    int   mp,  mpMax;           // energy/mana == live hashrate
    int   atk, def, luck, spd;  // derived combat stats (formulas above)
    int   critPct;              // crit-chance flavor from LUCK

    float hpRatio, mpRatio, xpRatio;  // 0..1 bar fills (xpRatio == g_prog)

    int   gearTier;             // 0..5 weapon/armor tier -- unlocks by LEVEL
    int   auraTier;             // 0..3 aura ring        -- unlocks by STAGE
    int   prestige;             // ascension stars: ltok past CYBER / PRESTIGE_STEP

    bool  casting;              // minerIsHashing() -- actively attacking/mining
    bool  overheat;             // fresh telemetry && gtemp >= GAME_SWEAT_TEMP
    bool  resting;              // no work && no fresh data -- idle gains bank offline
    bool  maxForm;              // g_nxt == 0 (CYBER / final evolution)

    uint32_t coins;             // = g_coins (PC-authoritative)
    uint64_t ltok;              // = g_ltok  (PC-authoritative lifetime tokens)
    double   bestDiff;          // = bestDiff (LUCK / crit readout)
};

// ===========================================================================
//  2) CURRENT FOE (rpgEnemy()). The board-local auto-battler opponent.
//     active == false at STAGE 0 (egg incubating) or while RESTING -> the page
//     draws the egg/sleep scene and skips the enemy + HP bar.
// ===========================================================================
struct RpgEnemy {
    bool               active;   // false -> no combat scene this frame (egg/rest)
    const char*        name;     // "NONCE SLIME" ... "DIFFICULTY DRAGON"
    const char* const* sprite;   // char-grid rows (FOE_* / FOE_DRAGON in sprites_rpg.h)
    int                rows;     // FOE_ROWS (10) or BOSS_ROWS (12)
    int                cols;     // FOE_COLS (12) or BOSS_COLS (14) -- centering = cols*scale
    int                scale;    // draw scale (normal 4, boss 5)
    uint16_t           color;    // body tint (pass as drawSprite `body`)
    bool               isBoss;
    float              hpRatio;  // 0..1 -> the enemy HP bar
    uint8_t            flash;    // >0 = white hit-flash frames left (recoil read)
};

// ===========================================================================
//  3) PER-FRAME COMBAT EVENTS (rpgEvents() bitmask). The page translates these
//     into vfx spawns (sparks/coins/floating-text) + shake at the foe/hero coords.
//     This IS the "floating-text queue" driver: on STRIKE/CRIT the page reads
//     rpgHitDmg() and calls vfxText(); rpg owns the SEMANTIC event, vfx owns the
//     pooled pixels (see the reconciliation note in the design doc).
// ===========================================================================
enum {
    RPG_EV_STRIKE     = 1u << 0,  // a visible auto-attack landed this frame
    RPG_EV_CRIT       = 1u << 1,  // a real SHARE landed = crit chunk
    RPG_EV_FLOORCLEAR = 1u << 2,  // foe felled this frame -> depth advanced
    RPG_EV_SPAWN      = 1u << 3,  // a new foe spawned this frame
    RPG_EV_LEVELUP    = 1u << 4,  // g_lvl increased this frame
    RPG_EV_EVOLVE     = 1u << 5,  // g_stage increased this frame (base marked dirty)
    RPG_EV_BLOCK      = 1u << 6,  // bestDiff crossed RPG_BLOCK_DIFF (legendary)
    RPG_EV_ACCEPT     = 1u << 7,  // mining.submit accepted (accepted++ = "+LOOT")
    RPG_EV_ULTIMATE   = 1u << 8,  // player long-pressed GPIO0 -> ultimate nuke this frame
};

// ===========================================================================
//  4) TOAST / BANNER QUEUE (rpgActiveToast()). One semantic notification shown at
//     a time; a rarer event supersedes a mundane one. RPG_T_BLOCK also opens the
//     full-screen takeover window -- the page checks rpgBlockActive() for that.
// ===========================================================================
enum {
    RPG_T_NONE = 0,
    RPG_T_FLOOR,     // "FLOOR n" (foe felled)
    RPG_T_LEVELUP,   // "LEVEL UP!"
    RPG_T_EVOLVE,    // "EVOLVED!" + new title
    RPG_T_ACH,       // achievement unlocked
    RPG_T_BLOCK,     // legendary BLOCK found (drives the takeover)
};
struct RpgToast {
    uint8_t  kind;       // RPG_T_* (RPG_T_NONE => nothing to draw)
    uint32_t bornFrame;  // frame it started (for drop-in / age animation)
    uint16_t ttl;        // total frames it lives
    char     line1[20];
    char     line2[20];
};

// ===========================================================================
//  5) ACHIEVEMENTS (session-scoped latch in rpg.cpp; re-earns after reboot).
// ===========================================================================
enum {
    ACH_FIRST_LOOT = 0,   // shares >= 1
    ACH_LOOT_10,          // shares >= 10
    ACH_LOOT_100,         // shares >= 100
    ACH_DEEP_DIVE,        // bestDiff >= RPG_DEEP_DIFF
    ACH_1B_CLUB,          // g_ltok >= RPG_1B_TOK
    ACH_MAX_FORM,         // g_stage >= 5 (CYBER)
    ACH_BLOCK,            // bestDiff >= RPG_BLOCK_DIFF (legendary)
    ACH_COUNT
};

// ===========================================================================
//  LIFECYCLE + ACCESSORS
//  Contract: call rpgUpdate() exactly ONCE per frame, BEFORE reading any accessor.
//  All accessors return references/values into rpg.cpp's file-static state that
//  rpgUpdate() just refreshed (no recomputation, cheap reads).
// ===========================================================================
void rpgInit();                                    // zero all session state (guarded, once)
void rpgUpdate(const SharedState& s, uint32_t frame); // advance the whole brain

// Player pressed-and-held GPIO0 on the RPG page: queue an ULTIMATE that the next
// rpgUpdate() spends on the current foe (huge chunk + RPG_EV_ULTIMATE event).
void rpgTriggerUltimate();

// ---- ACTUAL model used by page_game.cpp (compute-into-caller-struct) ---------
// rpgCompute() fills a caller-owned RpgStats from the shared snapshot each frame.
// rpgAchievementsUpdate() returns the earned achievement bitmask and, when
// justUnlocked != nullptr, writes the newly-earned achievement index (or -1).
void     rpgCompute(const SharedState& s, bool hashing, bool fresh, RpgStats* o);
uint32_t rpgAchievementsUpdate(const SharedState& s, int* justUnlocked);

const RpgStats& rpgStats();     // character sheet (this frame)
const RpgEnemy& rpgEnemy();     // current foe view (active==false => egg/rest scene)
int             rpgDepth();     // floor/basement counter (monotonic; seeded from g_lvl)
uint32_t        rpgEvents();    // this-frame combat event bitmask (RPG_EV_*)
int             rpgHitDmg();    // damage number for this frame's STRIKE/CRIT (0 if none)
const RpgToast& rpgActiveToast(); // current banner (kind==RPG_T_NONE if none/expired)
bool            rpgBlockActive(); // legendary BLOCK-found takeover window open?
const char*     rpgLog(int i);  // combat-log ring buffer: i=0 newest .. i<RPG_LOG_LINES ("" if empty)

// ---- gear visual contract (page passes the color as drawSprite `body`) -------
//   gearTier by LEVEL: 0 bare | 1 wood pick | 2 iron+band | 3 iron+helm |
//                      4 gold set | 5 cyber rig      (overlays in sprites_rpg.h)
uint16_t    rpgGearColor(int gearTier);
const char* rpgGearName (int gearTier);

// ---- achievements (badge row + toast labels) --------------------------------
uint32_t    rpgAchMask();       // earned bitmask (for the badge strip)
const char* rpgAchName(int idx);// toast label ("FIRST LOOT!")
const char* rpgAchIcon(int idx);// 1-char badge glyph for the badge row
