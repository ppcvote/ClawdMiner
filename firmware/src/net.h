// ============================================================================
//  net.h  --  STA WiFi + mDNS("clawd") + PC-push HTTP server on :8788
//
//  The ONLY source of Claude/system/game data is the PC push (the board cannot
//  compute it). This module owns WiFi association, the mDNS hostname, and a tiny
//  HTTP server on TCP :8788 that parses the JSON push into g_state.
//
//  Ported from dashboard_push.py wifi_up() + try_receive(), with ONE deliberate
//  change for FreeRTOS: the accept loop BLOCKS in its own task (blocking accept()/
//  recv() with a timeout) instead of the MicroPython non-blocking
//  setblocking(False) poll -- under RTOS a dedicated blocking task yields cleanly
//  and keeps WiFi responsive. (Stratum/mining networking lives in miner.h.)
//
//  Push body (JSON) fields parsed into SharedState:
//    active(bool), cost, burn, tok, rem, models(str), today,
//    cpu/ram/gpu/gtemp/vram(int), g_stage, g_name(str), g_lvl, g_coins,
//    g_prog, g_ltok, g_nxt.
//  Merge semantics (like last_data.update): only provided fields overwrite; system
//  telemetry persists between ccusage refreshes. status = "live" if active else
//  "idle"; lastRxMs = millis(); pagesMarkDirty(). Reply: "HTTP/1.0 200 OK ... ok".
//  Coin minting preserved: g_coins += (int)(burn/10) + (active?1:0), but a pushed
//  g_coins takes precedence for display.
// ============================================================================
#pragma once
#include <Arduino.h>
#include "config.h"

// Bring up STA WiFi (WIFI_SSID/WIFI_PASS, blocking retry with the MicroPython
// ~10s budget), set the hostname + start mDNS(MDNS_HOST) -> clawd.local, bind the
// :8788 listener, and spawn httpPushTask on NET_CORE. Also renders the connecting
// splash via displaySplash(). Returns true once WiFi is connected (call before
// minerStart(), which needs the network up).
bool netStart();

// True if STA is currently associated. Render/loop can surface an offline hint and
// the loop re-invokes reconnect if this drops (mirrors the MicroPython wifi_up()
// retry inside the main loop).
bool netIsConnected();

// Non-blocking reconnect attempt (single pass). The render/main loop calls this when
// netIsConnected() is false, matching dashboard_push.py's inline wifi_up() retry.
void netReconnect();

// ---------------------------------------------------------------------------
//  Task entry point (pinned in netStart(); declared here per the architecture).
// ---------------------------------------------------------------------------
// CORE 0 (NET_CORE), prio HTTP_PRIO: blocking accept() on :8788, read the HTTP
// request, parse the JSON body (ArduinoJson) after the "\r\n\r\n" split, merge into
// g_state under stateLock(), set status/lastRxMs, pagesMarkDirty(), reply 200, close.
void httpPushTask(void* arg);
