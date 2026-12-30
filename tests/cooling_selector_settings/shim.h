#pragma once

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include "EepromStructs.h"
#include "JsonKeys.h"
#include "MinTimesTypes.h"

#define FS_PREFIX "."
extern unsigned settings_writes;
extern unsigned min_times_writes;
FILE *fs_open(const char *filename, const char *mode);
bool fs_remove(const char *filename);
// Saves are counted when the finished file replaces the old one.
int replace_file(const char *from, const char *to);
#define rename replace_file

// These checks are single-threaded; settings_persistence covers concurrent saves.
struct StaticSemaphore_t {};
using SemaphoreHandle_t = StaticSemaphore_t *;
#define portMAX_DELAY 0xffffffffu
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage) { return storage; }
inline int xSemaphoreTake(SemaphoreHandle_t, unsigned) { return 1; }
inline int xSemaphoreGive(SemaphoreHandle_t) { return 1; }

inline size_t test_strlcpy(char *dest, const char *src, size_t size) {
    const size_t length = std::strlen(src);
    if (size) {
        const size_t count = length < size - 1 ? length : size - 1;
        std::memcpy(dest, src, count);
        dest[count] = '\0';
    }
    return length;
}
#define strlcpy test_strlcpy

struct TempControl {
    unsigned mode_changes = 0;
    char mode = Modes::beerConstant;
    void setMode(char setting, bool) { mode = setting; ++mode_changes; }
};
extern TempControl tempControl;
extern ExtendedSettings extendedSettings;
extern MinTimes minTimes;

struct Display {
    unsigned calls = 0;
    void (*while_starting)() = nullptr;
    void init() { ++calls; if (while_starting) while_starting(); }
    void printStationaryText() { ++calls; }
    void printState() { ++calls; }
    void printAll() { ++calls; }
};
extern Display display;

struct httpServer {
    std::atomic<bool> lcd_reinit_rqd{false};
    void processQueuedDisplayReinit();
};
extern httpServer http_server;

struct restHandler { bool force_full_config_send = false; };
extern restHandler rest_handler;

struct PiLink {
    std::string incoming;
    std::string outgoing;
    char prefix = 0;
    void print(const char *) {}
    void printNewLine() {}
    void receiveJsonMessage(JsonDocument &doc) { deserializeJson(doc, incoming); }
    void sendJsonMessage(char type, const JsonDocument &doc) {
        prefix = type;
        outgoing.clear();
        serializeJson(doc, outgoing);
    }
};
extern PiLink piLink;
struct Logger { void error(const char *) {} };
extern Logger Log;
struct CommandProcessor {
    void processExtendedSettingsJson();
    void sendExtendedSettings();
};
bool processExtendedSettingsJson(const JsonDocument &, bool);
void serveExtendedSettings(JsonDocument &);
