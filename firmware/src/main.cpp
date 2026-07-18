// ============================================================================
//  main.cpp  --  CLAWD firmware bootstrap + render loop.
//  Core 0: WiFi/LwIP + stratum + http push + render + button (this render task).
//  Core 1: SHA256d mining grind ONLY (Arduino loopTask is vTaskDelete'd to vacate
//  it). See config.h task map + the architecture notes in the module headers.
// ============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include "config.h"
#include "display.h"
#include "pages.h"
#include "shared_state.h"
#include "net.h"
#include "miner.h"
#include "rpg.h"           // rpgTriggerUltimate() -- long-press special on the RPG page

// Promote "live" -> "stale" when no push for STALE_MS (dashboard_push.py parity).
static void promoteStaleIfNeeded() {
    bool marked = false;
    if (stateLock(0)) {
        if (strcmp(g_state.status, "live") == 0 && g_state.lastRxMs &&
            (millis() - g_state.lastRxMs) > STALE_MS) {
            strcpy(g_state.status, "stale");
            marked = true;
        }
        stateUnlock();
    }
    if (marked) pagesMarkDirty();
}

static void renderTask(void* arg) {
    (void)arg;
    pinMode(PIN_BUTTON, INPUT_PULLUP);

    uint32_t frame      = 0;
    int      page       = 0;
    bool     touched    = false;   // once user presses, stop auto-cycling
    uint32_t pageSince  = millis();
    uint32_t flashUntil = 0;
    int      btnPrev    = HIGH;
    uint32_t btnDownMs  = 0;

    SharedState snap;

    for (;;) {
        // ---- GPIO0: short tap = next page; LONG-press on the RPG page = ULTIMATE ----
        int bv = digitalRead(PIN_BUTTON);
        if (bv == LOW && btnPrev == HIGH) {
            btnDownMs = millis();                        // press start
        } else if (bv == HIGH && btnPrev == LOW) {       // release -> tap vs hold
            uint32_t held = millis() - btnDownMs;
            touched = true;
            if (held >= LONG_PRESS_MS && page == 1) {
                rpgTriggerUltimate();                    // ULTIMATE (stay on the RPG page)
                flashUntil = millis() + FLASH_MS;
            } else {
                page       = (page + 1) % NPAGES;        // short tap (or hold off RPG) = flip
                pageSince  = millis();
                flashUntil = millis() + FLASH_MS;
                pagesMarkDirty();
            }
        }
        btnPrev = bv;

        // ---- auto-cycle until first manual press ----
        if (!touched && (millis() - pageSince) > PAGE_MS) {
            page      = (page + 1) % NPAGES;
            pageSince = millis();
            pagesMarkDirty();
        }

        // ---- keep WiFi up; promote stale ----
        if (!netIsConnected()) netReconnect();
        promoteStaleIfNeeded();

        // ---- render one frame (lock-free from a snapshot) ----
        stateSnapshot(&snap);
        Canvas& work = displayWork();
        if (page == 0) renderDashboard(work, snap, frame);
        else           renderGame(work, snap, frame);

        if ((int32_t)(flashUntil - millis()) > 0) {
            drawBorderFlash(work, page ? C_CLAW : C_PURPLE);
        }
        displayBlit(work);

        frame++;
        vTaskDelay(FRAME_MS / portTICK_PERIOD_MS);
    }
}

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println();
    Serial.println("[CLAWD] boot");

    stateInit();

    if (!displayInit()) {
        Serial.println("[CLAWD] FATAL: display/PSRAM init failed");
        for (;;) delay(1000);
    }
    if (!pagesInit()) {
        Serial.println("[CLAWD] FATAL: pages canvas alloc failed (PSRAM OOM)");
        for (;;) delay(1000);
    }

    displaySplash("CLAUDE OPS", "booting");

    bool wifi = netStart();
    Serial.printf("[CLAWD] wifi %s, ip %s\n",
                  wifi ? "connected" : "OFFLINE", WiFi.localIP().toString().c_str());

#if ENABLE_MINING
    minerStart();
    Serial.println("[CLAWD] miner started (core 1)");
#else
    Serial.println("[CLAWD] mining DISABLED (bring-up build)");
#endif

    // Render/UI/button task on core 0.
    xTaskCreatePinnedToCore(renderTask, "render", RENDER_STACK, nullptr,
                            RENDER_PRIO, nullptr, NET_CORE);

    Serial.println("[CLAWD] setup done");
}

void loop() {
    // Free Core 1 (APP_CPU) for the mining grind: the Arduino loopTask lives here
    // and would otherwise compete with miningTask at the same priority.
    vTaskDelete(nullptr);
}
