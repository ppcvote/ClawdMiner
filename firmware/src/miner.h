// ============================================================================
//  miner.h  --  real Bitcoin SOLO-LOTTERY miner (stratum-v1 + SHA256d)
//
//  Grounded in NerdMiner_v2 (github.com/BitMaker-hub/NerdMiner_v2): a stratum-v1
//  client authorizes with the user's BTC address, receives mining.notify jobs,
//  assembles the 80-byte block header, runs a double-SHA256 nonce loop, compares
//  the hash against the pool/network target, submits mining.submit on hits, and
//  tracks best-difficulty-share / hashrate / accepted / rejected.
//
//  TWO TASKS (created by minerStart()):
//    stratumTask  -- CORE 0 (NET_CORE), prio STRATUM_PRIO: TCP connect
//      POOL_HOST:POOL_PORT, mining.subscribe -> extranonce1/size, mining.authorize
//      (BTC_ADDRESS.MINER_WORKER), mining.suggest_difficulty(SUGGEST_DIFFICULTY),
//      loop on blocking recv() with a KEEPALIVE/inactivity timeout. On
//      mining.notify: build coinbase (coinb1 + extranonce1 + extranonce2 + coinb2),
//      SHA256d it, fold the merkle_branch to the merkle root, assemble the 80-byte
//      header (version | prev_block_hash | merkle_root | ntime | nbits | nonce),
//      compute share (pool) + network targets, and publish the job to the miner via
//      the double buffer + generation counter. Drains the share queue and issues
//      mining.submit; updates accepted/rejected; publishes stats ~1x/sec.
//    miningTask   -- CORE 1 (MINING_CORE), prio MINING_PRIO: the sole task on core 1.
//      Copies the active job to a LOCAL on generation change, patches nonce at header
//      offset 76 (bytes 76..79), runs SHA256d, updates best difficulty, and on a hash
//      that meets poolTarget enqueues a ShareResult. Checks the job generation every
//      256 nonces ((n & JOBCHECK_MASK)==0) to abandon stale work; the inner loop takes
//      NO lock. Feeds the WDT with vTaskDelay(1) once per HASH_BATCH so IDLE1 runs.
//
//  CORRECTNESS ANCHORS (from NerdMiner mining.cpp / stratum / nerdSHA256plus):
//    * nonce is written at header byte offset 76 (last 4 bytes of the 80-byte header)
//    * SHA256d = SHA256(SHA256(header)); a midstate over the first 64 header bytes can
//      be precomputed (only the last 16 bytes change with the nonce) -- nerd_mids() /
//      nerd_sha256d(). Use HW SHA acceleration on the S3 if available.
//    * share difficulty = diff_from_target(hash); track the max as bestDiff.
//    * submit when diff >= currentPoolDifficulty; a hash also meeting the NETWORK
//      target is a solved block (the lottery win).
//    * check-for-new-job cadence = every 256 nonces; WDT reset every ~8 batches.
//    * hashrate: accumulate nonce_count/sec into KH/s.
// ============================================================================
#pragma once
#include <Arduino.h>
#include "config.h"

// ---------------------------------------------------------------------------
//  Core0 <-> Core1 handoff types (miner-internal; NOT in shared_state.h so the
//  hash loop never touches the render mutex). The double buffer + generation
//  counter + share queue live in miner.cpp.
// ---------------------------------------------------------------------------
// One assembled job. `header` is the 80-byte block header (nonce at [76..79],
// little-endian). Targets are 32-byte big-endian compare values.
struct MiningJob {
    uint8_t  header[80];     // version|prevhash|merkle_root|ntime|nbits|nonce
    uint8_t  target[32];     // network target (solved-block threshold)
    uint8_t  poolTarget[32]; // pool share target (submit threshold)
    uint32_t nonceStart;     // starting nonce for this worker's range
    uint32_t nonceCount;     // nonces to scan before wrapping/re-fetching
    uint32_t jobId;          // stratum job id (for mining.submit + stale detect)
    uint32_t ntime;          // block time used (echoed on submit)
};

// A hash that met poolTarget, handed miner -> stratum for mining.submit.
struct ShareResult {
    uint32_t jobGen;   // generation of the job it was found under (stale guard)
    uint32_t nonce;    // winning nonce
    uint32_t ntime;    // ntime used
    double   diff;     // share difficulty (for logging / bestDiff)
};

// ---------------------------------------------------------------------------
//  Public API
// ---------------------------------------------------------------------------
// Create the job double-buffer + generation counter + share queue, then spawn
// stratumTask (NET_CORE) and miningTask (MINING_CORE). Call AFTER netStart()
// reports WiFi connected. Idempotent guard recommended.
void minerStart();

// Thread-safe snapshot of live miner stats. (Also mirrored into SharedState by the
// stratum task ~1x/sec via statePublishMiner(); this direct accessor is for callers
// that want them without going through g_state.)
struct MinerSnapshot {
    bool     poolConnected;
    float    khs;
    uint32_t shares, accepted, rejected;
    double   bestDiff;
    uint64_t hashes;
    bool     jobActive;
};
void minerGetStats(MinerSnapshot* out);

// True iff the pool socket is connected AND a valid job is loaded AND hashrate>0.
// Page 1 uses this to drive Clawd's mining animation (replaces the old gpu>=20 rule).
bool minerIsHashing();

// ---------------------------------------------------------------------------
//  Task entry points (pinned in minerStart(); declared here per the architecture).
//  Do not call directly -- minerStart() creates them with the right core/prio/stack.
// ---------------------------------------------------------------------------
void miningTask(void* arg);    // CORE 1, prio MINING_PRIO -- SHA256d nonce grind
void stratumTask(void* arg);   // CORE 0, prio STRATUM_PRIO -- pool socket + job/submit
