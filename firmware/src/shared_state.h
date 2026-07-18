// ============================================================================
//  shared_state.h  --  the render-facing shared state (one struct, one mutex)
//
//  ONE SharedState holds everything the render task needs: the PC-push fields
//  (Claude usage + system telemetry + game state) AND a published snapshot of the
//  miner stats. It is guarded by a SINGLE mutex (priority-inheriting). Access rule
//  = COPY-UNDER-LOCK: hold the mutex only for the microseconds it takes to memcpy,
//  never across the ~22ms SPI blit.
//
//  Writers:
//    - httpPushTask (net)  : merges each PC push into the push fields (~every 15s)
//    - stratum/miner       : statePublishMiner() writes the stats block (~1x/sec)
//  Reader:
//    - renderTask          : stateSnapshot() -> local copy -> lock-free frame build
//
//  NOTE ON MINER INTERNALS: the high-frequency job handoff (stratum -> core-1 miner)
//  and the found-share queue (miner -> stratum) do NOT live here -- they are miner-
//  internal (see miner.h) so the core-1 hash loop NEVER takes this mutex. The miner
//  only touches this struct ~1x/sec to publish its stats.
// ============================================================================
#pragma once
#include <Arduino.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

struct SharedState {
    // ---- connection / freshness -------------------------------------------
    char     status[8];   // "wait" | "live" | "idle" | "stale"  (fresh == live|stale)
    uint32_t lastRxMs;    // millis() of last valid push (drives stale detection)

    // ---- Claude usage, current 5h window ----------------------------------
    bool     active;      // window active
    float    cost;        // $ spent this window
    float    burn;        // $/hr  (gauge)
    uint32_t tok;         // tokens this window  (token bar / TOK_MAX)
    int      rem;         // minutes left in window (magenta window bar)
    char     models[16];  // e.g. "F5 O5 S5"
    float    today;       // $ spent today (header)
    bool     hasToday;    // whether 'today' was ever pushed

    // ---- system telemetry (bottom table; -1 = unknown -> "--") -------------
    int cpu, gpu, ram, vram;   // percent
    int gtemp;                 // GPU temp C (0/absent -> hidden)

    // ---- game state (PC-AUTHORITATIVE; board only renders) -----------------
    int      g_stage;     // 0..5 -> STAGE_STYLE
    char     g_name[10];  // EGG/BABY/CRAB/ARMORED/GOLDEN/CYBER
    int      g_lvl;       // level
    uint32_t g_coins;     // coin count (fallback-minted locally if push omits it)
    float    g_prog;      // 0..1 evolution progress toward next stage
    uint64_t g_ltok;      // lifetime tokens
    uint32_t g_nxt;       // next-stage token threshold (0 => MAX form)

    // ---- extra usage rollups (dashboard) ----------------------------------
    uint64_t wtok;        // tokens THIS WEEK (ccusage weekly)
    uint64_t ftok;        // tokens THIS WEEK from Fable 5 (claude-fable-5)

    // ---- published miner stats (from core-1 miner + stratum, ~1x/sec) ------
    bool     poolConnected;   // stratum socket up + authorized
    float    khs;             // hashrate, KH/s
    uint32_t shares;          // shares found (hash met pool target)
    uint32_t accepted;        // mining.submit accepted by pool
    uint32_t rejected;        // mining.submit rejected by pool
    double   bestDiff;        // best-difficulty share this session
    uint64_t hashes;          // lifetime hashes computed
    bool     jobActive;       // a valid mining job is currently loaded
};

// Single global instance + its guard.
extern SharedState       g_state;
extern SemaphoreHandle_t g_stateMux;

// ---------------------------------------------------------------------------
//  Lifecycle
// ---------------------------------------------------------------------------
// Create g_stateMux and zero g_state (status="wait", telemetry=-1). Call ONCE in
// setup() before any task that touches g_state is started.
void stateInit();

// ---------------------------------------------------------------------------
//  Lock helpers  (hold ONLY for a memcpy; NEVER across the SPI blit)
// ---------------------------------------------------------------------------
// Take the state mutex. Returns false on timeout (portMAX_DELAY never times out).
bool stateLock(TickType_t timeout = portMAX_DELAY);
// Release the state mutex.
void stateUnlock();

// ---------------------------------------------------------------------------
//  Reader helper
// ---------------------------------------------------------------------------
// Copy the whole struct under lock into *out, release, so the caller renders
// lock-free. This is the ONLY read path the render task should use.
void stateSnapshot(SharedState* out);

// ---------------------------------------------------------------------------
//  Writer helper (miner/stratum)
// ---------------------------------------------------------------------------
// Overwrite ONLY the miner-stats block under lock (~1x/sec). Push fields untouched.
void statePublishMiner(bool poolConnected, float khs,
                       uint32_t shares, uint32_t accepted, uint32_t rejected,
                       double bestDiff, uint64_t hashes, bool jobActive);

// ---------------------------------------------------------------------------
//  Inline predicates (operate on a caller-owned snapshot; no locking)
// ---------------------------------------------------------------------------
// "Fresh" = we have real data to show (live or stale). Mirrors dashboard_push.py
// `status in ("live","stale")` used for dim/sleep gating.
inline bool stateIsFresh(const SharedState& s) {
    return strcmp(s.status, "live") == 0 || strcmp(s.status, "stale") == 0;
}
inline bool stateIsStale(const SharedState& s) {
    return strcmp(s.status, "stale") == 0;
}

// NOTE (net writer): the push handler takes stateLock(), writes the push fields of
// g_state directly (merging so telemetry persists between ccusage refreshes, like
// MicroPython last_data.update(d)), sets status + lastRxMs, then stateUnlock() and
// pagesMarkDirty(). Coin minting (g_coins += burn/10 + active) is preserved there,
// but a pushed g_coins takes precedence for display.
