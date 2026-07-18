// ============================================================================
//  shared_state.cpp  --  the one SharedState instance + its priority-inheriting
//  mutex, and copy-under-lock accessors. See shared_state.h for the contract.
// ============================================================================
#include "shared_state.h"
#include <string.h>

SharedState       g_state;
SemaphoreHandle_t g_stateMux = nullptr;

void stateInit() {
    g_stateMux = xSemaphoreCreateMutex();   // priority-inheriting
    memset(&g_state, 0, sizeof(g_state));
    strcpy(g_state.status, "wait");
    g_state.cpu = g_state.gpu = g_state.ram = g_state.vram = -1;
    g_state.gtemp = -1;
    strcpy(g_state.g_name, "EGG");
}

bool stateLock(TickType_t timeout) {
    if (!g_stateMux) return false;
    return xSemaphoreTake(g_stateMux, timeout) == pdTRUE;
}

void stateUnlock() {
    if (g_stateMux) xSemaphoreGive(g_stateMux);
}

void stateSnapshot(SharedState* out) {
    if (stateLock()) {
        memcpy(out, &g_state, sizeof(g_state));
        stateUnlock();
    }
}

void statePublishMiner(bool poolConnected, float khs,
                       uint32_t shares, uint32_t accepted, uint32_t rejected,
                       double bestDiff, uint64_t hashes, bool jobActive) {
    if (stateLock()) {
        g_state.poolConnected = poolConnected;
        g_state.khs           = khs;
        g_state.shares        = shares;
        g_state.accepted      = accepted;
        g_state.rejected      = rejected;
        g_state.bestDiff      = bestDiff;
        g_state.hashes        = hashes;
        g_state.jobActive     = jobActive;
        stateUnlock();
    }
}
