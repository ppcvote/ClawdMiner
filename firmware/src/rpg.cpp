// ============================================================================
//  rpg.cpp  --  PAGE 1 GAME BRAIN for "CLAWD: CRYPTO DUNGEON".
//
//  ONE stateful module: folds the metric->stat formulas (lens #2), the mining-
//  as-combat auto-battler (lens #3) and the event/toast/combat-log layer into a
//  single deterministic, frame-driven brain. page_game.cpp is a pure VIEW that
//  calls rpgUpdate() FIRST each frame, then reads the const accessors.
//
//  This SUPERSEDES the old rpgCompute()-only module: the exact same stat formulas
//  now live INSIDE rpgUpdate() (against the config RPG_* tunables -- the single
//  source of truth). rpg.cpp derives its own predicates -- hashing =
//  minerIsHashing() and fresh = stateIsFresh(s) -- so the caller just passes
//  (s, frame). Everything is DETERMINISTIC: motion/spread come from the frame
//  counter, never esp_random(). No heap, no NVS (combat + achievements re-derive
//  from the live counters within seconds after a reboot).
// ============================================================================
#include "rpg.h"
#include "config.h"
#include "miner.h"          // minerIsHashing()
#include "sprites_rpg.h"    // FOE_* roster + FOE_DRAGON boss (this TU's copy)

#include <math.h>
#include <string.h>
#include <stdio.h>

// ---------------------------------------------------------------------------
//  Evolution tier tables (index by g_stage 0..5). Kept short enough to render
//  at scale-1 inside the ~150px character-sheet strip.
// ---------------------------------------------------------------------------
static const char* const RPG_TITLE[STAGE_COUNT] = {
    "DORMANT SPAWN",   // 0 EGG      -- not yet hatched
    "HATCHLING",       // 1 BABY
    "SHELL KNIGHT",    // 2 CRAB
    "STEEL REAVER",    // 3 ARMORED
    "GILDED WARLORD",  // 4 GOLDEN
    "CYBER ASCENDANT", // 5 CYBER (max form)
};
static const char* const RPG_CLASS[STAGE_COUNT] = {
    "SPAWN", "SQUIRE", "KNIGHT", "REAVER", "WARLORD", "ASCEND",
};

// ---------------------------------------------------------------------------
//  Gear tiers unlock by LEVEL (independent of body-color evolution so gear
//  escalates smoothly even within a stage). tint -> drawSprite() `body`.
// ---------------------------------------------------------------------------
static const int GEAR_LVL[6] = { 0, 5, 15, 30, 50, 80 };   // level floor per tier
static const char* const GEAR_NAME[6] = {
    "BARE CLAW", "WOOD PICK", "IRON PICK", "IRON HELM", "GOLD SET", "CYBER RIG",
};

// Small clamp helpers (no <algorithm> to keep it lean on the MCU).
static inline int   iclamp(int v, int lo, int hi)       { return v < lo ? lo : (v > hi ? hi : v); }
static inline float fclamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint16_t rpgGearColor(int t) {
    switch (t) {
        case 0:  return C_CLAW;    // bare orange claw
        case 1:  return C_CRAB;    // lashed wood -- warm brown-orange
        case 2:  return C_GREY;    // iron
        case 3:  return C_STEEL;   // iron + helm
        case 4:  return C_AMBER;   // gold
        default: return C_MAGENTA; // cyber
    }
}
const char* rpgGearName(int t) {
    t = iclamp(t, 0, 5);
    return GEAR_NAME[t];
}

// ---------------------------------------------------------------------------
//  Foe roster (reuses existing config colors + sprites_rpg.h grids). Cycled by
//  depth; every RPG_BOSS_INTERVAL floors a boss takes the slot instead.
// ---------------------------------------------------------------------------
struct FoeDef { const char* name; const char* const* sprite; int rows, cols, scale; uint16_t color; };
static const FoeDef FOES[5] = {
    { "NONCE SLIME",   FOE_SLIME,  FOE_ROWS, FOE_COLS, 4, C_FOE_A },
    { "ORE GOLEM",     FOE_GOLEM,  FOE_ROWS, FOE_COLS, 4, C_STEEL },
    { "HASH WRAITH",   FOE_WRAITH, FOE_ROWS, FOE_COLS, 4, C_FOE_B },
    { "MEMPOOL LEECH", FOE_LEECH,  FOE_ROWS, FOE_COLS, 4, C_FOE_C },
    { "GAS IMP",       FOE_IMP,    FOE_ROWS, FOE_COLS, 4, C_AMBER },
};
static const FoeDef FOE_BOSS = { "DIFFICULTY DRAGON", FOE_DRAGON, BOSS_ROWS, BOSS_COLS, 5, C_BOSS };

// ===========================================================================
//  FILE-STATIC SESSION STATE  (zero-inited; the accessors return refs into it)
// ===========================================================================
static bool     s_inited = false;   // rpgInit() guard
static bool     s_seeded = false;   // first rpgUpdate() has run
static uint32_t s_frame  = 0;

static RpgStats s_stats;            // refreshed each frame
static RpgEnemy s_enemy;            // current foe view

// combat sim (abstract HP scale; only hpRatio drives the bar)
static float    s_enemyHp  = 0.0f;
static float    s_enemyMax = 1.0f;
static float    s_dmgAccum = 0.0f;  // continuous dmg banked between strike beats
static bool     s_haveFoe  = false; // a foe is currently instantiated
static int      s_depth    = 0;     // floor counter (monotonic; seeded from g_lvl)

// per-frame outputs
static uint32_t s_events = 0;
static int      s_hitDmg = 0;
static bool     s_ultReq = false;   // long-press ULTIMATE queued (spent next combat frame)

// edge-detection previous values
static uint32_t s_pvShares   = 0;
static uint32_t s_pvAccepted = 0;
static int      s_pvLvl      = 0;
static int      s_pvStage    = 0;
static double   s_pvBest     = 0.0;

// toast / banner (one at a time; a rarer event supersedes)
static RpgToast s_toast;            // kind==RPG_T_NONE => nothing to draw
static bool     s_blockActive = false;
static uint32_t s_blockAt     = 0;

// combat-log ring buffer (index 0 = newest)
static char     s_log[RPG_LOG_LINES][24];

// achievements (session latch)
static uint32_t s_achMask = 0;
static const char* const ACH_LABEL[ACH_COUNT] = {
    "FIRST LOOT!",   // ACH_FIRST_LOOT
    "10 SHARES!",    // ACH_LOOT_10
    "100 SHARES!",   // ACH_LOOT_100
    "DEEP DIVE!",    // ACH_DEEP_DIVE
    "1B TOKEN CLUB", // ACH_1B_CLUB
    "MAX FORM!",     // ACH_MAX_FORM
    "BLOCK FOUND!!", // ACH_BLOCK
};
static const char* const ACH_ICON[ACH_COUNT] = {
    "*", "+", "#", "V", "B", "M", "!",   // 1-char badges for the badge row
};

// ===========================================================================
//  Internal helpers
// ===========================================================================

// Push a line onto the combat-log ring (newest at index 0).
static void logLine(const char* str) {
    for (int i = RPG_LOG_LINES - 1; i > 0; --i)
        memcpy(s_log[i], s_log[i - 1], sizeof(s_log[0]));
    snprintf(s_log[0], sizeof(s_log[0]), "%s", str);
}

// Toast priority: a rarer notification supersedes a mundane one still on screen.
static int toastRank(uint8_t kind) {
    switch (kind) {
        case RPG_T_BLOCK:   return 5;
        case RPG_T_EVOLVE:  return 4;
        case RPG_T_ACH:     return 3;
        case RPG_T_LEVELUP: return 2;
        case RPG_T_FLOOR:   return 1;
        default:            return 0;
    }
}
static void pushToast(uint8_t kind, uint16_t ttl, const char* l1, const char* l2) {
    bool live = s_toast.kind != RPG_T_NONE &&
                (uint32_t)(s_frame - s_toast.bornFrame) < s_toast.ttl;
    if (live && toastRank(kind) < toastRank(s_toast.kind)) return;  // keep the rarer one
    s_toast.kind      = kind;
    s_toast.bornFrame = s_frame;
    s_toast.ttl       = ttl;
    snprintf(s_toast.line1, sizeof(s_toast.line1), "%s", l1 ? l1 : "");
    snprintf(s_toast.line2, sizeof(s_toast.line2), "%s", l2 ? l2 : "");
}

// Instantiate the foe for a given depth (roster cycle or boss). Sets HP to full.
static void spawnFoe(int depth) {
    bool boss = depth > 0 && (depth % RPG_BOSS_INTERVAL) == 0;
    const FoeDef& f = boss ? FOE_BOSS : FOES[depth % 5];
    s_enemy.name   = f.name;
    s_enemy.sprite = f.sprite;
    s_enemy.rows   = f.rows;
    s_enemy.cols   = f.cols;
    s_enemy.scale  = f.scale;
    s_enemy.color  = f.color;
    s_enemy.isBoss = boss;
    s_enemy.flash  = 0;

    // Size HP to the player's live DPS so a floor clears in ~RPG_TARGET_CLEAR_SEC
    // REGARDLESS of level -- foes visibly rotate + depth climbs continuously.
    // (The old powf(RPG_HP_GROWTH, depth) with depth seeded from a high level made
    //  a single foe ~1.5M HP => ~2 hours/floor, so foes never appeared to change.)
    float dps = s_stats.atk * RPG_DMG_ATK_K + s_stats.mp * RPG_DMG_MP_K;
    if (dps < 1.0f) dps = 1.0f;
    // base clear time is dps-relative (fair pace at any level); depth adds a gentle
    // HP ramp so deeper = tougher = the growth axis (rising ATK from leveling clears
    // a given depth faster). Bounded, never the old ~2-hour exponential.
    float mx = dps * RPG_TARGET_CLEAR_SEC * (1.0f + RPG_DEPTH_HP_K * (float)depth);
    if (boss) mx *= RPG_BOSS_HP_MULT;
    s_enemyMax      = mx;
    s_enemyHp       = mx;
    s_enemy.hpRatio = 1.0f;
    s_dmgAccum      = 0.0f;
    s_haveFoe       = true;
}

// Latch achievements from the live counters; *just = highest freshly-earned (or -1).
static void achUpdate(const SharedState& s, int* just) {
    if (just) *just = -1;
    bool cond[ACH_COUNT];
    cond[ACH_FIRST_LOOT] = s.shares   >= 1;
    cond[ACH_LOOT_10]    = s.shares   >= 10;
    cond[ACH_LOOT_100]   = s.shares   >= 100;
    cond[ACH_DEEP_DIVE]  = s.bestDiff >= RPG_DEEP_DIFF;
    cond[ACH_1B_CLUB]    = s.g_ltok   >= RPG_1B_TOK;
    cond[ACH_MAX_FORM]   = s.g_stage  >= 5;
    cond[ACH_BLOCK]      = s.bestDiff >= RPG_BLOCK_DIFF;
    // Fire at most ONE per frame: the highest-index newly-earned (rare > mundane).
    for (int i = ACH_COUNT - 1; i >= 0; --i) {
        uint32_t bit = 1u << i;
        if (cond[i] && !(s_achMask & bit)) {
            s_achMask |= bit;
            if (just) *just = i;
            break;
        }
    }
}

// The whole character sheet in one deterministic pass (ported verbatim from the
// old rpgCompute(); all tunables are the config RPG_* single source of truth).
static void computeStats(const SharedState& s, bool hashing, bool fresh) {
    int lvl   = s.g_lvl < 1 ? 1 : s.g_lvl;
    int stage = iclamp(s.g_stage, 0, STAGE_COUNT - 1);
    s_stats.lvl      = lvl;
    s_stats.stage    = stage;
    s_stats.title    = RPG_TITLE[stage];
    s_stats.klass    = RPG_CLASS[stage];
    s_stats.coins    = s.g_coins;
    s_stats.ltok     = s.g_ltok;
    s_stats.bestDiff = s.bestDiff;
    s_stats.maxForm  = (s.g_nxt == 0);

    s_stats.casting  = hashing;
    s_stats.overheat = fresh && s.gtemp >= GAME_SWEAT_TEMP;
    s_stats.resting  = (!hashing && !fresh);

    // HP: vitality from level+form, drained by GPU overheat.
    s_stats.hpMax = RPG_HP_BASE + lvl * RPG_HP_PER_LVL + stage * RPG_HP_PER_STG;
    float hpR = 1.0f;
    if (s_stats.overheat) {
        // linear drain: full at SWEAT_TEMP, floored at SWEAT+OVERHEAT_HP.
        hpR = 1.0f - (float)(s.gtemp - GAME_SWEAT_TEMP) / (float)RPG_OVERHEAT_HP;
        hpR = fclamp(hpR, 0.20f, 1.0f);
    }
    s_stats.hpRatio = hpR;
    s_stats.hp      = (int)(s_stats.hpMax * hpR + 0.5f);

    // MP/energy == live REAL hashrate.
    s_stats.mpMax   = 100;
    s_stats.mpRatio = fclamp(s.khs / RPG_KHS_FULL, 0.0f, 1.0f);
    s_stats.mp      = (int)(s_stats.mpMax * s_stats.mpRatio + 0.5f);

    // ATK/DPS == REAL Claude $/hr burn.
    float burn = s.burn < 0.0f ? 0.0f : s.burn;
    s_stats.atk = RPG_ATK_BASE + lvl * 2 + (int)(burn * RPG_BURN_ATK + 0.5f);

    // DEF == level + evolution armor.
    s_stats.def = RPG_DEF_BASE + lvl + stage * 6;

    // LUCK == REAL best-difficulty share (log scale; spans tiny..huge).
    float luckf = 0.0f;
    if (s.bestDiff > 1.0) luckf = (float)(log10(s.bestDiff) * 12.0);
    s_stats.luck    = iclamp((int)(luckf + 0.5f) + stage * 2, 0, 99);
    s_stats.critPct = iclamp(5 + s_stats.luck / 2, 5, 75);

    // SPD == evolution + hashrate.
    s_stats.spd = iclamp(8 + stage * 2 + (int)(s.khs * 0.4f), 0, 99);

    // XP toward next evolution (PC-authoritative g_prog).
    s_stats.xpRatio = fclamp(s.g_prog, 0.0f, 1.0f);

    // Gear tier by LEVEL, aura tier by STAGE.
    int gt = 0;
    for (int i = 5; i >= 0; --i) { if (lvl >= GEAR_LVL[i]) { gt = i; break; } }
    s_stats.gearTier = gt;
    s_stats.auraTier = stage >= 5 ? 3 : (stage >= 4 ? 2 : (stage >= 3 ? 1 : 0));

    // Prestige: lifetime tokens past the CYBER entry threshold -> ascension stars.
    uint64_t cyberThresh = STAGE_TOKEN_THRESHOLD[STAGE_COUNT - 2];
    s_stats.prestige = (s_stats.ltok > cyberThresh)
                         ? (int)((s_stats.ltok - cyberThresh) / RPG_PRESTIGE_STEP)
                         : 0;
}

// ===========================================================================
//  LIFECYCLE
// ===========================================================================
void rpgInit() {
    if (s_inited) return;
    memset(&s_stats, 0, sizeof(s_stats));
    memset(&s_enemy, 0, sizeof(s_enemy));
    memset(&s_toast, 0, sizeof(s_toast));
    for (int i = 0; i < RPG_LOG_LINES; ++i) s_log[i][0] = '\0';
    s_seeded = false; s_haveFoe = false; s_blockActive = false;
    s_depth = 0; s_enemyHp = 0.0f; s_enemyMax = 1.0f; s_dmgAccum = 0.0f;
    s_events = 0; s_hitDmg = 0; s_achMask = 0;
    s_inited = true;
}

void rpgTriggerUltimate() { s_ultReq = true; }

// ===========================================================================
//  rpgUpdate() -- advance the whole brain. Call ONCE per frame, FIRST.
// ===========================================================================
void rpgUpdate(const SharedState& s, uint32_t frame) {
    if (!s_inited) rpgInit();

    const bool hashing = minerIsHashing();
    const bool fresh   = stateIsFresh(s);
    s_frame  = frame;
    s_events = 0;
    s_hitDmg = 0;

    // 1) character sheet (deterministic)
    computeStats(s, hashing, fresh);

    // 2) first-frame seed: prime prev-values so no spurious events fire on boot,
    //    seed the depth from level, and silently latch already-earned achievements.
    if (!s_seeded) {
        s_depth      = s_stats.lvl;
        s_pvShares   = s.shares;
        s_pvAccepted = s.accepted;
        s_pvLvl      = s_stats.lvl;
        s_pvStage    = s_stats.stage;
        s_pvBest     = s.bestDiff;
        achUpdate(s, nullptr);          // latch, no boot toast burst
        s_seeded = true;
    }

    // keep the floor counter in step with level (monotonic; never regresses)
    if (s_stats.lvl > s_depth) s_depth = s_stats.lvl;

    // 3) progression edges (level-up / evolution). PC pushes also mark the base
    //    dirty; here we raise the semantic event + banner + log.
    if (s_stats.lvl > s_pvLvl) {
        s_events |= RPG_EV_LEVELUP;
        char l2[20]; snprintf(l2, sizeof(l2), "Lv %d", s_stats.lvl);
        pushToast(RPG_T_LEVELUP, RPG_BANNER_FRAMES, "LEVEL UP!", l2);
        char t[24]; snprintf(t, sizeof(t), "LEVEL UP -> %d", s_stats.lvl);
        logLine(t);
    }
    if (s_stats.stage > s_pvStage) {
        s_events |= RPG_EV_EVOLVE;
        pushToast(RPG_T_EVOLVE, RPG_BANNER_FRAMES, "EVOLVED!", s_stats.title);
        char t[24]; snprintf(t, sizeof(t), "EVOLVED %s", STAGE_STYLE[s_stats.stage].name);
        logLine(t);
    }

    // 4) legendary BLOCK crossing (astronomically rare) -> full-screen takeover.
    if (s_pvBest < RPG_BLOCK_DIFF && s.bestDiff >= RPG_BLOCK_DIFF) {
        s_events     |= RPG_EV_BLOCK;
        s_blockActive = true;
        s_blockAt     = frame;
        pushToast(RPG_T_BLOCK, RPG_LEGEND_TTL, "BLOCK FOUND!!", "EPIC LOOT MINTED");
        logLine("!! BLOCK FOUND !!");
    }
    if (s_blockActive && (uint32_t)(frame - s_blockAt) >= (uint32_t)RPG_LEGEND_TTL)
        s_blockActive = false;

    // 5) accepted share -> "+LOOT"
    if (s.accepted > s_pvAccepted) {
        s_events |= RPG_EV_ACCEPT;
        logLine("+LOOT ACCEPTED");
    }

    // 6) COMBAT SIM. Active only when hatched (stage>0) and not resting.
    bool combatOn = s_stats.stage > 0 && !s_stats.resting;
    if (combatOn) {
        if (!s_haveFoe) { spawnFoe(s_depth); s_events |= RPG_EV_SPAWN; }
        s_enemy.active = true;

        // 6z) ULTIMATE (player long-press): nuke 85% of the foe's max HP.
        if (s_ultReq) {
            float chunk = s_enemyMax * 0.85f;
            s_enemyHp    -= chunk;
            s_events     |= RPG_EV_ULTIMATE;
            s_hitDmg      = (int)(chunk + 0.5f);
            s_enemy.flash = RPG_HIT_FLASH;
            logLine("** ULTIMATE **");
            s_ultReq = false;
        }

        // 6a) real SHARE = CRIT: removes a fat chunk of maxHP (the dopamine spice).
        if (s.shares > s_pvShares) {
            float chunk = s_enemyMax * RPG_SHARE_CHUNK;
            s_enemyHp    -= chunk;
            s_events     |= RPG_EV_CRIT;
            s_hitDmg      = (int)(chunk + 0.5f);
            s_enemy.flash = RPG_HIT_FLASH;
            char t[24]; snprintf(t, sizeof(t), "CRIT -%d!", s_hitDmg);
            logLine(t);
        }

        // 6b) CONTINUOUS damage while actually hashing -- dps from ATK + hashrate,
        //     applied per frame (dps is HP/sec, scaled by the frame period).
        if (hashing) {
            float dps = s_stats.atk * RPG_DMG_ATK_K + s_stats.mp * RPG_DMG_MP_K;
            if (s_stats.overheat) dps *= RPG_OVERHEAT_MULT;
            float perFrame = dps * ((float)FRAME_MS / 1000.0f);
            s_enemyHp  -= perFrame;
            s_dmgAccum += perFrame;

            // periodic auto-attack STRIKE beat (the visible lunge + damage number)
            if ((frame % (uint32_t)RPG_ATK_PERIOD) == 0) {
                s_events |= RPG_EV_STRIKE;
                if (s_hitDmg == 0) s_hitDmg = (int)(s_dmgAccum + 0.5f);
                s_dmgAccum = 0.0f;
                if (s_enemy.flash == 0) s_enemy.flash = RPG_HIT_FLASH;
            }
        }

        // 6c) foe felled -> loot, depth++, next roster foe (HP grows with depth).
        if (s_enemyHp <= 0.0f) {
            s_depth++;
            s_events |= RPG_EV_FLOORCLEAR | RPG_EV_SPAWN;
            char t[24]; snprintf(t, sizeof(t), "FLOOR %d", s_depth);
            logLine(t);
            char l2[20]; snprintf(l2, sizeof(l2), "B%d CLEARED", s_depth - 1);
            pushToast(RPG_T_FLOOR, RPG_BANNER_FRAMES, t, l2);
            spawnFoe(s_depth);
        }

        s_enemy.hpRatio = fclamp(s_enemyHp / s_enemyMax, 0.0f, 1.0f);
    } else {
        // Egg (stage 0) or RESTING: freeze combat, hide the foe + HP bar. The foe
        // (and its HP) persists so resuming picks up mid-fight (true idle game).
        s_enemy.active = false;
        s_ultReq = false;   // drop a queued ultimate; nothing to hit while idle
    }

    // flash decay (recoil read for the page)
    if (s_enemy.flash > 0) s_enemy.flash--;

    // 7) achievements: latch + fire ONE toast on a fresh unlock.
    int just = -1;
    achUpdate(s, &just);
    if (just >= 0) {
        pushToast(RPG_T_ACH, RPG_TOAST_TTL, rpgAchName(just), "UNLOCKED");
        char t[24]; snprintf(t, sizeof(t), "%s %s", rpgAchIcon(just), rpgAchName(just));
        logLine(t);
    }

    // 8) expire the active toast
    if (s_toast.kind != RPG_T_NONE &&
        (uint32_t)(frame - s_toast.bornFrame) >= s_toast.ttl) {
        s_toast.kind = RPG_T_NONE;
    }

    // 9) roll prev-values forward
    s_pvShares   = s.shares;
    s_pvAccepted = s.accepted;
    s_pvLvl      = s_stats.lvl;
    s_pvStage    = s_stats.stage;
    s_pvBest     = s.bestDiff;
}

// ===========================================================================
//  COMPUTE-INTO-CALLER-STRUCT API  (what page_game.cpp, the VIEW, actually uses)
//
//  page_game.cpp is a self-contained view that runs its OWN event edge-detection,
//  combat FX, banners and block takeover, so it consumes only (a) the derived
//  character sheet and (b) the achievement latch -- never the brain's combat
//  accessors (rpgEnemy/rpgEvents/rpgDepth/...). These two thin adapters expose
//  exactly that over the shared file-static state via the same deterministic
//  formulas the brain uses, WITHOUT running the combat simulation (no foe/depth/
//  toast/log side effects). Both are therefore pure w.r.t. the character sheet +
//  achievement bitmask and safe to call several times per frame. No RNG, no heap.
// ===========================================================================

// Fill a caller-owned RpgStats from the shared snapshot for THIS frame, using the
// exact formulas in computeStats() (config RPG_* is the single source of truth).
void rpgCompute(const SharedState& s, bool hashing, bool fresh, RpgStats* o) {
    if (!s_inited) rpgInit();
    computeStats(s, hashing, fresh);   // refresh the file-static character sheet
    if (o) *o = s_stats;               // hand the caller a full copy for this frame
}

// Latch achievements from the live counters and return the earned bitmask; when
// justUnlocked != nullptr, write the freshly-earned index (or -1). The latch is
// MONOTONIC (bits only ever set, gated by real conditions), so re-reading it --
// page_game calls this twice per frame, once with &just then once with nullptr --
// never regresses, corrupts, or fabricates state.
uint32_t rpgAchievementsUpdate(const SharedState& s, int* justUnlocked) {
    if (!s_inited) rpgInit();
    achUpdate(s, justUnlocked);
    return s_achMask;
}

// ===========================================================================
//  ACCESSORS (cheap reads into the state rpgUpdate() just refreshed)
// ===========================================================================
const RpgStats& rpgStats()       { return s_stats; }
const RpgEnemy& rpgEnemy()       { return s_enemy; }
int             rpgDepth()       { return s_depth; }
uint32_t        rpgEvents()      { return s_events; }
int             rpgHitDmg()      { return s_hitDmg; }
const RpgToast& rpgActiveToast() { return s_toast; }
bool            rpgBlockActive() { return s_blockActive; }

const char* rpgLog(int i) {
    if (i < 0 || i >= RPG_LOG_LINES) return "";
    return s_log[i];
}

uint32_t    rpgAchMask()      { return s_achMask; }
const char* rpgAchName(int i) { return (i >= 0 && i < ACH_COUNT) ? ACH_LABEL[i] : ""; }
const char* rpgAchIcon(int i) { return (i >= 0 && i < ACH_COUNT) ? ACH_ICON[i]  : "?"; }
