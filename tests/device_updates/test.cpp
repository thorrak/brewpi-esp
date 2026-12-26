#include "Platform.h"
#include <cassert>
#include <cstring>
#include <iostream>
#include <thread>

httpServer http_server;
DeviceManager deviceManager;
Logger Log;
static bool water_test_running = false;
bool WaterTest::controlOwned() { return water_test_running; }

// Give every field the same value, so that a mix of two definitions shows.
DeviceDefinition DeviceManager::readJsonIntoDeviceDef(const JsonDocument& doc) {
    DeviceDefinition dev;
    dev.id = dev.chamber = dev.beer = dev.pinNr = dev.calibrationAdjust = doc["i"].as<int8_t>();
    std::memset(dev.address, dev.id, sizeof(dev.address));
    std::memset(dev.tplink_mac, dev.id, sizeof(dev.tplink_mac));
    std::memset(dev.tplink_child_id, dev.id, sizeof(dev.tplink_child_id));
    return dev;
}

static bool whole(const DeviceDefinition& dev, int8_t id) {
    for (uint8_t byte : dev.address) if (byte != id) return false;
    for (char byte : dev.tplink_mac) if (byte != id) return false;
    for (char byte : dev.tplink_child_id) if (byte != id) return false;
    return dev.id == id && dev.chamber == id && dev.beer == id && dev.pinNr == id && dev.calibrationAdjust == id;
}

static bool put(int8_t id) {
    JsonDocument doc;
    doc["i"] = id;
    doc["c"] = doc["b"] = doc["f"] = 1;
    doc["h"] = 2;
    doc["a"] = "28FF000000000000";
    return processDeviceUpdateJson(doc, true);
}

static void loop_until_idle() {
    for (int pass = 0; pass < 10; ++pass) http_server.processQueuedDeviceDefinition();
    assert(!http_server.deviceDefinitionPending());
}

static void expect(std::initializer_list<int8_t> ids) {
    assert(deviceManager.applied.size() == ids.size());
    auto dev = deviceManager.applied.begin();
    for (int8_t id : ids) assert(whole(*dev++, id));
    deviceManager.applied.clear();
}

static void every_accepted_definition_is_applied() {
    assert(!http_server.deviceDefinitionPending());
    assert(put(1) && http_server.deviceDefinitionPending());
    loop_until_idle();
    expect({1});

    // Two before the loop gets to them
    assert(put(1) && put(2));
    loop_until_idle();
    expect({1, 2});

    // One while the loop is busy with another
    deviceManager.while_applying = [] {
        deviceManager.while_applying = nullptr;
        assert(http_server.deviceDefinitionPending());
        assert(put(4));
    };
    assert(put(3));
    loop_until_idle();
    expect({3, 4});
}

static void full_queue_is_reported() {
    for (int8_t id = 1; id <= 4; ++id) assert(put(id));
    assert(!put(5)); // Answered with an error, not dropped
    http_server.processQueuedDeviceDefinition();
    assert(put(6));
    loop_until_idle();
    expect({1, 2, 3, 4, 6});
}

static void water_test_holds_updates_back() {
    assert(put(1));
    water_test_running = true;
    for (int pass = 0; pass < 3; ++pass) http_server.processQueuedDeviceDefinition();
    assert(deviceManager.applied.empty() && http_server.deviceDefinitionPending());
    water_test_running = false;
    loop_until_idle();
    expect({1});
}

static void tasks_never_share_a_definition() {
    constexpr int COUNT = 20000;
    std::thread http_task([] {
        for (int sent = 0; sent < COUNT; ++sent)
            while (!put(sent % 100)) std::this_thread::yield();
    });
    while (deviceManager.applied.size() < COUNT) {
        http_server.processQueuedDeviceDefinition();
        std::this_thread::yield();
    }
    http_task.join();
    for (int at = 0; at < COUNT; ++at) assert(whole(deviceManager.applied[at], at % 100));
    assert(!http_server.deviceDefinitionPending());
}

int main() {
    every_accepted_definition_is_applied();
    full_queue_is_reported();
    water_test_holds_updates_back();
    tasks_never_share_a_definition();
    std::cout << "Device updates: queued, concurrent and refused definitions passed\n";
}
