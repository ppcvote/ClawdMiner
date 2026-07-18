// ============================================================================
//  net.cpp  --  STA WiFi + mDNS("clawd") + PC-push HTTP server on :8788.
//  Port of dashboard_push.py wifi_up() + try_receive() to FreeRTOS: a dedicated
//  blocking accept task on NET_CORE parses each JSON push and merges it into
//  g_state (telemetry-persist semantics), then pagesMarkDirty().
// ============================================================================
#include "net.h"
#include "shared_state.h"
#include "pages.h"
#include "display.h"
#include <WiFi.h>
#include <WiFiClient.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

static WiFiServer s_server(HTTP_PORT);
static bool       s_started = false;

// ---- copy a JSON string field into a fixed char[] if present ----------------
static void mergeStr(JsonDocument& doc, const char* key, char* dst, size_t cap) {
    JsonVariantConst v = doc[key];
    if (!v.isNull() && v.is<const char*>()) {
        strlcpy(dst, v.as<const char*>(), cap);
    }
}

// ---- merge one parsed push into g_state under the state mutex ---------------
static void mergePush(JsonDocument& doc) {
    if (!stateLock()) return;

    JsonVariantConst v;
    v = doc["active"]; if (!v.isNull()) g_state.active = v.as<bool>();
    v = doc["cost"];   if (!v.isNull()) g_state.cost   = v.as<float>();
    v = doc["burn"];   if (!v.isNull()) g_state.burn   = v.as<float>();
    v = doc["tok"];    if (!v.isNull()) g_state.tok    = v.as<uint32_t>();
    v = doc["rem"];    if (!v.isNull()) g_state.rem    = v.as<int>();
    mergeStr(doc, "models", g_state.models, sizeof(g_state.models));
    v = doc["today"];  if (!v.isNull()) { g_state.today = v.as<float>(); g_state.hasToday = true; }

    v = doc["cpu"];   if (!v.isNull()) g_state.cpu   = v.as<int>();
    v = doc["gpu"];   if (!v.isNull()) g_state.gpu   = v.as<int>();
    v = doc["ram"];   if (!v.isNull()) g_state.ram   = v.as<int>();
    v = doc["vram"];  if (!v.isNull()) g_state.vram  = v.as<int>();
    v = doc["gtemp"]; if (!v.isNull()) g_state.gtemp = v.as<int>();

    v = doc["g_stage"]; if (!v.isNull()) g_state.g_stage = v.as<int>();
    mergeStr(doc, "g_name", g_state.g_name, sizeof(g_state.g_name));
    v = doc["g_lvl"];  if (!v.isNull()) g_state.g_lvl  = v.as<int>();
    v = doc["g_prog"]; if (!v.isNull()) g_state.g_prog = v.as<float>();
    v = doc["g_ltok"]; if (!v.isNull()) g_state.g_ltok = v.as<uint64_t>();
    v = doc["g_nxt"];  if (!v.isNull()) g_state.g_nxt  = v.as<uint32_t>();
    v = doc["wtok"];   if (!v.isNull()) g_state.wtok   = v.as<uint64_t>();
    v = doc["ftok"];   if (!v.isNull()) g_state.ftok   = v.as<uint64_t>();

    // coins: a pushed value wins; else mint like MicroPython (burn/10 + active)
    v = doc["g_coins"];
    if (!v.isNull()) g_state.g_coins = v.as<uint32_t>();
    else             g_state.g_coins += (uint32_t)(g_state.burn / 10.0f) + (g_state.active ? 1 : 0);

    strcpy(g_state.status, g_state.active ? "live" : "idle");
    g_state.lastRxMs = millis();

    stateUnlock();
    pagesMarkDirty();
}

// ---- read one HTTP request, return the JSON body (empty on failure) ----------
static String readBody(WiFiClient& client) {
    String req;
    req.reserve(1024);
    uint32_t t0 = millis();
    int contentLen = -1;
    int headerEnd  = -1;
    while (client.connected() && (millis() - t0) < 3000) {
        while (client.available()) {
            req += (char)client.read();
            t0 = millis();
        }
        if (headerEnd < 0) {
            headerEnd = req.indexOf("\r\n\r\n");
            if (headerEnd >= 0) {
                int cl = req.indexOf("Content-Length:");
                if (cl < 0) cl = req.indexOf("content-length:");
                if (cl >= 0) contentLen = req.substring(cl + 15).toInt();
            }
        }
        if (headerEnd >= 0) {
            int have = req.length() - (headerEnd + 4);
            if (contentLen < 0 || have >= contentLen) break;
        }
        vTaskDelay(5 / portTICK_PERIOD_MS);
    }
    if (headerEnd < 0) return String();
    return req.substring(headerEnd + 4);
}

void httpPushTask(void* arg) {
    (void)arg;
    for (;;) {
        WiFiClient client = s_server.available();
        if (!client) {
            vTaskDelay(15 / portTICK_PERIOD_MS);
            continue;
        }
        String body = readBody(client);
        if (body.length()) {
            JsonDocument doc;
            DeserializationError err = deserializeJson(doc, body);
            if (!err) mergePush(doc);
        }
        client.print(F("HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n\r\nok"));
        client.flush();
        client.stop();
    }
}

bool netStart() {
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(MDNS_HOST);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 10000) {
        displaySplash("CLAUDE OPS", "connecting wifi");
        delay(300);
    }
    bool ok = (WiFi.status() == WL_CONNECTED);
    if (ok) {
        MDNS.begin(MDNS_HOST);
        MDNS.addService("http", "tcp", HTTP_PORT);
    }
    s_server.begin();
    s_server.setNoDelay(true);
    if (!s_started) {
        xTaskCreatePinnedToCore(httpPushTask, "http", HTTP_STACK, nullptr, HTTP_PRIO, nullptr, NET_CORE);
        s_started = true;
    }
    return ok;
}

bool netIsConnected() { return WiFi.status() == WL_CONNECTED; }

void netReconnect() {
    if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();
}
