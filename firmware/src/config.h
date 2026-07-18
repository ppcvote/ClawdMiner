// ============================================================================
//  config.h  --  CLAWD firmware compile-time configuration
//  ESP32-S3-WROOM-1 N16R8 | ST7789 170x320 landscape | CH340C @ COM4
//
//  One place for: pins, byte-swapped RGB565 colors, display geometry / layout,
//  data-source scaling, timing, WiFi, stratum pool + wallet, FreeRTOS task map,
//  evolution stage styles + thresholds.
//
//  Colors are BYTE-SWAPPED here (sw()) exactly like dashboard_push.py: the panel
//  wants big-endian RGB565 on the wire, our PSRAM framebuffer is a raw little-endian
//  uint16_t buffer, so we pre-swap each constant. displayBlit() then pushes the raw
//  bytes as-is (draw16bitBeRGBBitmap / writeBytes) and they land big-endian-correct.
//  => Do NOT swap again at draw time; just use the C_* constants below.
// ============================================================================
#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
//  Secrets (WiFi creds + BTC wallet). Real values live in secrets.h, which is
//  gitignored and NEVER committed. The public repo ships secrets.h.example with
//  placeholders. When secrets.h is absent we fall back to placeholders so the
//  build still compiles (WiFi/mining just won't connect until filled in).
// ---------------------------------------------------------------------------
#if __has_include("secrets.h")
  #include "secrets.h"
#endif
#ifndef CLAWD_WIFI_SSID
  #define CLAWD_WIFI_SSID "YOUR_WIFI_SSID"
#endif
#ifndef CLAWD_WIFI_PASS
  #define CLAWD_WIFI_PASS "YOUR_WIFI_PASSWORD"
#endif
#ifndef CLAWD_BTC_ADDRESS
  #define CLAWD_BTC_ADDRESS "bc1qCLAWD_PLACEHOLDER_REPLACE_ME"
#endif

// Staged bring-up switch: 0 = display/dashboard only (no mining task started),
// 1 = full firmware with real BTC lottery mining on core 1. Override from
// platformio build_flags (-DENABLE_MINING=0) for a display-only smoke test.
#ifndef ENABLE_MINING
  #define ENABLE_MINING 1
#endif

// ---------------------------------------------------------------------------
//  Pins  (ST7789 8-bit SPI, no MISO; single usable button on GPIO0)
// ---------------------------------------------------------------------------
static constexpr int  PIN_SCLK   = 12;
static constexpr int  PIN_MOSI   = 13;
static constexpr int  PIN_CS     = 10;
static constexpr int  PIN_DC     = 11;
static constexpr int  PIN_RST    = 1;
static constexpr int  PIN_BL     = 14;   // backlight, drive HIGH (active-high)
static constexpr int  PIN_MISO   = -1;   // none (GFX_NOT_DEFINED at bring-up)
static constexpr int  PIN_BUTTON = 0;    // GPIO0, active-low + internal pull-up
static constexpr bool BL_ACTIVE_HIGH = true;
static constexpr uint32_t SPI_HZ = 40000000UL;   // 40 MHz, matches MicroPython

// ---------------------------------------------------------------------------
//  Display geometry
//  Panel visible area is 320x170 (landscape). Native panel is 170x320 portrait
//  with the visible rows sitting at row offset 35 inside a 240-row GRAM
//  (RASET window = 35..204). MADCTL 0x36=0x60, color inversion ON (cmd 0x21).
//  In Arduino_GFX this maps to Arduino_ST7789(bus, RST, rotation=1 /*or 3*/,
//  ips=true /*->INVON 0x21*/, 170,320, col_off1=35, row_off1=0, col_off2=35,
//  row_off2=0). Confirm rotation 1 vs 3 on hardware (flip if mirrored).
// ---------------------------------------------------------------------------
static constexpr int W          = 320;   // landscape width  (visible)
static constexpr int H          = 170;   // landscape height (visible)
static constexpr int YOFF       = 35;    // visible rows start here within GRAM
static constexpr int GRAM_H     = 240;   // full panel GRAM height
static constexpr int COL_OFFSET = 35;    // (240-170)/2 -> ST7789 offset slot
static constexpr int ROW_OFFSET = 0;
static constexpr int PANEL_ROTATION = 1; // Arduino_GFX rotation (try 3 if flipped)
static constexpr bool PANEL_INVERT  = true; // ips=true -> INVON 0x21

// ---------------------------------------------------------------------------
//  Byte-swapped RGB565 palette  (replicates dashboard_push.py rgb()/sw())
// ---------------------------------------------------------------------------
static constexpr uint16_t sw(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }
static constexpr uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
// swrgb() = pack + byte-swap; use these to define colors (never at draw time).
static constexpr uint16_t swrgb(uint8_t r, uint8_t g, uint8_t b) { return sw(pack565(r, g, b)); }

// 0x0000 / 0xFFFF are swap-invariant (match MicroPython leaving BLACK/WHITE unswapped).
static constexpr uint16_t C_BLACK   = 0x0000;
static constexpr uint16_t C_WHITE   = 0xFFFF;
static constexpr uint16_t C_PURPLE  = swrgb(0x8A, 0x5C, 0xFF);   // brand primary
static constexpr uint16_t C_MAGENTA = swrgb(0xCE, 0x4D, 0xFF);
static constexpr uint16_t C_BLUE    = swrgb(0x4D, 0xA3, 0xFF);
static constexpr uint16_t C_AMBER   = swrgb(0xF5, 0x9E, 0x0B);
static constexpr uint16_t C_GREEN   = swrgb(0x10, 0xB9, 0x81);
static constexpr uint16_t C_RED     = swrgb(0xFF, 0x3A, 0x3A);
static constexpr uint16_t C_BG      = swrgb(0x0A, 0x05, 0x15);   // deep purple-black
static constexpr uint16_t C_GRID    = swrgb(0x1B, 0x12, 0x33);
static constexpr uint16_t C_DIMP    = swrgb(0x2A, 0x1D, 0x50);   // dim purple (bar tracks)
static constexpr uint16_t C_GREY    = swrgb(0x6A, 0x60, 0x85);
static constexpr uint16_t C_CLAW    = swrgb(0xF2, 0x7A, 0x3D);   // orange (game/CLAW)
static constexpr uint16_t C_CRAB    = swrgb(0xE8, 0x5A, 0x2A);   // crab body (CRABC)

// ---------------------------------------------------------------------------
//  HUD layout constants (shared by pages.cpp; ported from dashboard_push.py)
// ---------------------------------------------------------------------------
static constexpr int GRID_STEP  = 22;    // draw_grid line spacing
// Burn-rate gauge (dashboard): center + radii + sweep. Source sweeps 135..405 deg
// (270deg arc, gap at bottom), 30 segments; green<0.42 amber<0.72 red.
static constexpr int   GAUGE_CX = 52, GAUGE_CY = 66, GAUGE_ORR = 34, GAUGE_IRR = 22;
static constexpr int   GAUGE_A0 = 135, GAUGE_A1 = 405, GAUGE_N = 30;
static constexpr float GAUGE_Z_GREEN = 0.42f, GAUGE_Z_AMBER = 0.72f;
// System table (dashboard bottom): aligned bar column.
static constexpr int SYSBAR_X = 52, SYSBAR_W = 196;
// System bar single-color thresholds: BLUE < WARN <= AMBER < CRIT <= RED.
static constexpr int SYS_WARN = 70, SYS_CRIT = 88;

// ---------------------------------------------------------------------------
//  Data-source scaling  (Claude push -> gauges/bars)
// ---------------------------------------------------------------------------
static constexpr float    BURN_MAX   = 250.0f;        // gauge full-scale $/hr
static constexpr uint32_t TOK_MAX    = 200000000UL;   // token bar full-scale (200M)
static constexpr int      WINDOW_MIN = 300;           // 5h window minutes (magenta bar)
static constexpr uint32_t STALE_MS   = 180000UL;      // >180s since push -> "stale"/OFFLINE
static constexpr int      GAME_SWEAT_TEMP = 75;       // gtemp>=75 -> sweat "!"

// ---------------------------------------------------------------------------
//  Timing
// ---------------------------------------------------------------------------
static constexpr uint32_t FRAME_MS   = 90;      // ~11 fps full-frame redraw
static constexpr uint32_t PAGE_MS    = 30000;   // auto-cycle pages UNTIL first button press
static constexpr uint32_t FLASH_MS   = 250;     // page-switch colored border flash
static constexpr uint32_t LONG_PRESS_MS = 600;  // GPIO0 hold >= this on the RPG page = ULTIMATE
static constexpr int      NPAGES     = 2;       // 0 = dashboard, 1 = CLAWD miner
static constexpr uint16_t HTTP_PORT  = 8788;    // PC push listener

// ---------------------------------------------------------------------------
//  Network  (STA WiFi + mDNS). Board creds carried from dashboard_push.py.
// ---------------------------------------------------------------------------
static constexpr const char* WIFI_SSID = CLAWD_WIFI_SSID;
static constexpr const char* WIFI_PASS = CLAWD_WIFI_PASS;
static constexpr const char* MDNS_HOST = "clawd";     // -> clawd.local + hostname

// ---------------------------------------------------------------------------
//  Mining  (stratum-v1 solo lottery, NerdMiner_v2-style)
//  Username = "<BTC_ADDRESS>.<MINER_WORKER>". Password conventionally "x".
//  *** REPLACE BTC_ADDRESS with the real wallet before going live. ***
// ---------------------------------------------------------------------------
static constexpr const char* POOL_HOST     = "public-pool.io";   // default public solo pool
static constexpr int         POOL_PORT     = 3333;
static constexpr const char* POOL_HOST_ALT = "solo.ckpool.org";  // alternate solo pool
static constexpr int         POOL_PORT_ALT = 3333;
static constexpr const char* BTC_ADDRESS   = CLAWD_BTC_ADDRESS;
static constexpr const char* MINER_WORKER  = "clawd";
static constexpr const char* MINER_PASSWORD = "x";
static constexpr double      SUGGEST_DIFFICULTY = 0.00015;  // mining.suggest_difficulty (NerdMiner default)

// ---------------------------------------------------------------------------
//  FreeRTOS task map  (research: dual-core split, stacks in BYTES on ESP-IDF)
//  Core 1 = SHA256d grind ONLY (loopTask vTaskDelete'd to vacate it).
//  Core 0 = WiFi/LwIP + stratum + http push + render + button.
// ---------------------------------------------------------------------------
static constexpr int MINING_CORE  = 1;
static constexpr int NET_CORE     = 0;
static constexpr int MINING_PRIO  = 1;   // sole runnable task on core 1
static constexpr int RENDER_PRIO  = 1;
static constexpr int HTTP_PRIO    = 1;
static constexpr int STRATUM_PRIO = 2;   // just above render so jobs/shares aren't frame-delayed
static constexpr int MINING_STACK  = 6144;
static constexpr int STRATUM_STACK = 8192;
static constexpr int HTTP_STACK    = 8192;
static constexpr int RENDER_STACK  = 8192;
static constexpr uint32_t HASH_BATCH       = 5000;  // nonces between WDT-feeding vTaskDelay(1)
static constexpr uint32_t JOBCHECK_MASK    = 0xFF;  // check job generation every 256 nonces
static constexpr uint32_t STATS_PUBLISH_MS = 1000;  // miner publishes stats snapshot cadence

// ---------------------------------------------------------------------------
//  Evolution stages (0..5). The PC push is AUTHORITATIVE for g_stage / g_name /
//  g_prog / g_nxt; the board only renders them. STAGE_STYLE holds the per-stage
//  sprite scale + body color (dashboard_push.py STAGE_STYLE). EGG (stage 0) is
//  special-drawn (scale 0). STAGE_TOKEN_THRESHOLD is a DISPLAY-ONLY fallback used
//  only if a push arrives with g_nxt == 0 (never overrides a pushed g_nxt).
// ---------------------------------------------------------------------------
static constexpr int STAGE_COUNT = 6;
struct StageStyle { uint8_t scale; uint16_t body; const char* name; };
static const StageStyle STAGE_STYLE[STAGE_COUNT] = {
    { 0, C_CRAB,   "EGG"     },   // 0 EGG      (special-drawn pulsing egg)
    { 3, C_CRAB,   "BABY"    },   // 1 BABY     scale 3
    { 5, C_CRAB,   "CRAB"    },   // 2 CRAB     scale 5
    { 5, C_BLUE,   "ARMORED" },   // 3 ARMORED  scale 5, steel/blue
    { 6, C_AMBER,  "GOLDEN"  },   // 4 GOLDEN   scale 6, amber
    { 6, C_PURPLE, "CYBER"   },   // 5 CYBER    scale 6, purple + magenta glow
};
static const uint64_t STAGE_TOKEN_THRESHOLD[STAGE_COUNT] = {
    50000000ULL,     // EGG      -> BABY
    250000000ULL,    // BABY     -> CRAB
    1000000000ULL,   // CRAB     -> ARMORED
    5000000000ULL,   // ARMORED  -> GOLDEN
    25000000000ULL,  // GOLDEN   -> CYBER
    0ULL,            // CYBER    -> MAX (no next)
};

// ============================================================================
//  RPG PAGE ("CLAWD: CRYPTO DUNGEON")  --  page 1 additive config.
//  ONE consolidated block: palette + per-biome dungeon themes + battle-arena
//  layout anchors + REAL-metric->stat tunables + event timers. Consumed ONLY by
//  page_game.cpp / rpg.cpp / vfx.cpp. Colors are pre-byte-swapped via swrgb() --
//  never swap again at draw time. Nothing above this block was changed.
// ============================================================================

// ---- extra palette (byte-swapped) -----------------------------------------
static constexpr uint16_t C_PANEL   = swrgb(0x12, 0x0B, 0x24);  // HUD / stat-sheet panel bg
static constexpr uint16_t C_STONE   = swrgb(0x2E, 0x24, 0x4A);  // dungeon stone (lit)
static constexpr uint16_t C_STONE_D = swrgb(0x1C, 0x14, 0x34);  // dungeon stone (shadow)
static constexpr uint16_t C_GROUND  = swrgb(0x26, 0x1A, 0x3E);  // battle-floor ledge
static constexpr uint16_t C_TORCH   = swrgb(0xFF, 0xB4, 0x46);  // torch flame / glow
static constexpr uint16_t C_EMBER   = swrgb(0xFF, 0x6E, 0x28);  // rising embers
static constexpr uint16_t C_CRIT    = swrgb(0xFF, 0xE0, 0x54);  // crit / loot pop yellow
static constexpr uint16_t C_STAR    = swrgb(0x35, 0x2A, 0x55);  // baked starfield speck
static constexpr uint16_t C_HPBAR   = swrgb(0xF0, 0x46, 0x46);  // HP fill (red)
static constexpr uint16_t C_MPBAR   = swrgb(0x36, 0x84, 0xFF);  // MP / energy fill (blue)
static constexpr uint16_t C_LEGEND  = swrgb(0xFF, 0xC8, 0x28);  // legendary BLOCK-found gold
static constexpr uint16_t C_GOLD    = swrgb(0xFF, 0xD1, 0x40);  // loot / gold biome
static constexpr uint16_t C_TEAL    = swrgb(0x2D, 0xD4, 0xBF);  // coral gem
static constexpr uint16_t C_CYAN    = swrgb(0x67, 0xE8, 0xFF);  // frost gem
static constexpr uint16_t C_FOE_A   = swrgb(0x54, 0xC9, 0x6E);  // foe tier 0 (slime green)
static constexpr uint16_t C_FOE_B   = swrgb(0x5A, 0x9B, 0xFF);  // foe tier 1 (bat blue)
static constexpr uint16_t C_FOE_C   = swrgb(0xB0, 0x6B, 0xE6);  // foe tier 2 (imp purple)
static constexpr uint16_t C_FOE_D   = swrgb(0xFF, 0x6A, 0x5A);  // foe tier 3 (goblin red)
static constexpr uint16_t C_BOSS    = swrgb(0xFF, 0x4D, 0x9E);  // boss (pink)

// ---------------------------------------------------------------------------
//  Per-stage dungeon theme (baked into the base layer). ceilc/midc/floorc are
//  the vertical-gradient stops; gemA/gemB the ore-vein sparkle; accent the biome
//  UI color; biome the depth label. Mood shifts as Clawd evolves EGG->CYBER.
// ---------------------------------------------------------------------------
struct DungeonTheme {
    uint16_t    ceilc, midc, floorc, gemA, gemB, accent;
    const char* biome;
};
static const DungeonTheme DUNGEON_THEME[STAGE_COUNT] = {
    // 0 EGG     -- TIDE POOL  (warm violet nursery)
    { swrgb(0x14,0x0C,0x24), swrgb(0x1E,0x12,0x32), swrgb(0x2A,0x1C,0x44),
      C_CLAW, C_AMBER, C_CLAW,        "TIDE POOL"  },
    // 1 BABY    -- CORAL CAVE (green-teal)
    { swrgb(0x08,0x18,0x18), swrgb(0x0C,0x22,0x22), swrgb(0x10,0x2E,0x2A),
      C_GREEN, C_TEAL, C_GREEN,       "CORAL CAVE" },
    // 2 CRAB    -- IRON MINE  (rust/amber)
    { swrgb(0x1C,0x12,0x0A), swrgb(0x28,0x18,0x0E), swrgb(0x36,0x22,0x12),
      C_AMBER, C_CLAW, C_AMBER,       "IRON MINE"  },
    // 3 ARMORED -- FROST VAULT (steel blue)
    { swrgb(0x0A,0x12,0x22), swrgb(0x0E,0x1C,0x30), swrgb(0x14,0x26,0x40),
      C_BLUE, C_CYAN, C_BLUE,         "FROST VAULT"},
    // 4 GOLDEN  -- GOLD CHASM (deep gold)
    { swrgb(0x20,0x16,0x06), swrgb(0x2E,0x20,0x0A), swrgb(0x40,0x30,0x10),
      C_AMBER, C_GOLD, C_GOLD,        "GOLD CHASM" },
    // 5 CYBER   -- NEON VOID  (black-purple neon)
    { swrgb(0x0C,0x05,0x1C), swrgb(0x14,0x0A,0x2C), swrgb(0x1E,0x10,0x40),
      C_MAGENTA, C_PURPLE, C_MAGENTA, "NEON VOID"  },
};

// ---- battle-arena layout anchors (shared by rpg.cpp + page_game.cpp) --------
// Single dense screen. Rows: top HUD 0..13 | arena 14..118 | bars+mining 119..157
// | combat-log ticker 158..169. Hero stands left, foe right; projectiles cross.
static constexpr int RPG_TOPBAR_H   = 14;    // top HUD strip height (y 0..13)
static constexpr int RPG_ARENA_TOP  = 14;    // battle arena first row
static constexpr int RPG_ARENA_BOT  = 118;   // battle arena last row
static constexpr int RPG_GROUND_Y   = 110;   // sprite feet baseline (ledge top ~111)
static constexpr int RPG_HERO_CX    = 64;    // hero sprite centre x
static constexpr int RPG_ENEMY_CX   = 256;   // foe sprite centre x
static constexpr int RPG_ENEMY_MIDY = 80;    // foe centre y (damage-number spawn)
static constexpr int RPG_HUD_Y      = 119;   // bottom HUD panel first row
static constexpr int RPG_LOG_Y      = 160;   // combat-log ticker baseline

// ---- REAL metric -> RPG stat mapping ---------------------------------------
static constexpr float  RPG_KHS_FULL   = 25.0f;   // khs that fills the MP/energy bar
static constexpr int    RPG_HP_BASE    = 40;      // displayed maxHP = base + lvl*perlvl
static constexpr int    RPG_HP_PER_LVL = 8;
static constexpr float  RPG_ATK_PER_BURN = 0.80f; // ATK contribution per $/hr burn
static constexpr int    RPG_ATK_BASE   = 12;      // ATK floor

// ---- combat cadence / event timers (frames; render ~11fps) -----------------
static constexpr int    RPG_ATK_PERIOD = 6;       // frames between auto-attack strikes
static constexpr int    RPG_HIT_FLASH  = 2;       // frames the foe flashes white on a hit
static constexpr float  RPG_FOE_FRAMES = 150.0f;  // baseline frames to fell a foe while grinding
static constexpr float  RPG_SHARE_CHUNK = 0.34f;  // foe HP a real SHARE (crit) removes
static constexpr int    RPG_COMBO_TTL  = 40;      // frames a combo survives without a new share
static constexpr int    RPG_TEXT_TTL   = 20;      // floating combat-text lifetime (frames)
static constexpr int    RPG_TOAST_TTL  = 30;      // level-up / evolve banner lifetime (frames)

// ---- event thresholds ------------------------------------------------------
static constexpr double   RPG_BLOCK_DIFF = 1.0e9;        // bestDiff crossing this => BLOCK takeover
static constexpr int      RPG_LEGEND_TTL = 66;           // frames the BLOCK-FOUND takeover holds (~6s)
static constexpr double   RPG_DEEP_DIFF  = 1.0e6;        // bestDiff -> "DEEP DIVE" toast
static constexpr uint64_t RPG_1B_TOK     = 1000000000ULL;// lifetime tokens -> "1B CLUB" toast

// ---------------------------------------------------------------------------
//  Integration symbols consumed by rpg.cpp / page_game.cpp (character-sheet +
//  gear + arena backdrop). Defined ONCE here so the whole page-1 build resolves.
//  (Gear metal + steel shadow + deep-arena backdrop colors, and the remaining
//  stat-formula tunables the rpg module reads.) All byte-swapped via swrgb().
// ---------------------------------------------------------------------------
static constexpr uint16_t C_STEEL   = swrgb(0x9A, 0xB0, 0xC8);  // iron / armored gear
static constexpr uint16_t C_STEEL_D = swrgb(0x4E, 0x5E, 0x78);  // steel shadow / brick mortar
static constexpr uint16_t C_DUNGEON = swrgb(0x0E, 0x08, 0x1E);  // deep arena backdrop band

static constexpr int      RPG_HP_PER_STG   = 30;               // HPmax jump per evolution stage
static constexpr int      RPG_OVERHEAT_HP  = 40;               // deg above SWEAT that floors the HP debuff
static constexpr int      RPG_DEF_BASE     = 5;                // DEF floor
static constexpr float    RPG_BURN_ATK     = 0.80f;            // ATK per $/hr Claude burn
static constexpr uint64_t RPG_PRESTIGE_STEP = 25000000000ULL;  // ltok past CYBER per ascension star

// ============================================================================
//  PAGE 1 RECONCILED ADDITIONS (auto-battler combat sim + VFX pools + extra
//  layout anchors). APPEND-ONLY: nothing above this line was changed. Consumed by
//  rpg.cpp (combat sim), vfx.cpp (particle engine) and page_game.cpp (renderer).
//  All names verified collision-free against the block above. Colors already all
//  exist above (C_FOE_A..D / C_BOSS / C_STEEL / C_HPBAR / C_MPBAR / C_CRIT /
//  C_LEGEND / C_TORCH / C_EMBER / C_STAR / DUNGEON_THEME) -- the foe roster reuses
//  them, so NO new color const is needed here.
// ============================================================================

// ---- enemy HP scaling + damage model (mining-as-combat) --------------------
// Enemy HP is an ABSTRACT scale (only hpRatio drives the bar) tuned so a floor-1
// foe falls in ~150 frames (~13.5s) on hashrate alone, and ~2-3x faster when a
// heavy Claude session lifts ATK. dps = ATK*DMG_ATK_K + MP*DMG_MP_K, applied per
// frame while hashing; a real SHARE crit removes RPG_SHARE_CHUNK of maxHP.
static constexpr int    RPG_BASE_HP       = 400;     // floor-1 enemy HP (pre depth growth) [legacy]
static constexpr float  RPG_HP_GROWTH     = 1.06f;   // enemyMax *= powf(GROWTH, depth)      [legacy]
// enemyMax is now sized to the player's live DPS so a floor clears in ~this many
// seconds REGARDLESS of level -- foes visibly rotate + depth climbs continuously
// (the old powf(GROWTH, depth) made high-level floors take ~2 hours).
static constexpr float  RPG_TARGET_CLEAR_SEC = 16.0f;  // base seconds to fell a floor-0 foe (dps-relative -> fair pace at any level)
static constexpr float  RPG_DEPTH_HP_K       = 0.004f; // +0.4% enemy HP per depth => deeper floors are tougher (the GROWTH axis; leveling's rising ATK clears them faster)
static constexpr int    RPG_BOSS_INTERVAL = 8;       // every Nth floor spawns a boss
static constexpr float  RPG_BOSS_HP_MULT  = 3.2f;    // boss HP multiplier
static constexpr float  RPG_DMG_ATK_K     = 0.55f;   // enemy HP/sec drained per ATK point
static constexpr float  RPG_DMG_MP_K      = 0.22f;   // enemy HP/sec drained per MP (hashrate) point
static constexpr float  RPG_OVERHEAT_MULT = 0.55f;   // dps multiplier while overheating (debuff)

// ---- combat cadence / banners (frames; render ~11fps) ----------------------
static constexpr int    RPG_BANNER_FRAMES = 20;      // LEVEL UP / EVOLVED / FLOOR banner life (~1.8s)
static constexpr int    RPG_STRIKE_LUNGE  = 5;       // hero lunge (px) toward the foe on a strike beat

// ---- page-1 extra layout anchors (enemy HP bar + sheet/ledger divider) -----
static constexpr int    RPG_EHP_Y         = 16;      // enemy HP bar top (spans y16..23)
static constexpr int    RPG_SHEET_DIV_X   = 156;     // vertical divider x: char-sheet | BTC ledger

// ---- fixed VFX pool sizes (all file-static; NO heap in the render loop) -----
static constexpr int    VFX_MAX           = 32;      // unified particle pool (spark/coin/ember)
static constexpr int    VFX_TEXT_MAX      = 8;       // floating combat-text pool (damage/CRIT/+XP)
static constexpr int    RPG_LOG_LINES     = 4;       // combat-log ring-buffer depth
