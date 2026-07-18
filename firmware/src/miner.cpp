// ============================================================================
//  miner.cpp  --  real Bitcoin SOLO-LOTTERY miner (stratum-v1 + SHA256d)
//
//  Grounded in NerdMiner_v2 (github.com/BitMaker-hub/NerdMiner_v2):
//    * stratum.cpp     -> mining.subscribe / authorize / notify / submit /
//                         set_difficulty / suggest_difficulty wire formats
//    * utils.cpp       -> calculateMiningData() coinbase+merkle+header assembly,
//                         target-from-nbits, le256todouble()/diff_from_target()
//    * mining.cpp      -> nonce@offset76, job-check every 256 nonces, share =
//                         diff_from_target(hash) > poolDifficulty, WDT feeding
//    * nerdSHA256plus  -> SHA256d with a midstate precomputed over the first 64
//                         header bytes; only the last 16 bytes (incl. nonce) vary
//
//  The heavy SHA256 core here is a compact, self-contained software implementation
//  (init/update/final for the cold coinbase/merkle path, plus a midstate-optimised
//  double-hash for the hot nonce loop) so there are NO extra lib_deps. The output
//  byte order is made identical to nerdSHA256plus (each final state word written
//  little-endian) so the ported le256todouble()/diff_from_target() match bit-for-
//  bit. (HW SHA on the S3 would raise KH/s further; software keeps it provably
//  correct, which the task prioritises.)
//
//  ARCHITECTURE (per config.h task map + miner.h contract):
//    stratumTask  CORE 0 (NET_CORE),  prio STRATUM_PRIO -- pool socket, job build,
//                 share submit, stats publish (~1x/sec via statePublishMiner()).
//    miningTask   CORE 1 (MINING_CORE), prio MINING_PRIO -- sole task on core 1,
//                 SHA256d nonce grind. Never takes the render mutex.
//
//  HANDOFF (miner-internal, NOT in the render mutex):
//    job    : double-buffer MiningJob[2] + volatile generation counter. Publisher
//             writes the INACTIVE buffer then bumps the counter after a barrier
//             (tearing-safe seqlock read on the miner side).
//    shares : FreeRTOS queue miner -> stratum (drop if full, never block the hash
//             loop). stratum drains it into mining.submit.
//    stats  : file-scope, published into SharedState ~1x/sec.
// ============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <esp_system.h>   // esp_random()
#include <math.h>         // fmod, floor

#include "config.h"
#include "miner.h"
#include "shared_state.h"

// ============================================================================
//  SHA-256 core (software, portable)
// ============================================================================
static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
static const uint32_t SHA256_H0[8] = {
    0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
};

static inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }
#define SHA_CH(x,y,z)  (((x) & (y)) ^ (~(x) & (z)))
#define SHA_MAJ(x,y,z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define SHA_EP0(x)  (rotr32(x, 2) ^ rotr32(x,13) ^ rotr32(x,22))
#define SHA_EP1(x)  (rotr32(x, 6) ^ rotr32(x,11) ^ rotr32(x,25))
#define SHA_SIG0(x) (rotr32(x, 7) ^ rotr32(x,18) ^ ((x) >> 3))
#define SHA_SIG1(x) (rotr32(x,17) ^ rotr32(x,19) ^ ((x) >> 10))

// One SHA-256 compression over a 64-byte block; `data` read big-endian.
static void sha256_transform(uint32_t state[8], const uint8_t data[64]) {
    uint32_t m[64], a, b, c, d, e, f, g, h, t1, t2;
    for (int i = 0; i < 16; i++)
        m[i] = ((uint32_t)data[i*4] << 24) | ((uint32_t)data[i*4+1] << 16) |
               ((uint32_t)data[i*4+2] << 8) | (uint32_t)data[i*4+3];
    for (int i = 16; i < 64; i++)
        m[i] = SHA_SIG1(m[i-2]) + m[i-7] + SHA_SIG0(m[i-15]) + m[i-16];
    a = state[0]; b = state[1]; c = state[2]; d = state[3];
    e = state[4]; f = state[5]; g = state[6]; h = state[7];
    for (int i = 0; i < 64; i++) {
        t1 = h + SHA_EP1(e) + SHA_CH(e,f,g) + K256[i] + m[i];
        t2 = SHA_EP0(a) + SHA_MAJ(a,b,c);
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

// General-purpose SHA-256 over an arbitrary-length message (cold path only).
static void sha256_full(const uint8_t* data, size_t len, uint8_t out[32]) {
    uint32_t st[8];
    memcpy(st, SHA256_H0, sizeof(st));
    size_t full = len / 64;
    for (size_t i = 0; i < full; i++) sha256_transform(st, data + i * 64);

    uint8_t tail[128];
    size_t rem = len - full * 64;                 // 0..63
    memcpy(tail, data + full * 64, rem);
    tail[rem] = 0x80;
    size_t padlen = (rem < 56) ? 64 : 128;
    memset(tail + rem + 1, 0, padlen - rem - 1);
    uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++)
        tail[padlen - 1 - i] = (uint8_t)(bits >> (8 * i));
    sha256_transform(st, tail);
    if (padlen == 128) sha256_transform(st, tail + 64);

    for (int k = 0; k < 8; k++) {                 // big-endian digest
        out[k*4]   = (uint8_t)(st[k] >> 24);
        out[k*4+1] = (uint8_t)(st[k] >> 16);
        out[k*4+2] = (uint8_t)(st[k] >> 8);
        out[k*4+3] = (uint8_t)(st[k]);
    }
}
// SHA256d = SHA256(SHA256(msg)).
static void sha256d_full(const uint8_t* data, size_t len, uint8_t out[32]) {
    uint8_t inter[32];
    sha256_full(data, len, inter);
    sha256_full(inter, 32, out);
}

// Midstate over the FIRST 64 header bytes (constant while only the nonce changes).
static void sha256_midstate(const uint8_t header[64], uint32_t mid[8]) {
    memcpy(mid, SHA256_H0, sizeof(uint32_t) * 8);
    sha256_transform(mid, header);
}

// Hot double-hash: midstate over header[0..63] + the 16-byte tail (header[64..79]
// with the nonce patched at tail[12..15], little-endian). Output words are written
// little-endian to match nerdSHA256plus / le256todouble().  ~2 transforms/nonce.
static inline void sha256d_nonce(const uint32_t mid[8], const uint8_t tail16[16],
                                 uint32_t nonce, uint8_t out[32]) {
    // --- second block of SHA #1 : the 16 trailing header bytes + padding (640 bits)
    uint8_t b1[64];
    memcpy(b1, tail16, 16);
    b1[12] = (uint8_t)(nonce);        // nonce stored little-endian (NerdMiner: *(u32*)(hdr+76)=nonce)
    b1[13] = (uint8_t)(nonce >> 8);
    b1[14] = (uint8_t)(nonce >> 16);
    b1[15] = (uint8_t)(nonce >> 24);
    b1[16] = 0x80;
    memset(b1 + 17, 0, 64 - 17);
    b1[62] = 0x02; b1[63] = 0x80;      // bit length = 640 = 0x0280
    uint32_t s1[8];
    memcpy(s1, mid, sizeof(uint32_t) * 8);
    sha256_transform(s1, b1);          // s1 = SHA256(header)

    // --- SHA #2 over the 32-byte first hash + padding (256 bits)
    uint8_t b2[64];
    for (int k = 0; k < 8; k++) {      // feed s1 as a big-endian message
        b2[k*4]   = (uint8_t)(s1[k] >> 24);
        b2[k*4+1] = (uint8_t)(s1[k] >> 16);
        b2[k*4+2] = (uint8_t)(s1[k] >> 8);
        b2[k*4+3] = (uint8_t)(s1[k]);
    }
    b2[32] = 0x80;
    memset(b2 + 33, 0, 64 - 33);
    b2[62] = 0x01; b2[63] = 0x00;      // bit length = 256 = 0x0100
    uint32_t s2[8];
    memcpy(s2, SHA256_H0, sizeof(uint32_t) * 8);
    sha256_transform(s2, b2);

    for (int k = 0; k < 8; k++) {      // standard big-endian digest (matches sha256_full;
        out[k*4]   = (uint8_t)(s2[k] >> 24);   // le256todouble reads it as the LE integer = Bitcoin V,
        out[k*4+1] = (uint8_t)(s2[k] >> 16);   // so diff_from_target(hash) is the real share difficulty
        out[k*4+2] = (uint8_t)(s2[k] >> 8);    // and a good block's zero high-bytes land at out[28..31]
        out[k*4+3] = (uint8_t)(s2[k]);
    }
}

// ============================================================================
//  Difficulty helpers (ported verbatim from NerdMiner_v2 utils.cpp)
// ============================================================================
static const double truediffone =
    26959535291011309493156476344723991336010898738574164086137773096960.0;

// Interpret a little-endian 256-bit value as a double.
static double le256todouble(const void* target) {
    // memcpy (not a cast-deref): the hash/target buffers are only 1/4-byte aligned,
    // and Xtensa LX7 faults on unaligned 64-bit loads. memcpy is alignment-safe and
    // avoids the strict-aliasing UB under -O2.
    const uint8_t* t = (const uint8_t*)target;
    uint64_t v;
    double dcut64;
    memcpy(&v, t + 24, 8); dcut64  = (double)v * 6277101735386680763835789423207666416102355444464034512896.0; // 2^192
    memcpy(&v, t + 16, 8); dcut64 += (double)v * 340282366920938463463374607431768211456.0;                     // 2^128
    memcpy(&v, t +  8, 8); dcut64 += (double)v * 18446744073709551616.0;                                         // 2^64
    memcpy(&v, t +  0, 8); dcut64 += (double)v;
    return dcut64;
}
static double diff_from_target(const void* hash) {
    double dcut64 = le256todouble(hash);
    if (dcut64 == 0.0) dcut64 = 1.0;
    return truediffone / dcut64;
}

// ============================================================================
//  Small hex / byte utilities
// ============================================================================
static inline uint8_t hexNib(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return 0;
}
static size_t hexToBytes(const char* hex, uint8_t* out, size_t maxOut) {
    size_t n = 0;
    while (hex[0] && hex[1] && n < maxOut) {
        out[n++] = (uint8_t)((hexNib(hex[0]) << 4) | hexNib(hex[1]));
        hex += 2;
    }
    return n;
}
static inline void rev4(uint8_t* p) {               // reverse a 4-byte word in place
    uint8_t t = p[0]; p[0] = p[3]; p[3] = t;
    t = p[1]; p[1] = p[2]; p[2] = t;
}

// target = (nbits mantissa) << (8*(exp-3)), expanded to 32 bytes, then reversed to
// little-endian (matches calculateMiningData()'s target[] path; full reverse here so
// diff_from_target(out) yields the true network difficulty).
static void targetFromNbits(const char* nbits, uint8_t out[32]) {
    char target[65];
    memset(target, '0', 64);
    target[64] = 0;
    char expHex[3] = { nbits[0], nbits[1], 0 };
    int zeros = (int)strtol(expHex, nullptr, 16) - 3;   // trailing zero BYTES
    const char* mant = nbits + 2;                        // mantissa hex (6 chars)
    int off = (29 - zeros) * 2;                          // mantissa MSB byte = index (32-exp); exp=zeros+3
    if (off < 0) off = 0;
    int mlen = (int)strlen(mant);
    if (off + mlen > 64) mlen = 64 - off;
    if (mlen > 0) memcpy(target + off, mant, mlen);
    hexToBytes(target, out, 32);                        // 32 big-endian bytes
    for (int i = 0; i < 16; i++) {                      // full reverse -> little-endian
        uint8_t t = out[i]; out[i] = out[31 - i]; out[31 - i] = t;
    }
}

// Serialise a double into a 32-byte little-endian value (informational poolTarget).
static void doubleToLe256(double v, uint8_t out[32]) {
    memset(out, 0, 32);
    for (int i = 0; i < 32 && v >= 1.0; i++) {
        double byte = fmod(v, 256.0);
        out[i] = (uint8_t)byte;
        v = floor(v / 256.0);
    }
}

// ============================================================================
//  Miner-internal shared state (NOT the render mutex)
// ============================================================================
static MiningJob        s_jobs[2];
static volatile uint32_t s_jobGen = 0;          // bumped AFTER a new job is written
static QueueHandle_t    s_shareQueue = nullptr; // ShareResult miner -> stratum

// Per-generation submit metadata (stratum-owned; indexed like the job buffer).
struct JobMeta {
    char jobId[72];
    char extranonce2[24];
    char ntimeHex[16];
};
static JobMeta          s_jobMeta[2];

// Live stats (portMUX-guarded where a torn read would matter).
static portMUX_TYPE     s_statMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool     s_poolConnected = false;
static volatile bool     s_jobActive     = false;
static volatile uint32_t s_shares   = 0;   // shares found (hash met pool target)
static volatile uint32_t s_accepted = 0;   // mining.submit acknowledged
static volatile uint32_t s_rejected = 0;   // mining.submit rejected
static volatile float    s_khs      = 0.0f;
static uint64_t          s_hashes   = 0;    // lifetime (guarded)
static double            s_bestDiff = 0.0;  // best-difficulty share (guarded)
static volatile double   s_poolDifficulty = 1.0;   // sane floor until the pool's set_difficulty arrives (avoids spurious sub-diff submits at boot)
static volatile double   s_netDiff        = 0.0;

static char             s_user[100];        // "<BTC_ADDRESS>.<MINER_WORKER>"
static bool             s_started = false;

// ============================================================================
//  Public API
// ============================================================================
void minerGetStats(MinerSnapshot* out) {
    if (!out) return;
    portENTER_CRITICAL(&s_statMux);
    out->poolConnected = s_poolConnected;
    out->khs           = s_khs;
    out->shares        = s_shares;
    out->accepted      = s_accepted;
    out->rejected      = s_rejected;
    out->bestDiff      = s_bestDiff;
    out->hashes        = s_hashes;
    out->jobActive     = s_jobActive;
    portEXIT_CRITICAL(&s_statMux);
}

bool minerIsHashing() {
    return s_poolConnected && s_jobActive && s_khs > 0.0f;
}

void minerStart() {
    if (s_started) return;
    s_started = true;

    snprintf(s_user, sizeof(s_user), "%s.%s", BTC_ADDRESS, MINER_WORKER);
    memset(s_jobs, 0, sizeof(s_jobs));
    memset(s_jobMeta, 0, sizeof(s_jobMeta));
    s_poolDifficulty = 1.0;   // floor until pool set_difficulty; see s_poolDifficulty init note

    s_shareQueue = xQueueCreate(8, sizeof(ShareResult));

    // stratum on core 0 (WiFi/LwIP core), miner on core 1 (sole task there).
    xTaskCreatePinnedToCore(stratumTask, "stratum", STRATUM_STACK, nullptr,
                            STRATUM_PRIO, nullptr, NET_CORE);
    xTaskCreatePinnedToCore(miningTask,  "mining",  MINING_STACK,  nullptr,
                            MINING_PRIO,  nullptr, MINING_CORE);
}

// ============================================================================
//  Job publishing (stratum side): coinbase -> merkle root -> 80-byte header
//  Faithful port of NerdMiner_v2 calculateMiningData().
// ============================================================================
static bool buildJob(const char* jobId, const char* prevhash,
                     const char* coinb1, const char* coinb2, JsonArray merkleBranch,
                     const char* version, const char* nbits, const char* ntime,
                     const char* extranonce1, const char* extranonce2) {
    // --- coinbase = coinb1 + extranonce1 + extranonce2 + coinb2 (hex) -> bytes
    static char coinbaseHex[1024];
    int hlen = snprintf(coinbaseHex, sizeof(coinbaseHex), "%s%s%s%s",
                        coinb1, extranonce1, extranonce2, coinb2);
    if (hlen <= 0 || hlen >= (int)sizeof(coinbaseHex)) return false;

    static uint8_t coinbaseBin[512];
    size_t cbLen = hexToBytes(coinbaseHex, coinbaseBin, sizeof(coinbaseBin));

    // merkle_result = SHA256d(coinbase)
    uint8_t merkle[32];
    sha256d_full(coinbaseBin, cbLen, merkle);

    // fold each merkle branch: merkle = SHA256d(merkle || branch)
    for (JsonVariant v : merkleBranch) {
        const char* be = v.as<const char*>();
        if (!be) continue;
        uint8_t concat[64];
        memcpy(concat, merkle, 32);
        hexToBytes(be, concat + 32, 32);
        sha256d_full(concat, 64, merkle);
    }

    // merkle root -> hex
    char merkleHex[65];
    for (int i = 0; i < 32; i++)
        snprintf(merkleHex + i * 2, 3, "%02x", merkle[i]);
    merkleHex[64] = 0;

    // block header hex = version | prevhash | merkle_root | ntime | nbits | nonce(0)
    static char headerHex[200];
    snprintf(headerHex, sizeof(headerHex), "%s%s%s%s%s00000000",
             version, prevhash, merkleHex, ntime, nbits);

    // choose the inactive double-buffer slot
    uint32_t nextGen = s_jobGen + 1;
    int idx = nextGen & 1;
    MiningJob& job = s_jobs[idx];
    memset(job.header, 0, sizeof(job.header));
    if (hexToBytes(headerHex, job.header, 80) != 80) return false;

    // field byte-order fixups (little-endian on the wire), per calculateMiningData:
    rev4(job.header + 0);                       // version
    for (int i = 0; i < 8; i++) rev4(job.header + 4 + i * 4);  // prevhash (8 words)
    // merkle root (bytes 36..67) stays as computed (NerdMiner leaves it unreversed)
    rev4(job.header + 68);                       // ntime
    rev4(job.header + 72);                        // nbits
    // nonce (bytes 76..79) left zero; the miner patches it

    // targets
    targetFromNbits(nbits, job.target);
    doubleToLe256(truediffone / (s_poolDifficulty > 0 ? s_poolDifficulty : 1.0),
                  job.poolTarget);

    job.jobId      = nextGen;
    job.ntime      = (uint32_t)strtoul(ntime, nullptr, 16);
    job.nonceStart = 0xDA54E700UL;               // NerdMiner start offset
    job.nonceCount = 0xFFFFFFFFUL;               // full range (miner runs until job change)

    // submit metadata for this generation
    JobMeta& m = s_jobMeta[idx];
    strncpy(m.jobId, jobId, sizeof(m.jobId) - 1);         m.jobId[sizeof(m.jobId)-1] = 0;
    strncpy(m.extranonce2, extranonce2, sizeof(m.extranonce2) - 1); m.extranonce2[sizeof(m.extranonce2)-1] = 0;
    strncpy(m.ntimeHex, ntime, sizeof(m.ntimeHex) - 1);   m.ntimeHex[sizeof(m.ntimeHex)-1] = 0;

    s_netDiff = diff_from_target(job.target);

    // publish: barrier, then bump the generation so the miner sees a consistent slot
    __sync_synchronize();
    s_jobGen = nextGen;
    return true;
}

// ============================================================================
//  miningTask -- CORE 1, SHA256d nonce grind (sole task on core 1)
// ============================================================================
void miningTask(void* arg) {
    (void)arg;
    Serial.printf("[MINER] hash grind started on core %d\n", xPortGetCoreID());

    uint32_t localGen = 0xFFFFFFFF;
    uint8_t  tail16[16];
    uint32_t mid[8];
    uint32_t nonce = 0;
    uint32_t curNtime = 0;
    double   bestLocal = 0.0;

    for (;;) {
        // (Re)load the job when the generation changes (tearing-safe seqlock read).
        uint32_t g = s_jobGen;
        if (g != localGen) {
            MiningJob job;
            uint32_t g1, g2;
            do {
                g1 = s_jobGen;
                __sync_synchronize();
                memcpy(&job, &s_jobs[g1 & 1], sizeof(MiningJob));
                __sync_synchronize();
                g2 = s_jobGen;
            } while (g1 != g2);
            localGen  = g1;
            curNtime  = job.ntime;
            memcpy(tail16, job.header + 64, 16);
            sha256_midstate(job.header, mid);
            nonce = job.nonceStart;
            s_jobActive = true;
        }

        if (!s_jobActive) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }

        // grind a batch, checking for a new job every 256 nonces
        uint32_t batchHashes = 0;
        double poolDiff = s_poolDifficulty;
        double netDiff  = s_netDiff;
        for (uint32_t i = 0; i < HASH_BATCH; i++) {
            uint8_t hash[32];
            sha256d_nonce(mid, tail16, nonce, hash);
            batchHashes++;

            double d = diff_from_target(hash);
            if (d > bestLocal) {
                bestLocal = d;
                portENTER_CRITICAL(&s_statMux);
                if (bestLocal > s_bestDiff) s_bestDiff = bestLocal;
                portEXIT_CRITICAL(&s_statMux);
            }

            if (poolDiff > 0.0 && d >= poolDiff) {
                // Share (and, if d >= netDiff, a solved block -- the lottery win).
                ShareResult sr;
                sr.jobGen = localGen;
                sr.nonce  = nonce;
                sr.ntime  = curNtime;
                sr.diff   = d;
                if (s_shareQueue) xQueueSend(s_shareQueue, &sr, 0);  // drop if full
                s_shares++;
                if (netDiff > 0.0 && d >= netDiff)
                    Serial.printf("[MINER] *** BLOCK CANDIDATE *** diff=%.6f nonce=%08x\n", d, nonce);
            }

            nonce++;
            if ((nonce & JOBCHECK_MASK) == 0 && s_jobGen != localGen)
                break;  // abandon stale work promptly
        }

        // flush hash count to the shared lifetime counter
        portENTER_CRITICAL(&s_statMux);
        s_hashes += batchHashes;
        portEXIT_CRITICAL(&s_statMux);

        // Feed the WDT: yield one tick so IDLE1 runs (~1% hashrate cost).
        vTaskDelay(1);
    }
}

// ============================================================================
//  stratumTask -- CORE 0, pool socket + job dispatch + submit + stats publish
// ============================================================================
static uint32_t s_rpcId = 3;

// pending mining.submit ids awaiting a result (small ring; 0 == empty slot)
static uint32_t s_pending[16];
static void pendingAdd(uint32_t id) {
    for (int i = 0; i < 16; i++) if (s_pending[i] == 0) { s_pending[i] = id; return; }
    s_pending[0] = id;  // ring overwrite
}
static bool pendingTake(uint32_t id) {
    for (int i = 0; i < 16; i++) if (s_pending[i] == id) { s_pending[i] = 0; return true; }
    return false;
}

// Fixed extranonce2 by size (NerdMiner uses a constant extranonce2).
static void makeExtranonce2(int size, char* out, size_t outSz) {
    if      (size == 2) strncpy(out, "0001",             outSz - 1);
    else if (size == 4) strncpy(out, "00000001",         outSz - 1);
    else if (size == 8) strncpy(out, "0000000000000001", outSz - 1);
    else                strncpy(out, "00000001",         outSz - 1);
    out[outSz - 1] = 0;
}

static bool connectPool(WiFiClient& client, const char* host, int port,
                        String& extranonce1, char* extranonce2, size_t e2Sz) {
    Serial.printf("[STRATUM] connecting %s:%d\n", host, port);
    if (!client.connect(host, port)) {
        Serial.println("[STRATUM] connect failed");
        return false;
    }
    client.setTimeout(4000);
    char payload[256];

    // STEP 1 : mining.subscribe
    snprintf(payload, sizeof(payload),
             "{\"id\":1,\"method\":\"mining.subscribe\",\"params\":[\"clawd/1.0\"]}\n");
    client.print(payload);
    String line = client.readStringUntil('\n');
    {
        JsonDocument doc;
        if (deserializeJson(doc, line)) { client.stop(); return false; }
        extranonce1 = String((const char*)(doc["result"][1] | ""));
        int e2size  = doc["result"][2] | 0;
        if (extranonce1.length() == 0 || e2size <= 0) { client.stop(); return false; }
        makeExtranonce2(e2size, extranonce2, e2Sz);
        Serial.printf("[STRATUM] extranonce1=%s e2size=%d e2=%s\n",
                      extranonce1.c_str(), e2size, extranonce2);
    }

    // STEP 2 : mining.authorize (BTC_ADDRESS.worker / password)
    snprintf(payload, sizeof(payload),
             "{\"id\":2,\"method\":\"mining.authorize\",\"params\":[\"%s\",\"%s\"]}\n",
             s_user, MINER_PASSWORD);
    client.print(payload);
    client.setTimeout(300);
    client.readStringUntil('\n');   // ack ignored (NerdMiner does not verify)

    // STEP 3 : mining.suggest_difficulty
    snprintf(payload, sizeof(payload),
             "{\"id\":3,\"method\":\"mining.suggest_difficulty\",\"params\":[%.10g]}\n",
             SUGGEST_DIFFICULTY);
    client.print(payload);

    client.setTimeout(50);          // short reads in the main loop
    s_rpcId = 3;
    return true;
}

static void publishStats() {
    portENTER_CRITICAL(&s_statMux);
    bool     pc  = s_poolConnected;
    float    kh  = s_khs;
    uint32_t sh  = s_shares, ac = s_accepted, rj = s_rejected;
    double   bd  = s_bestDiff;
    uint64_t hs  = s_hashes;
    bool     ja  = s_jobActive;
    portEXIT_CRITICAL(&s_statMux);
    statePublishMiner(pc, kh, sh, ac, rj, bd, hs, ja);
}

void stratumTask(void* arg) {
    (void)arg;
    Serial.printf("[STRATUM] started on core %d, worker=%s\n", xPortGetCoreID(), s_user);

    WiFiClient client;
    String  extranonce1;
    char    extranonce2[24] = "00000001";
    bool    subscribed = false;
    bool    useAlt = false;

    uint32_t lastStatsMs = millis();
    uint64_t lastHashes  = 0;
    uint32_t lastRxMs    = millis();   // last data from pool (inactivity guard)
    uint32_t lastTxMs    = millis();   // last keepalive

    for (;;) {
        // --- WiFi gate
        if (WiFi.status() != WL_CONNECTED) {
            subscribed = false;
            s_poolConnected = false;
            s_jobActive = false;
            publishStats();
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        // --- (re)connect + subscribe/authorize
        if (!client.connected()) {
            subscribed = false;
            s_poolConnected = false;
            s_jobActive = false;
            const char* host = useAlt ? POOL_HOST_ALT : POOL_HOST;
            int         port = useAlt ? POOL_PORT_ALT : POOL_PORT;
            if (connectPool(client, host, port, extranonce1, extranonce2, sizeof(extranonce2))) {
                subscribed = true;
                s_poolConnected = true;
                uint32_t now = millis();
                lastRxMs = now; lastTxMs = now;
            } else {
                useAlt = !useAlt;                       // alternate pool next try
                publishStats();
                vTaskDelay(pdMS_TO_TICKS(3000 + (esp_random() % 4000)));
                continue;
            }
        }

        // --- read all pending stratum lines
        while (client.connected() && client.available()) {
            String line = client.readStringUntil('\n');
            if (line.length() == 0) continue;
            lastRxMs = millis();

            JsonDocument doc;
            if (deserializeJson(doc, line)) continue;

            if (doc["method"].is<const char*>()) {
                const char* method = doc["method"];
                if (strcmp(method, "mining.notify") == 0) {
                    JsonArray p = doc["params"].as<JsonArray>();
                    if (p.size() >= 8) {
                        bool ok = buildJob(p[0] | "", p[1] | "", p[2] | "", p[3] | "",
                                           p[4].as<JsonArray>(), p[5] | "", p[6] | "",
                                           p[7] | "", extranonce1.c_str(), extranonce2);
                        if (ok) Serial.printf("[STRATUM] new job gen=%u netDiff=%.3f\n",
                                              s_jobGen, s_netDiff);
                    }
                } else if (strcmp(method, "mining.set_difficulty") == 0) {
                    double nd = doc["params"][0] | s_poolDifficulty;
                    if (nd > 0) s_poolDifficulty = nd;
                    Serial.printf("[STRATUM] set_difficulty %.8f\n", s_poolDifficulty);
                }
            } else {
                // result to one of our requests (submit ack / error)
                uint32_t rid = doc["id"] | 0;
                if (rid && pendingTake(rid)) {
                    bool accepted = doc["error"].isNull();
                    portENTER_CRITICAL(&s_statMux);
                    if (accepted) s_accepted++; else s_rejected++;
                    portEXIT_CRITICAL(&s_statMux);
                    Serial.printf("[STRATUM] share %s (id=%u)\n",
                                  accepted ? "ACCEPTED" : "rejected", rid);
                }
            }
        }

        // --- drain found shares -> mining.submit
        if (s_shareQueue) {
            ShareResult sr;
            while (client.connected() && xQueueReceive(s_shareQueue, &sr, 0) == pdTRUE) {
                JobMeta& m = s_jobMeta[sr.jobGen & 1];
                char nonceHex[9];
                snprintf(nonceHex, sizeof(nonceHex), "%08x", sr.nonce);
                uint32_t sid = ++s_rpcId;
                char payload[320];
                snprintf(payload, sizeof(payload),
                         "{\"id\":%u,\"method\":\"mining.submit\","
                         "\"params\":[\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"]}\n",
                         sid, s_user, m.jobId, m.extranonce2, m.ntimeHex, nonceHex);
                client.print(payload);
                pendingAdd(sid);
                lastTxMs = millis();
                Serial.printf("[STRATUM] submit share diff=%.6f nonce=%s\n", sr.diff, nonceHex);
            }
        }

        // --- keepalive + inactivity watchdog (mirrors checkPoolInactivity)
        uint32_t now = millis();
        if (now - lastTxMs > 60000UL) {                 // ~60s: nudge the socket
            char payload[128];
            snprintf(payload, sizeof(payload),
                     "{\"id\":%u,\"method\":\"mining.suggest_difficulty\",\"params\":[%.10g]}\n",
                     ++s_rpcId, SUGGEST_DIFFICULTY);
            client.print(payload);
            lastTxMs = now;
        }
        if (now - lastRxMs > 120000UL) {                // 2 min silent: reconnect
            Serial.println("[STRATUM] pool inactive >2min, reconnecting");
            client.stop();
            subscribed = false;
            s_poolConnected = false;
            s_jobActive = false;
            continue;
        }

        // --- publish stats + hashrate ~1x/sec
        if (now - lastStatsMs >= STATS_PUBLISH_MS) {
            uint64_t h;
            portENTER_CRITICAL(&s_statMux);
            h = s_hashes;
            portEXIT_CRITICAL(&s_statMux);
            uint32_t dtMs = now - lastStatsMs;
            if (dtMs > 0) {
                double khs = ((double)(h - lastHashes) / 1000.0) / ((double)dtMs / 1000.0);
                s_khs = (float)khs;
            }
            lastHashes  = h;
            lastStatsMs = now;
            publishStats();
            static int spc = 0;
            if (++spc % 10 == 0)
                Serial.printf("[MINER] %.2f KH/s  best=%.5f  shares=%u acc=%u rej=%u  netDiff=%.3e\n",
                              s_khs, s_bestDiff, s_shares, s_accepted, s_rejected, s_netDiff);
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
