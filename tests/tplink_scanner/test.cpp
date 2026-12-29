#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <list>
#include <string>
#include <strings.h>

#include <ArduinoJson.h>
#include "Config.h"
#include "ESP_BP_WiFi.h"
#include "EepromManager.h"
#include "EepromStructs.h"
#include "TPLinkScanner.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mbedtls/base64.h"

// unsigned long is 32 bits on the ESP32 but 64 bits here, which would hide a wrap. Every header is already
// included, so this only changes the width of the casts in the scanner itself.
#define long int
#include "TPLinkScanner.cpp"
#undef long

namespace {

constexpr uint64_t SECOND_US = 1000000ULL;
constexpr uint64_t HOUR_US = 3600 * SECOND_US;
constexpr uint64_t WRAP_US = (1ULL << 32) * 1000;  // Uptime at which 32-bit milliseconds roll over
const char PLUG_MAC[] = "AA:BB:CC:DD:EE:01";
const char SPARE_MAC[] = "AA:BB:CC:DD:EE:02";
constexpr uint32_t PLUG_IP = 1;
constexpr uint32_t SPARE_IP = 2;

uint64_t now_us = 0;
bool wifi_connected = true;

#define CHECK(condition) do { \
    if(!(condition)) { \
        std::fprintf(stderr, "%s:%d: %s (uptime %.3f h)\n", __FILE__, __LINE__, #condition, now_us / (double)HOUR_US); \
        std::exit(1); \
    } \
} while(0)

// Behaves like a real plug: answers discovery, and switches itself off if its countdown runs out
struct FakePlug {
    const char *mac;
    uint32_t ip;
    bool relay_on = true;
    uint64_t off_at_us = UINT64_MAX;

    void tick() {
        if(now_us >= off_at_us) {
            relay_on = false;
            off_at_us = UINT64_MAX;
        }
    }

    std::string sysinfo() const {
        return std::string("{\"system\":{\"get_sysinfo\":{\"type\":\"IOT.SMARTPLUGSWITCH\",\"deviceId\":\"ID\",\"alias\":\"Plug\",\"mac\":\"") +
               mac + "\",\"relay_state\":" + (relay_on ? "1" : "0") + "}}}";
    }

    void receive(const std::string &payload) {
        JsonDocument doc;
        CHECK(!deserializeJson(doc, payload));
        if(payload.find("delete_all_rules") != std::string::npos)
            off_at_us = UINT64_MAX;
        JsonVariant rule = doc["count_down"]["add_rule"];
        if(rule.is<JsonObject>()) {
            CHECK(rule["enable"] == 1 && rule["act"] == 0);
            off_at_us = now_us + rule["delay"].as<uint64_t>() * SECOND_US;
        }
    }
};

FakePlug installed;
FakePlug spare;
std::deque<std::pair<uint32_t, std::string>> replies;

struct Interval {
    unsigned count = 0;
    uint64_t last_us = 0;
    uint64_t longest_us = 0;

    void record() {
        longest_us = std::max(longest_us, now_us - last_us);
        last_us = now_us;
        count++;
    }
};
Interval discoveries;
Interval refreshes;
unsigned spare_commands = 0;

void start(uint64_t uptime_us) {
    now_us = uptime_us;
    wifi_connected = true;
    installed = {PLUG_MAC, PLUG_IP};
    spare = {SPARE_MAC, SPARE_IP};
    replies.clear();
    discoveries = Interval();
    refreshes = Interval();
    discoveries.last_us = refreshes.last_us = uptime_us;
    spare_commands = 0;
    tp_link_scanner.lTPLinkPlugs.clear();
    tp_link_scanner.last_discover_at = tp_link_scanner.last_refresh_at = uptime_us / 1000;
}

// The main loop calls the scanner about once a second
void run_until(uint64_t uptime_us) {
    while(now_us < uptime_us) {
        now_us += SECOND_US;
        installed.tick();
        tp_link_scanner.scan_and_refresh();
    }
}

void check_schedule(uint64_t elapsed_us) {
    // The loop period, plus the 50 ms pause inside each countdown command
    constexpr uint64_t SLACK_US = 2 * SECOND_US;
    CHECK(now_us - discoveries.last_us <= TPLINK_DISCOVER_EVERY * SECOND_US + SLACK_US);
    CHECK(discoveries.longest_us <= TPLINK_DISCOVER_EVERY * SECOND_US + SLACK_US);
    CHECK(discoveries.count <= elapsed_us / (TPLINK_DISCOVER_EVERY * SECOND_US));
    CHECK(now_us - refreshes.last_us <= TPLINK_SAFETY_TIMEOUT_REFRESH * SECOND_US + SLACK_US);
    // The first refresh has to wait until the plug has been discovered
    CHECK(refreshes.longest_us <= (TPLINK_DISCOVER_EVERY + TPLINK_SAFETY_TIMEOUT_REFRESH) * SECOND_US + SLACK_US);
    CHECK(refreshes.count <= elapsed_us / (TPLINK_SAFETY_TIMEOUT_REFRESH * SECOND_US));
    CHECK(refreshes.count + 2 >= elapsed_us / (TPLINK_SAFETY_TIMEOUT_REFRESH * SECOND_US + SLACK_US));
    CHECK(installed.relay_on);
    CHECK(installed.off_at_us != UINT64_MAX);
    CHECK(spare_commands == 0);
}

void crosses_wrap(uint64_t wrap_us) {
    start(wrap_us - HOUR_US);
    run_until(wrap_us + HOUR_US);
    check_schedule(2 * HOUR_US);
}

void wifi_down_at_wrap() {
    start(WRAP_US - HOUR_US);
    run_until(WRAP_US - HOUR_US / 2);
    wifi_connected = false;
    const unsigned before = discoveries.count;
    run_until(WRAP_US + HOUR_US);
    CHECK(discoveries.count == before);
    wifi_connected = true;
    run_until(now_us + 2 * SECOND_US);
    CHECK(discoveries.count == before + 1);
}

void fresh_boot() {
    start(0);
    run_until(TPLINK_DISCOVER_EVERY * SECOND_US);
    CHECK(discoveries.count == 0);
    run_until(HOUR_US);
    check_schedule(HOUR_US);
}

}  // namespace

EepromManager eepromManager;

int64_t esp_timer_get_time() { return (int64_t)now_us; }
void vTaskDelay(uint32_t ticks) { now_us += ticks * 1000ULL; }
bool bp_wifi_is_connected() { return wifi_connected; }

DeviceConfig EepromManager::fetchDevice(uint8_t slot) {
    DeviceConfig config;
    if(slot == 3) {
        config.deviceHardware = DEVICE_HARDWARE_TPLINK_SWITCH;
        std::snprintf(config.hw.tplink_mac, sizeof(config.hw.tplink_mac), "%s", PLUG_MAC);
    }
    return config;
}

TPLinkConnector::~TPLinkConnector() {}
void TPLinkConnector::init_udp() {}

void TPLinkConnector::discover() {
    discoveries.record();
    for(const FakePlug *plug : {&installed, &spare})
        replies.emplace_back(plug->ip, plug->sysinfo());
}

bool TPLinkConnector::receive_raw(std::string &packet, uint32_t *udp_ip, uint16_t *udp_port) {
    if(replies.empty())
        return false;
    *udp_ip = replies.front().first;
    *udp_port = UDP_TPLINK_PORT;
    packet = replies.front().second;
    replies.pop_front();
    return true;
}

std::string TPLinkConnector::decrypt(std::string packet) { return packet; }  // The fake plugs don't encrypt

void TPLinkConnector::send_payload(uint32_t host_ip, const std::string payload, bool) {
    if(host_ip == SPARE_IP) {
        spare_commands++;
        return;
    }
    CHECK(host_ip == PLUG_IP);
    installed.receive(payload);
    if(payload.find("add_rule") != std::string::npos)
        refreshes.record();
}

// These plugs all answer the legacy protocol, so nothing may start a KLAP session
void KlapSession::configure(uint32_t, uint16_t, bool) { CHECK(false); }
void KlapSession::reset() { CHECK(false); }
KlapSession::Result KlapSession::request(const std::string &, std::string &, const KlapCredentials &) {
    CHECK(false);
    return Result::UNREACHABLE;
}
int mbedtls_base64_encode(unsigned char *, size_t, size_t *, const unsigned char *, size_t) { CHECK(false); return -1; }
int mbedtls_base64_decode(unsigned char *, size_t, size_t *, const unsigned char *, size_t) { CHECK(false); return -1; }

int main() {
    fresh_boot();
    crosses_wrap(WRAP_US);
    crosses_wrap(2 * WRAP_US);
    wifi_down_at_wrap();
    std::puts("ok");
    return 0;
}
