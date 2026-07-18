// ============================================================================
//  sprites.h  --  CLAWD miner hero sprite frames (char-grid data)
//
//  Ported verbatim from dashboard_push.py (CLAWD_IDLE / CLAWD_MINE / CLAWD_SLEEP).
//  Each frame is 15 columns x 12 rows. Passed to Canvas::drawSprite(sp, rows, x, y,
//  scale, body). Char legend (see display.h drawSprite):
//     '.' / ' ' -> skip (transparent)
//     'B' / '-'  -> eye (black 0x0000)
//     'W'        -> white highlight (C_WHITE)
//     'o' / '^'  -> claw (C_CLAW orange)
//     anything else (e.g. '#') -> body color (per-stage, from STAGE_STYLE)
//
//  Stored as `static const char* const NAME[12]` so multiple TUs including this
//  header get their own internal-linkage copy (no ODR/link conflict). Only
//  page_game.cpp includes it. Row width MUST stay 15 (hero centering math in
//  page_game.cpp assumes spw = 15 * scale).
// ============================================================================
#pragma once

// Sprite geometry (single source of truth for the hero-centering math).
static constexpr int CLAWD_ROWS = 12;
static constexpr int CLAWD_COLS = 15;

// --- IDLE: claws down, eyes open (W over B) ---
static const char* const CLAWD_IDLE[CLAWD_ROWS] = {
    "..o.........o..",
    "..o.........o..",
    "...#########...",
    "..###########..",
    ".#############.",
    "#####W###W#####",
    "#####B###B#####",
    "#############.#",
    ".#############.",
    "..###########..",
    "..#.#.#.#.#.#..",
    ".o.#.#.#.#.#.o.",
};

// --- MINE: claws raised/working, legs shifted (alternate frame of IDLE) ---
static const char* const CLAWD_MINE[CLAWD_ROWS] = {
    "o...........o..",
    ".o.........o...",
    "..o#######o....",
    "..###########..",
    ".#############.",
    "#####W###W#####",
    "#####B###B#####",
    "#############.#",
    ".#############.",
    "..###########..",
    "..#.#.#.#.#.#..",
    ".#.#.#.#.#.#.#.",
};

// --- SLEEP: no claws, closed eyes ('-'), tucked legs ---
static const char* const CLAWD_SLEEP[CLAWD_ROWS] = {
    "...............",
    "...............",
    "...#########...",
    "..###########..",
    ".#############.",
    "#####-###-#####",
    "#############.#",
    ".#############.",
    "..###########..",
    "...#.#.#.#.#...",
    "...............",
    "...............",
};
