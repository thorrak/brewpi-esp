#define SETTINGS_TEST
#include "esp_littlefs.h"
#include "EepromStructs.h"
#include "TempControl.h"
#include "PiLink.h"
#include "Display.h"
#include "getGuid.h"
#include <cassert>
#include <cerrno>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>

PiLink piLink;
Display display;
MinTimes minTimes;
// Minimum times are covered by cooling_selector_settings.
MinTimes::MinTimes() {}
void MinTimes::setDefaults() {}
void MinTimes::resetForControllerType(bool) {}
void MinTimes::storeToFilesystem() {}
void getGuid(char* out) { out[0] = '\0'; }

namespace SettingsIO {
Step fail = Step::None;
std::function<void()> observe;

static std::mutex open_files_lock;
static std::map<FILE*, std::string> open_files;

static void seen() { if (observe) observe(); }

static bool is_open(const char* path) {
    for (const auto& file : open_files) if (file.second == path) return true;
    return false;
}

FILE* open(const char* path, const char* mode) {
    if (mode[0] == 'w' && fail == Step::Open) { errno = ENOSPC; return nullptr; }
    seen();
    FILE* file = std::fopen(path, mode);
    if (file) {
        std::lock_guard<std::mutex> lock(open_files_lock);
        open_files[file] = path;
    }
    seen();
    return file;
}
void* allocate(size_t size) { return fail == Step::Allocate ? nullptr : std::malloc(size); }
size_t write(const void* data, size_t size, size_t count, FILE* file) {
    seen();
    const size_t written = std::fwrite(data, size, fail == Step::Write ? count / 2 : count, file);
    std::fflush(file);
    seen();
    return written;
}
int flush(FILE* file) { return fail == Step::Flush ? EOF : std::fflush(file); }
int sync(int descriptor) {
    if (fail == Step::Sync) { errno = EIO; return -1; }
    return ::fsync(descriptor);
}
int close(FILE* file) {
    seen();
    {
        std::lock_guard<std::mutex> lock(open_files_lock);
        open_files.erase(file);
    }
    const int result = std::fclose(file);
    seen();
    return fail == Step::Close ? EOF : result;
}
int move(const char* from, const char* to) {
    if (fail == Step::Rename) { errno = EIO; return -1; }
    seen();
    int result;
    {
        // LittleFS refuses to rename while either path is open.
        std::lock_guard<std::mutex> lock(open_files_lock);
        if (is_open(from) || is_open(to)) { errno = EBUSY; return -1; }
        result = ::rename(from, to);
    }
    seen();
    return result;
}
} // namespace SettingsIO

using SettingsIO::Step;

struct Direct : JSONSaveable {
    static bool write(const char* name, const JsonDocument& doc) { return writeJsonToFile(name, doc); }
    static JsonDocument read(const char* name) { return readJsonFromFile(name); }
};

static const std::string settings_path = std::string(".") + ControlSettings::filename;

static std::string contents(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

static bool exists(const std::string& path) { return access(path.c_str(), F_OK) == 0; }

static ControlSettings beer_settings(char mode, int beer) {
    ControlSettings settings;
    settings.mode = mode;
    settings.beerSetting = intToTemp(beer);
    return settings;
}

static std::string expected(ControlSettings settings) {
    JsonDocument doc;
    settings.toJson(doc);
    std::string text;
    serializeJson(doc, text);
    return text;
}

static void saves_and_reloads() {
    ControlSettings saved = beer_settings(Modes::beerConstant, 12);
    saved.storeToFilesystem();
    assert(contents(settings_path) == expected(saved));
    assert(!exists("./settings.tmp"));
    ControlSettings loaded;
    loaded.loadFromFilesystem();
    assert(loaded.mode == Modes::beerConstant && loaded.beerSetting == intToTemp(12));
    assert(expected(loaded) == expected(saved));
}

// A reset at any point must find either the complete old or complete new file.
static void survives_power_cut_at_every_step() {
    ControlSettings before = beer_settings(Modes::beerConstant, 12);
    ControlSettings after = beer_settings(Modes::fridgeConstant, 4);
    before.storeToFilesystem();
    const std::string old_text = expected(before), new_text = expected(after);
    unsigned steps = 0;
    SettingsIO::observe = [&] {
        ++steps;
        const std::string now = contents(settings_path);
        assert(now == old_text || now == new_text);
    };
    after.storeToFilesystem();
    SettingsIO::observe = nullptr;
    assert(steps >= 8);
    assert(contents(settings_path) == new_text);
}

static void keeps_old_file_on_failure() {
    ControlSettings before = beer_settings(Modes::beerConstant, 12);
    ControlSettings after = beer_settings(Modes::off, 20);
    for (Step step : {Step::Open, Step::Allocate, Step::Write, Step::Flush,
                      Step::Sync, Step::Close, Step::Rename}) {
        before.storeToFilesystem();
        SettingsIO::fail = step;
        after.storeToFilesystem();
        JsonDocument doc;
        after.toJson(doc);
        assert(!Direct::write(ControlSettings::filename, doc));
        SettingsIO::fail = Step::None;
        assert(contents(settings_path) == expected(before));
        assert(!exists("./settings.tmp"));
        assert(Direct::write(ControlSettings::filename, doc));
        assert(contents(settings_path) == expected(after));
    }
}

struct NoMemory : ArduinoJson::Allocator {
    void* allocate(size_t) override { return nullptr; }
    void deallocate(void*) override {}
    void* reallocate(void*, size_t) override { return nullptr; }
};

static void rejects_unusable_requests() {
    ControlSettings before = beer_settings(Modes::beerConstant, 12);
    before.storeToFilesystem();
    NoMemory allocator;
    JsonDocument truncated(&allocator);
    before.toJson(truncated);
    assert(truncated.overflowed());
    assert(!Direct::write(ControlSettings::filename, truncated));
    assert(contents(settings_path) == expected(before));

    JsonDocument doc;
    doc["a"] = 1;
    assert(!Direct::write(("/" + std::string(100, 'x')).c_str(), doc));
    assert(!exists("./settings.tmp"));
}

static void ignores_leftover_from_interrupted_save() {
    ControlSettings before = beer_settings(Modes::beerConstant, 12);
    before.storeToFilesystem();
    std::ofstream("./settings.tmp") << std::string(4096, '{');
    ControlSettings loaded;
    loaded.loadFromFilesystem();
    assert(expected(loaded) == expected(before));
    ControlSettings after = beer_settings(Modes::off, 20);
    after.storeToFilesystem();
    assert(contents(settings_path) == expected(after));
    assert(!exists("./settings.tmp"));
}

// The HTTP server and the control loop both save settings, sometimes the same file.
static void serializes_tasks() {
    constexpr int rounds = 300;
    beer_settings(Modes::off, 20).storeToFilesystem();
    auto writer = [&](const char* name, const char* value) {
        for (int i = 0; i < rounds; ++i) {
            JsonDocument doc;
            doc["value"] = value;
            assert(Direct::write(name, doc));
        }
    };
    std::thread http(writer, "/shared.json", "http");
    std::thread http_other(writer, "/other.json", "other");
    std::thread reader([&] {
        for (int i = 0; i < rounds; ++i) {
            JsonDocument doc = Direct::read("/shared.json");
            assert(doc.isNull() || doc["value"] == "http" || doc["value"] == "a much longer value from the loop");
        }
    });
    writer("/shared.json", "a much longer value from the loop");
    http.join(); http_other.join(); reader.join();
    assert(Direct::read("/other.json")["value"] == "other");
    assert(!Direct::read("/shared.json").isNull());
    assert(!exists("./settings.tmp"));
}

int main() {
    saves_and_reloads();
    survives_power_cut_at_every_step();
    keeps_old_file_on_failure();
    rejects_unusable_requests();
    ignores_leftover_from_interrupted_save();
    serializes_tasks();
    std::cout << "Settings persistence: atomic replacement, failure handling and concurrent saves passed\n";
}
