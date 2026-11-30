// Drives the firmware's worker for authenticated TP-Link devices against the simulated devices in run.py, playing
// the part of the main loop: announce a discovered device, pick up plug statuses, and queue commands.
//
// usage: manager_test <control|auth_recovery|unsupported> <iot|smart> <port> <1|2> <outlets> <username> <password>

#include "TPLinkKlapManager.h"

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>

static const char *MAC = "AA:BB:CC:00:11:22";

static int fail(const char *what, const std::string &detail = "") {
    fprintf(stderr, "FAILED: %s %s\n", what, detail.c_str());
    return 1;
}

static std::map<std::string, TPLinkPlugStatus> plugs;  // The latest status of each outlet, by child ID

static void drain_statuses() {
    TPLinkPlugStatus status;
    while (tp_link_klap.next_status(status)) plugs[status.child_id] = status;
}

template <typename Condition>
static bool wait_for(Condition condition, int timeout_ms = 8000) {
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        drain_statuses();
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

static std::string device_status() {
    JsonDocument doc;
    tp_link_klap.describe_devices(doc.to<JsonArray>());
    if (doc.size() != 1) return "(" + std::to_string(doc.size()) + " devices)";
    return doc[0]["status"] | "";
}

int main(int argc, char **argv) {
    if (argc != 8) return fail("usage");

    const std::string mode = argv[1];
    const bool smart = strcmp(argv[2], "smart") == 0;
    const size_t outlets = static_cast<size_t>(atoi(argv[5]));

    KlapCredentials correct;
    KlapCredentials wrong;
    correct.set(argv[6], argv[7]);
    wrong.set(argv[6], (std::string(argv[7]) + "-wrong").c_str());

    in_addr loopback;
    inet_pton(AF_INET, "127.0.0.1", &loopback);

    TPLinkAuthDiscovery discovery = {};
    discovery.ip = loopback.s_addr;
    discovery.http_port = static_cast<uint16_t>(atoi(argv[3]));
    discovery.protocol = smart ? TPLinkProtocol::SMART : TPLinkProtocol::IOT;
    discovery.encryption = mode == "unsupported" ? TPLinkEncryption::TPAP : TPLinkEncryption::KLAP;
    discovery.login_v2 = atoi(argv[4]) == 2;
    tplink_normalize_mac("aa-bb-cc-00-11-22", discovery.mac);
    if (strcmp(discovery.mac, MAC) != 0) return fail("tplink_normalize_mac", discovery.mac);
    strlcpy(discovery.model, "TEST(US)", sizeof(discovery.model));

    tp_link_klap.init();
    if (tp_link_klap.set_relay(MAC, "", true)) return fail("command accepted before any device was discovered");
    tp_link_klap.set_credentials(mode == "auth_recovery" ? wrong : correct);
    tp_link_klap.device_discovered(discovery);

    if (mode == "unsupported") {
        if (!wait_for([] { return device_status() == "unsupported"; })) return fail("status", device_status());
        tp_link_klap.set_relay(MAC, "", true);  // Must go nowhere
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        drain_statuses();
        return plugs.empty() ? 0 : fail("an unsupported device reported plugs");
    }

    if (mode == "auth_recovery") {
        if (!wait_for([] { return device_status() == "auth_failed"; })) return fail("status", device_status());
        if (!plugs.empty()) return fail("a device we couldn't sign in to reported plugs");
        tp_link_klap.set_credentials(correct);
    }

    // Every outlet should show up, switched off, and named as the device has it
    if (!wait_for([outlets] { return plugs.size() == outlets; })) return fail("outlets found", std::to_string(plugs.size()));
    for (const auto &plug : plugs) {
        const std::string expected_alias = plug.first.empty() ? "Solo" : "Outlet " + plug.first;
        if (plug.second.on) return fail("outlet started switched on", plug.first);
        if (plug.second.alias != expected_alias) return fail("alias", plug.second.alias);
        if (strcmp(plug.second.mac, MAC) != 0) return fail("mac", plug.second.mac);
        if (strlen(plug.second.device_id) != 40) return fail("device_id", plug.second.device_id);
        if (plug.second.ip != loopback.s_addr) return fail("ip");
    }
    if (device_status() != "ok") return fail("status", device_status());
    if (mode == "auth_recovery") return 0;

    const std::string first = plugs.begin()->first;
    const std::string last = plugs.rbegin()->first;

    // Switch the last outlet on. The status that comes back is read from the device, not assumed.
    if (!tp_link_klap.set_relay(MAC, last.c_str(), true)) return fail("set_relay not queued");
    if (!wait_for([&last] { return plugs[last].on; })) return fail("outlet did not switch on", last);

    // Arm the safety countdown twice, as the firmware does every few seconds, then switch the first outlet on. Commands
    // run in order, so once that has happened we know the countdowns were dealt with.
    if (!tp_link_klap.set_countdown(MAC, last.c_str(), false, 30)) return fail("set_countdown not queued");
    if (!tp_link_klap.set_countdown(MAC, last.c_str(), false, 65)) return fail("set_countdown not queued");
    if (outlets > 1) {
        // Clearing one outlet's countdown must leave the other's alone
        if (!tp_link_klap.clear_countdown(MAC, first.c_str())) return fail("clear_countdown not queued");
        if (!tp_link_klap.set_relay(MAC, first.c_str(), true)) return fail("set_relay not queued");
        if (!wait_for([&first] { return plugs[first].on; })) return fail("outlet did not switch on", first);
    } else {
        // A single outlet: cycle it instead (so the countdown has to survive the plug being switched off)
        if (!tp_link_klap.set_relay(MAC, "", false)) return fail("set_relay not queued");
        if (!wait_for([] { return !plugs[""].on; })) return fail("outlet did not switch off");
        if (!tp_link_klap.set_relay(MAC, "", true)) return fail("set_relay not queued");
        if (!wait_for([] { return plugs[""].on; })) return fail("outlet did not switch back on");
    }

    // Commands for outlets (and devices) that don't exist must be ignored, without upsetting anything else
    tp_link_klap.set_relay(MAC, "77", true);
    tp_link_klap.set_relay("00:00:00:00:00:00", "", true);
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    drain_statuses();
    if (plugs.size() != outlets) return fail("outlets after bogus commands", std::to_string(plugs.size()));
    for (const auto &plug : plugs) {
        const bool expected_on = plug.first == first || plug.first == last;
        if (plug.second.on != expected_on) return fail("final state of outlet", plug.first);
    }
    if (device_status() != "ok") return fail("status", device_status());

    return 0;
}
