#pragma once
// The board around the Fermentrack client: a clock, an HTTP library and a server.
#include "Brewpi.h"
#include "ESP_BP_WiFi.h"
#include "esp_http_client.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "thorlog.h"
#include "EepromManager.h"
#include "SettingsManager.h"
#include "DeviceManager.h"
#include "Display.h"
#include "PiLink.h"
#include "TempControl.h"
#include "JsonMessages.h"
#include "getGuid.h"
#include "rest_send.h"
#include <algorithm>
#include <cassert>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#undef NDEBUG

HostLog Log;
PiLink piLink;
Display display;
DeviceManager deviceManager;
SettingsManager settingsManager;
EepromManager eepromManager;
ExtendedSettings extendedSettings;
UpstreamSettings upstreamSettings;
MinTimes minTimes;
TempControl tempControl;
ControlConstants TempControl::cc;
ControlSettings TempControl::cs;
static FilteredSensor beer_sensor, fridge_sensor;
FilteredSensor* TempControl::beerSensor = &beer_sensor;
FilteredSensor* TempControl::fridgeSensor = &fridge_sensor;
uint8_t TempControl::state = IDLE;
temperature TempControl::storedBeerSetting = 0;

void getGuid(char* out) { strcpy(out, "0123456789AB"); }
void getLcdContentJson(JsonDocument& doc) { doc.to<JsonArray>().add("line"); }
void printTemperaturesJson(JsonDocument& doc, const char*, const char*, bool) { doc["State"] = 0; }

// --- Clock ------------------------------------------------------------------

static int64_t clock_us = 0;
static uint64_t blocked_ms = 0; // Time spent waiting for the server
int64_t esp_timer_get_time() { return clock_us; }
static uint64_t now_ms() { return uint64_t(clock_us / 1000); }

// --- Board actions ----------------------------------------------------------

static bool wifi_connected = true;
static int wifi_resets = 0;
static int factory_resets = 0;
bool bp_wifi_is_connected() { return wifi_connected; }
void bp_wifi_disconnect(bool) { wifi_resets++; }
bool EepromManager::initializeEeprom() { factory_resets++; TempControl::resetSettingsToDefaults(); return true; }

struct Restart {};
void esp_restart() { throw Restart(); }

// --- HTTP library, after esp_http_client in ESP-IDF 5.5 ----------------------

struct Request {
    std::string method, url, body;
    uint64_t at_ms;
};

struct Reply {
    int status = 200;
    std::string body;
    enum Framing { ContentLength, Chunked, UntilClose } framing = ContentLength;
    bool answered = true;                // false: the request times out
    size_t delivered = std::string::npos; // The connection drops after this many bytes
};

static std::vector<Request> requests;
static std::function<Reply(const Request&)> respond;

struct esp_http_client {
    esp_http_client_config_t config;
    std::string url, body;
    int status = 0;
    int64_t content_length = -1;
    bool complete = false;
};

namespace FakeHeap {
size_t largest = SIZE_MAX; // Bigger blocks than this cannot be had
size_t biggest_request = 0;
void* resize(void* block, size_t size) {
    biggest_request = std::max(biggest_request, size);
    return size > largest ? nullptr : std::realloc(block, size);
}
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config) {
    auto* client = new esp_http_client{*config, config->url, "", 0, -1, false};
    return client;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t, const char*, const char*) { return ESP_OK; }
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char* data, int len) {
    client->body.assign(data, len);
    return ESP_OK;
}
int esp_http_client_get_status_code(esp_http_client_handle_t client) { return client->status; }
int64_t esp_http_client_get_content_length(esp_http_client_handle_t client) { return client->content_length; }
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client) { return client->complete; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) { delete client; return ESP_OK; }

esp_err_t esp_http_client_perform(esp_http_client_handle_t client) {
    static const char* const methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE"};
    requests.push_back({methods[client->config.method], client->url, client->body, now_ms()});
    const Reply reply = respond(requests.back());
    const int64_t took_ms = reply.answered ? 50 : client->config.timeout_ms;
    clock_us += took_ms * 1000;
    blocked_ms += took_ms;
    if (!reply.answered) return ESP_ERR_HTTP_CONNECT;

    auto dispatch = [&](esp_http_client_event_id_t id, const char* data, size_t length) {
        esp_http_client_event_t event = {id, client, const_cast<char*>(data), int(length), client->config.user_data, nullptr, nullptr};
        client->config.event_handler(&event);
    };
    auto header = [&](const char* key, const char* value) {
        esp_http_client_event_t event = {HTTP_EVENT_ON_HEADER, client, nullptr, 0, client->config.user_data,
                                         const_cast<char*>(key), const_cast<char*>(value)};
        client->config.event_handler(&event);
    };
    dispatch(HTTP_EVENT_HEADERS_SENT, nullptr, 0);
    client->status = reply.status;
    header("Content-Type", "application/json");
    if (reply.framing == Reply::Chunked) header("transfer-encoding", "chunked");
    client->content_length = reply.framing == Reply::ContentLength ? int64_t(reply.body.size()) : -1;
    const size_t end = std::min(reply.body.size(), reply.delivered);
    for (size_t at = 0; at < end; at += 512)
        dispatch(HTTP_EVENT_ON_DATA, reply.body.data() + at, std::min(size_t(512), end - at));
    // Without a length the library waits for the last chunk, which never comes.
    client->complete = reply.framing != Reply::UntilClose && end == reply.body.size();
    if (!client->complete) return ESP_ERR_HTTP_INCOMPLETE_DATA;
    dispatch(HTTP_EVENT_ON_FINISH, nullptr, 0);
    return ESP_OK;
}

// --- Fermentrack 2, after fermentrack/brewpi/api/device_views.py -------------

static const char* const DEVICE_ID = "5c1f6b0e-6d0f-4c8e-9a51-0f3a8a1f2b77";
static const char* const API_KEY = "0d6f3f6e-2f3b-4d57-8b38-6c0c5d1f9a10";

// The control constants in the order Fermentrack sends them.
static const char* const CONSTANTS = R"({"tempSetMin":33.8,"tempSetMax":85.5,"pidMax":18.0,"Kp":7.0,"Ki":0.25,)"
    R"("Kd":-1.5,"iMaxErr":0.9,"idleRangeH":1.8,"idleRangeL":-1.8,"heatTargetH":0.54,"heatTargetL":-0.36,)"
    R"("coolTargetH":0.36,"coolTargetL":-0.54,"maxHeatTimeForEst":600,"maxCoolTimeForEst":1200,"beerFastFilt":3,)"
    R"("beerSlowFilt":4,"beerSlopeFilt":4,"fridgeFastFilt":1,"fridgeSlowFilt":4,"fridgeSlopeFilt":3,"lah":false,)"
    R"("hs":false,"tempFormat":"F"})";

struct Fermentrack {
    bool down = false;
    int patch_status = 200;
    int messages_status = 200;
    std::map<std::string, bool> flags;
    std::string mode, setpoint;           // Sent with status replies when set
    std::string cc = CONSTANTS, mt = "{}", es = "{}", devices = "[]";
    std::function<void(Reply&)> config_reply;
    std::function<void(Reply&)> register_reply;

    static bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

    Reply operator()(const Request& request) {
        Reply reply;
        if (down) { reply.answered = false; return reply; }
        if (contains(request.url, "/register/")) {
            reply.body = std::string(R"({"success":true,"message":"Device registered","msg_code":0,"deviceID":")") +
                DEVICE_ID + R"(","apiKey":")" + API_KEY + R"(","created":true})";
            if (register_reply) register_reply(reply);
        } else if (contains(request.url, "/status/")) {
            bool any = false;
            for (const auto& flag : flags) any |= flag.second;
            reply.body = std::string(R"({"success":true,"message":"Status updated","msg_code":0,"has_messages":)") +
                (any ? "true" : "false");
            if (!mode.empty()) reply.body += R"(,"updated_mode":")" + mode + "\"";
            if (!setpoint.empty()) reply.body += R"(,"updated_setpoint":")" + setpoint + "\"";
            reply.body += "}";
        } else if (contains(request.url, "/messages/") && request.method == "GET") {
            reply.status = messages_status;
            JsonDocument doc;
            doc["success"] = messages_status == 200;
            if (messages_status == 200)
                for (const char* name : {"updated_cs", "updated_cc", "updated_mt", "updated_es", "updated_devices", "default_cc",
                                         "default_cs", "reset_eeprom", "reset_connection", "restart_device", "refresh_config"})
                    doc["messages"][name] = flags[name];
            serializeJson(doc, reply.body);
        } else if (contains(request.url, "/messages/")) {
            assert(request.method == "PATCH");
            reply.status = patch_status;
            reply.body = patch_status == 200 ? R"({"success":true,"message":"Messages updated","msg_code":0})"
                                             : R"({"success":false,"message":"Error"})";
            if (patch_status == 200) {
                JsonDocument doc;
                assert(!deserializeJson(doc, request.body));
                assert(doc["deviceID"] == DEVICE_ID && doc["apiKey"] == API_KEY);
                for (JsonPair pair : doc.as<JsonObject>())
                    if (pair.value().is<bool>()) flags[pair.key().c_str()] = pair.value().as<bool>();
            }
        } else if (request.method == "GET") {
            assert(contains(request.url, "/fullconfig/"));
            reply.body = R"({"success":true,"message":"Full config retrieved","msg_code":0,"config":{"cc":)" + cc +
                R"(,"mt":)" + mt + R"(,"es":)" + es + R"(,"devices":)" + devices + "}}";
            if (config_reply) config_reply(reply);
        } else {
            assert(contains(request.url, "/fullconfig/") && request.method == "PUT");
            reply.body = R"({"success":true,"message":"Full config updated","msg_code":0})";
        }
        return reply;
    }
};

static int count(const char* method, const char* path) {
    return int(std::count_if(requests.begin(), requests.end(), [&](const Request& request) {
        return request.method == method && request.url.find(path) != std::string::npos;
    }));
}

// --- Main loop ---------------------------------------------------------------

static void pass() {
    rest_handler.process();
    clock_us += 10000;
}

static void run_for(unsigned seconds) {
    const uint64_t end = now_ms() + seconds * 1000ull;
    while (now_ms() < end) pass();
}

// Settings and flash survive this; the client's own state does not.
static void reboot() {
    rest_handler = restHandler();
    rest_handler.init();
}

static void boot(Fermentrack& server, uint64_t uptime_ms = 0) {
    clock_us = int64_t(uptime_ms) * 1000;
    requests.clear();
    respond = [&server](const Request& request) { return server(request); };
    wifi_connected = true;
    wifi_resets = factory_resets = 0;
    FakeHeap::largest = SIZE_MAX;
    FakeHeap::biggest_request = 0;
    deviceManager.updated.clear();
    extendedSettings.setDefaults();
    minTimes.settings_choice = MIN_TIMES_DEFAULT;
    minTimes.setDefaults();
    tempControl.cc.setDefaults();
    tempControl.cs.setDefaults();
    upstreamSettings.setDefaults();
    strcpy(upstreamSettings.upstreamHost, "fermentrack.test");
    strcpy(upstreamSettings.deviceID, DEVICE_ID);
    strcpy(upstreamSettings.apiKey, API_KEY);
    upstreamSettings.upstreamRegistrationError = UpstreamSettings::upstreamRegErrorT::NO_ERROR;
    reboot();
}
