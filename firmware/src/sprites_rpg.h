// ============================================================================
//  sprites_rpg.h  --  RPG char-grid sprites for PAGE 1 (CLAWD: CRYPTO DUNGEON)
//
//  TWO families, same format + legend as sprites.h (drawSprite in display.cpp):
//     '.' / ' '  -> skip (transparent)
//     'B' / '-'  -> eye / seam (C_BLACK)
//     'W'        -> white shine / gem (C_WHITE)
//     'o' / '^'  -> claw accent (C_CLAW orange)
//     anything else (e.g. '#') -> the `body` tint passed to drawSprite()
//
//  1) GEAR OVERLAYS (15 cols x 12 rows) -- drawn OVER the hero with the SAME
//     (hx,hy,hs) so they line up cell-for-cell with CLAWD_IDLE/MINE/SLEEP. One
//     grid reskins across tiers via the `body` tint (rpgGearColor()). Blank cells
//     are skipped, so only the gear paints and the hero shows through. UNCHANGED
//     from the working page -- page_game.cpp already composites these.
//
//  2) FOE ROSTER (12 cols x 10 rows) + BOSS (14 cols x 12 rows) -- the rotating
//     crypto-dungeon enemies the auto-battler cycles through. Each is a single
//     body-tinted silhouette (roster tints live in rpg.cpp, reusing existing
//     config colors: C_FOE_A slime / C_STEEL golem / C_FOE_B wraith / C_FOE_C
//     leech / C_AMBER imp / C_BOSS dragon). Drawn by page_game.cpp centered on
//     RPG_ENEMY_CX with the scale carried in RpgEnemy. FOE rows are all 12 wide,
//     BOSS rows all 14 wide (drawSprite reads each row to its NUL, so widths must
//     stay rectangular for centering math = cols*scale).
//
//  Stored as `static const char* const` so every including TU gets an internal-
//  linkage copy (no ODR/link conflict), exactly like sprites.h.
// ============================================================================
#pragma once

// ---------------------------------------------------------------------------
//  Grid geometry (single source of truth for centering math in page_game.cpp).
// ---------------------------------------------------------------------------
static constexpr int GEAR_ROWS = 12;   // gear overlays share the hero grid
static constexpr int GEAR_COLS = 15;
static constexpr int FOE_ROWS  = 10;    // normal foe grid
static constexpr int FOE_COLS  = 12;
static constexpr int BOSS_ROWS = 12;    // boss grid
static constexpr int BOSS_COLS = 14;

// ===========================================================================
//  GEAR OVERLAYS (tier-gated helms + pauldrons). Tint via drawSprite `body`.
// ===========================================================================

// --- HELM_BAND: low visor band across the brow (gear tier 2). Sits on the
//     forehead (rows 3-4), leaving the eyes (rows 5-6) visible. ---------------
static const char* const GEAR_HELM_BAND[GEAR_ROWS] = {
    "...............",
    "...............",
    "...............",
    "...#########...",   // top rim of the band
    "..#W#######W#..",   // brow band + rivet shine at the temples
    "...............",   // eyes show through below
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
};

// --- HELM_FULL: crested knight helm (gear tier 3+). Crest jewel, side horns,
//     cheek guards framing the face. ------------------------------------------
static const char* const GEAR_HELM_FULL[GEAR_ROWS] = {
    ".......W.......",   // crest jewel
    "..#.........#..",   // horn tips (over the antennae)
    "..##.......##..",
    "..###########..",   // helm dome over the head
    ".#############.",   // full brow
    ".##.#######.##.",   // cheek guards, face gap so the eyes read
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
};

// --- GEAR_PAULDRONS: heavy shoulder plates (gear tier 4+, gold/cyber sets).
//     Ride the wide shoulder rows (7-9) of the hero body. --------------------
static const char* const GEAR_PAULDRONS[GEAR_ROWS] = {
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
    "...............",
    "W#...........#W",   // plate crowns with a shine pip
    "##...........##",
    ".#...........#.",
    "...............",
    "...............",
};

// ===========================================================================
//  FOE ROSTER (12x10). Bias the eyes slightly and keep silhouettes blocky so
//  they read at scale 4 from ~1.5m. Body color supplied by rpg.cpp roster.
// ===========================================================================

// --- NONCE SLIME (C_FOE_A green): gooey blob, drippy underside ---------------
static const char* const FOE_SLIME[FOE_ROWS] = {
    "............",
    "....####....",
    "..###WW###..",   // top shine
    ".##########.",
    "############",
    "##B#####B###",   // two dark eyes
    "############",
    ".##########.",
    ".#.#..#.#.#.",   // drippy
    "...#....#...",
};

// --- ORE GOLEM (C_STEEL): blocky rock brute, stubby legs --------------------
static const char* const FOE_GOLEM[FOE_ROWS] = {
    "############",   // slab brow
    "#W########W#",   // corner shines
    "############",
    "##B######B##",   // deep-set eyes
    "############",
    "############",
    "##########.#",
    ".########.#.",
    ".##....##...",   // legs
    ".##....##...",
};

// --- HASH WRAITH (C_FOE_B blue): hooded ghost, tattered wisps ---------------
static const char* const FOE_WRAITH[FOE_ROWS] = {
    "....####....",
    "..########..",
    ".##########.",
    ".##########.",
    ".#B######B#.",   // hollow eyes
    ".##########.",
    ".##########.",
    "..########..",
    ".#.#.#.#.#..",   // tatters
    "..#..#..#...",
};

// --- MEMPOOL LEECH (C_FOE_C purple): segmented worm, tapering tail ----------
static const char* const FOE_LEECH[FOE_ROWS] = {
    "...######...",
    "..###BB###..",   // head + eyes
    "..########..",
    "...######...",
    "....####....",
    "...######...",
    "..########..",
    "...######...",
    "....####....",
    ".....##.....",
};

// --- GAS IMP (C_AMBER): little horned imp with wings ------------------------
static const char* const FOE_IMP[FOE_ROWS] = {
    ".#........#.",   // horns
    "..#......#..",
    "...######...",
    "..########..",
    "..#B####B#..",   // eyes
    "..########..",
    "...######...",
    "..##.##.##..",   // wings/body
    ".#..####..#.",
    "....#..#....",
};

// ===========================================================================
//  BOSS (14x12): DIFFICULTY DRAGON (C_BOSS pink). Every RPG_BOSS_INTERVAL floors.
// ===========================================================================
static const char* const FOE_DRAGON[BOSS_ROWS] = {
    ".##........##.",   // horns / upper wing tips
    "..##......##..",
    "...W######W...",   // crown shine
    "..##########..",
    ".############.",
    ".#B########B#.",   // glaring eyes
    ".############.",
    ".##########.#.",
    "..##########..",
    "...W######W...",   // belly shine
    "..##......##..",   // wings
    ".##........##.",   // claws / wing spread
};
