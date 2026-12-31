#include "shim.h"
#include <cassert>
#include <iostream>

using GlycolCooling::Algorithm;

unsigned settings_writes = 0;
unsigned min_times_writes = 0;
TempControl tempControl;
ExtendedSettings extendedSettings;
MinTimes minTimes;
Display display;
httpServer http_server;
restHandler rest_handler;
PiLink piLink;
Logger Log;

FILE *fs_open(const char *filename, const char *mode) {
    return std::fopen((std::string(FS_PREFIX) + filename).c_str(), mode);
}

bool fs_remove(const char *filename) {
    return std::remove((std::string(FS_PREFIX) + filename).c_str()) == 0;
}

#undef rename
int replace_file(const char *from, const char *to) {
    const std::string target = to;
    if (target == std::string(FS_PREFIX) + ExtendedSettings::filename) ++settings_writes;
    if (target == std::string(FS_PREFIX) + MinTimes::filename) ++min_times_writes;
    return ::rename(from, to);
}

static JsonDocument parse(const std::string &text) {
    JsonDocument doc;
    assert(!deserializeJson(doc, text));
    return doc;
}

static bool update(const std::string &text) {
    return processExtendedSettingsJson(parse(text), true);
}

static std::string snapshot() {
    JsonDocument doc;
    serveExtendedSettings(doc);
    std::string result;
    serializeJson(doc, result);
    return result;
}

static void write_saved(const std::string &text, const char *filename = ExtendedSettings::filename) {
    FILE *file = fs_open(filename, "w");
    assert(file);
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
}

static void verify_defaults_and_reload() {
    extendedSettings.loadFromFilesystem();
    assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PredictiveCoast);
    assert(!extendedSettings.glycol);
    write_saved(R"({"glycol":true,"invertTFT":true,"largeTFT":false,"resetScreenOnPin":true})");
    extendedSettings.loadFromFilesystem();
    assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PredictiveCoast);
    assert(extendedSettings.glycol && extendedSettings.invertTFT && extendedSettings.resetScreenOnPin);

    for (const char *name : {"pulse_dose", "predictive_coast"}) {
        const std::string request = std::string(R"({"glycolCoolingAlgorithm":")") + name + "\"}";
        assert(update(request));
        JsonDocument response;
        serveExtendedSettings(response);
        assert(response["extendedSettings"]["glycolCoolingAlgorithm"] == name);
        extendedSettings.setDefaults();
        extendedSettings.loadFromFilesystem();
        assert(std::strcmp(GlycolCooling::selectionName(extendedSettings.glycolCoolingAlgorithm), name) == 0);
        assert(extendedSettings.glycol && extendedSettings.invertTFT);
    }
    for (const char *invalid : {"null", "42", "true", "[]", "{}", "\"unknown\""}) {
        write_saved(std::string(R"({"glycol":true,"glycolCoolingAlgorithm":)") + invalid + "}");
        extendedSettings.loadFromFilesystem();
        assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PredictiveCoast);
        assert(extendedSettings.glycol);
    }
    assert(tempControl.mode_changes == 0);
    assert(display.calls == 0);
    assert(min_times_writes == 0);
}

static void verify_partial_and_idempotent_updates() {
    assert(update(R"({"glycolCoolingAlgorithm":"pulse_dose"})"));
    assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PulseDose);
    const std::string before = snapshot();
    const unsigned writes = settings_writes;
    const unsigned mode_changes = tempControl.mode_changes;
    const unsigned display_calls = display.calls;
    assert(update(R"({"glycolCoolingAlgorithm":"pulse_dose"})"));
    assert(update("{}"));
    assert(update(R"({"glycol":true,"largeTFT":false,"invertTFT":false,"resetScreenOnPin":false})"));
    assert(snapshot() == before);
    assert(settings_writes == writes);
    assert(tempControl.mode_changes == mode_changes);
    assert(display.calls == display_calls);
    assert(update(R"({"largeTFT":true})"));
    assert(extendedSettings.largeTFT);
    assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PulseDose);
    assert(settings_writes == writes + 1);
    assert(tempControl.mode_changes == mode_changes);

    assert(update(R"({"SETTINGS_CHOICE":2,"MIN_SWITCH_TIME":123})"));
    assert(minTimes.settings_choice == MIN_TIMES_CUSTOM);
    assert(minTimes.MIN_SWITCH_TIME == 123);
    assert(min_times_writes == 1);
    assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PulseDose);
}

// Requests arrive on the HTTP task while the control loop may be drawing.
static void verify_http_leaves_drawing_to_the_loop() {
    const unsigned display_calls = display.calls;
    for (const char *key : {"largeTFT", "invertTFT"}) {
        for (const char *value : {"true", "false"}) {
            http_server.lcd_reinit_rqd = false;
            const std::string request = std::string("{\"") + key + "\":" + value + "}";
            const std::string opposite = std::string("{\"") + key + "\":" + (*value == 't' ? "false" : "true") + "}";
            assert(update(opposite));
            http_server.lcd_reinit_rqd = false;
            const unsigned writes = settings_writes;
            assert(update(request));
            assert(http_server.lcd_reinit_rqd && settings_writes == writes + 1);
            http_server.lcd_reinit_rqd = false;
            assert(update(request)); // No change, so nothing to redraw
            assert(!http_server.lcd_reinit_rqd && settings_writes == writes + 1);
        }
    }
    // The loop draws every second anyway, which is all this setting asks for.
    assert(update(R"({"resetScreenOnPin":true})") && extendedSettings.resetScreenOnPin);
    assert(update(R"({"resetScreenOnPin":false})") && !extendedSettings.resetScreenOnPin);
    assert(update(R"({"glycolCoolingAlgorithm":"pulse_dose"})"));
    assert(!http_server.lcd_reinit_rqd);
    http_server.processQueuedDisplayReinit();
    assert(display.calls == display_calls);

    // Any number of changes is one redraw, with the last settings.
    assert(update(R"({"largeTFT":true,"invertTFT":true})") && update(R"({"largeTFT":false})"));
    assert(display.calls == display_calls);
    http_server.processQueuedDisplayReinit();
    assert(display.calls == display_calls + 3); // Set up, then the fixed text and the state
    http_server.processQueuedDisplayReinit();
    assert(display.calls == display_calls + 3);

    // One that arrives while drawing is not lost.
    display.while_starting = [] { display.while_starting = nullptr; assert(update(R"({"invertTFT":false})")); };
    http_server.lcd_reinit_rqd = true;
    http_server.processQueuedDisplayReinit();
    assert(http_server.lcd_reinit_rqd && !extendedSettings.invertTFT);
}

static void verify_invalid_http_is_atomic() {
    const std::string before = snapshot();
    const unsigned writes = settings_writes;
    const unsigned timing_writes = min_times_writes;
    const unsigned mode_changes = tempControl.mode_changes;
    const unsigned display_calls = display.calls;
    for (const char *invalid : {"null", "0", "1.5", "true", "[]", "{}", "\"\"", "\"PULSE_DOSE\"", "\"unknown\""}) {
        assert(!update(std::string(R"({"glycol":false,"largeTFT":false,"MIN_SWITCH_TIME":1,"glycolCoolingAlgorithm":)") + invalid + "}"));
        assert(snapshot() == before);
    }
    for (const char *invalid : {
        R"({"glycolCoolingAlgorithm":"predictive_coast","glycol":null})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","largeTFT":1})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","invertTFT":"true"})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","resetScreenOnPin":[]})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","SETTINGS_CHOICE":3})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","SETTINGS_CHOICE":null})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","MIN_SWITCH_TIME":-1})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","MIN_SWITCH_TIME":65536})",
        R"({"glycolCoolingAlgorithm":"predictive_coast","MIN_SWITCH_TIME":1.5})",
        "null", "true", "[]", "42"
    }) {
        assert(!update(invalid));
        assert(snapshot() == before);
    }
    assert(settings_writes == writes && min_times_writes == timing_writes);
    assert(tempControl.mode_changes == mode_changes && display.calls == display_calls);
    assert(!extendedSettings.setGlycolCoolingAlgorithm(static_cast<Algorithm>(99)));
    assert(snapshot() == before);
}

static void verify_telnet() {
    CommandProcessor processor;
    const unsigned mode_changes = tempControl.mode_changes;
    for (const char *name : {"predictive_coast", "pulse_dose", "pulse_dose"}) {
        piLink.incoming = std::string(R"({"glycolCoolingAlgorithm":")") + name + "\"}";
        processor.processExtendedSettingsJson();
        assert(piLink.prefix == 'X');
        const JsonDocument reply = parse(piLink.outgoing);
        assert(reply["glycolCoolingAlgorithm"] == name);
        assert(std::strcmp(GlycolCooling::selectionName(extendedSettings.glycolCoolingAlgorithm), name) == 0);
        assert(tempControl.mode_changes == mode_changes);
    }
    const unsigned writes = settings_writes;
    const std::string before = snapshot();
    for (const char *invalid : {"null", "123", "true", "\"unknown\""}) {
        piLink.incoming = std::string(R"({"glycol":false,"largeTFT":false,"glycolCoolingAlgorithm":)") + invalid + "}";
        processor.processExtendedSettingsJson();
        assert(snapshot() == before);
        assert(parse(piLink.outgoing)["glycolCoolingAlgorithm"] == "pulse_dose");
        assert(settings_writes == writes && tempControl.mode_changes == mode_changes);
    }
    extendedSettings.setDefaults();
    extendedSettings.loadFromFilesystem();
    assert(extendedSettings.glycolCoolingAlgorithm == Algorithm::PulseDose);
}

static void reboot() {
    extendedSettings.setDefaults();
    extendedSettings.loadFromFilesystem();
    minTimes = MinTimes();
    minTimes.loadFromFilesystem();
}

static void expect_times(uint16_t cool_off, uint16_t heat_off, uint16_t cool_on, uint16_t heat_on,
                         uint16_t fridge_off, uint16_t change, uint16_t cool_peak, uint16_t heat_peak) {
    assert(minTimes.MIN_COOL_OFF_TIME == cool_off && minTimes.MIN_HEAT_OFF_TIME == heat_off);
    assert(minTimes.MIN_COOL_ON_TIME == cool_on && minTimes.MIN_HEAT_ON_TIME == heat_on);
    assert(minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT == fridge_off);
    assert(minTimes.MIN_SWITCH_TIME == change);
    assert(minTimes.COOL_PEAK_DETECT_TIME == cool_peak && minTimes.HEAT_PEAK_DETECT_TIME == heat_peak);
    assert(minTimes.GLYCOL_WINDOW_PERIOD == 1000 && minTimes.GLYCOL_MIN_HEAT_ON_TIME == 10);
}
static void expect_compressor() { expect_times(300, 300, 180, 180, 600, 600, 1800, 900); }
static void expect_low_delay() { expect_times(60, 300, 20, 180, 60, 600, 1800, 900); }
static void expect_glycol() { expect_times(30, 30, 30, 30, 30, 60, 300, 300); }

static void expect_file_matches_memory() {
    JsonDocument saved, current;
    FILE *file = fs_open(MinTimes::filename, "r");
    assert(file);
    char text[1024];
    text[std::fread(text, 1, sizeof(text) - 1, file)] = '\0';
    std::fclose(file);
    assert(!deserializeJson(saved, text));
    minTimes.toJson(current);
    assert(saved == current);
}

static void verify_min_times_follow_controller_type() {
    for (int choice : {MIN_TIMES_DEFAULT, MIN_TIMES_LOW_DELAY}) {
        auto expect_chamber = choice == MIN_TIMES_DEFAULT ? expect_compressor : expect_low_delay;
        const std::string select = "{\"SETTINGS_CHOICE\":" + std::to_string(choice) + "}";
        // Saving a preset in one mode must not carry its times into the other.
        for (bool saved_in_glycol : {true, false}) {
            assert(update(R"({"SETTINGS_CHOICE":2})"));
            assert(update(saved_in_glycol ? R"({"glycol":true})" : R"({"glycol":false})"));
            assert(update(select));
            reboot();
            saved_in_glycol ? expect_glycol() : expect_chamber();
            const unsigned writes = min_times_writes;
            assert(update(saved_in_glycol ? R"({"glycol":false})" : R"({"glycol":true})"));
            assert(min_times_writes == writes + 1);
            expect_file_matches_memory();
            for (int restart = 0; restart < 2; ++restart) {
                saved_in_glycol ? expect_chamber() : expect_glycol();
                assert(minTimes.settings_choice == choice);
                reboot();
            }
        }
    }
}

static void verify_saved_times_are_repaired() {
    const std::string glycol_times = R"("MIN_COOL_OFF_TIME":30,"MIN_HEAT_OFF_TIME":30,"MIN_COOL_ON_TIME":30,"MIN_HEAT_ON_TIME":30,"MIN_COOL_OFF_TIME_FRIDGE_CONSTANT":30,"MIN_SWITCH_TIME":60,"COOL_PEAK_DETECT_TIME":300,"HEAT_PEAK_DETECT_TIME":300})";
    assert(update(R"({"glycol":false})"));
    write_saved(R"({"SETTINGS_CHOICE":0,)" + glycol_times, MinTimes::filename);
    reboot();
    expect_compressor();
    write_saved(R"({"SETTINGS_CHOICE":1,)" + glycol_times, MinTimes::filename);
    reboot();
    expect_low_delay();
    assert(minTimes.settings_choice == MIN_TIMES_LOW_DELAY);
    // Without a usable choice the times cannot be trusted either.
    for (const char *choice : {R"({"SETTINGS_CHOICE":3,)", R"({"SETTINGS_CHOICE":-1,)",
                               R"({"SETTINGS_CHOICE":"2",)", "{"}) {
        write_saved(choice + glycol_times, MinTimes::filename);
        reboot();
        expect_compressor();
        assert(minTimes.settings_choice == MIN_TIMES_DEFAULT);
    }
}

static void verify_custom_times() {
    assert(update(R"({"glycol":false,"SETTINGS_CHOICE":2,"MIN_COOL_OFF_TIME":411,"MIN_HEAT_OFF_TIME":412,"MIN_COOL_ON_TIME":413,"MIN_HEAT_ON_TIME":414,"MIN_COOL_OFF_TIME_FRIDGE_CONSTANT":415,"MIN_SWITCH_TIME":416,"COOL_PEAK_DETECT_TIME":417,"HEAT_PEAK_DETECT_TIME":418})"));
    reboot();
    expect_times(411, 412, 413, 414, 415, 416, 417, 418);
    // Other settings leave them alone.
    assert(update(R"({"glycol":false,"largeTFT":true})") && update(R"({"largeTFT":false})"));
    expect_times(411, 412, 413, 414, 415, 416, 417, 418);
    // They were chosen for one controller type, so a change of type replaces them. The settings page sends the times it
    // loaded along with that change, which must not bring them back. Neither must Telnet.
    const std::string custom = R"("SETTINGS_CHOICE":2,"MIN_COOL_OFF_TIME":31,"MIN_HEAT_OFF_TIME":32,"MIN_COOL_ON_TIME":33,"MIN_HEAT_ON_TIME":34,"MIN_COOL_OFF_TIME_FRIDGE_CONSTANT":35,"MIN_SWITCH_TIME":36,"COOL_PEAK_DETECT_TIME":37,"HEAT_PEAK_DETECT_TIME":38})";
    for (bool on : {true, false, true, false}) {
        static int change = 0;
        const std::string glycol = std::string(R"({"glycol":)") + (on ? "true" : "false");
        const std::string unchanged = std::string(R"({"glycol":)") + (on ? "false" : "true");
        assert(update(unchanged + "," + custom));
        expect_times(31, 32, 33, 34, 35, 36, 37, 38);
        if (change++ < 2) {
            assert(update(glycol + "," + custom));
        } else {
            CommandProcessor processor;
            piLink.incoming = glycol + "}";
            processor.processExtendedSettingsJson();
        }
        assert(extendedSettings.glycol == on);
        for (int restart = 0; restart < 2; ++restart) {
            on ? expect_glycol() : expect_compressor();
            assert(minTimes.settings_choice == MIN_TIMES_DEFAULT);
            expect_file_matches_memory();
            reboot();
        }
    }
    // A preset chosen in the same save still counts.
    assert(update(R"({"glycol":true,"SETTINGS_CHOICE":1})") && minTimes.settings_choice == MIN_TIMES_LOW_DELAY);
    expect_glycol();
    assert(update(R"({"glycol":false,"SETTINGS_CHOICE":1})") && minTimes.settings_choice == MIN_TIMES_LOW_DELAY);
    expect_low_delay();
    // Missing or unusable times fall back to the normal set for the controller type.
    write_saved(R"({"SETTINGS_CHOICE":2,"MIN_COOL_OFF_TIME":411,"MIN_SWITCH_TIME":-5})", MinTimes::filename);
    reboot();
    expect_times(411, 300, 180, 180, 600, 600, 1800, 900);
    assert(minTimes.settings_choice == MIN_TIMES_CUSTOM);
    write_saved(R"({"glycol":true})");
    reboot();
    expect_times(411, 30, 30, 30, 30, 60, 300, 300);
    assert(minTimes.settings_choice == MIN_TIMES_CUSTOM);
}

// Fermentrack hears about changes straight away, whichever of the settings it is.
static void verify_changes_are_pushed() {
    CommandProcessor processor;
    assert(update(R"({"glycol":false,"invertTFT":false,"largeTFT":false})"));
    auto pushed = [] { const bool result = rest_handler.force_full_config_send; rest_handler.force_full_config_send = false; return result; };
    pushed();
    for (const char *request : {R"({"glycol":true})", R"({"invertTFT":true})", R"({"largeTFT":true})",
                                R"({"glycol":false,"invertTFT":false})"}) {
        assert(update(request) && pushed());
        assert(update(request) && !pushed()); // No change
    }
    assert(!update(R"({"glycol":true,"largeTFT":1})") && !pushed());
    for (const char *request : {R"({"glycol":true})", R"({"invertTFT":true})"}) {
        piLink.incoming = request;
        processor.processExtendedSettingsJson();
        assert(pushed());
    }
    piLink.incoming = R"({"glycol":false,"largeTFT":1})";
    processor.processExtendedSettingsJson();
    assert(!pushed());
}

int main() {
    verify_defaults_and_reload();
    verify_partial_and_idempotent_updates();
    verify_invalid_http_is_atomic();
    verify_telnet();
    verify_min_times_follow_controller_type();
    verify_saved_times_are_repaired();
    verify_custom_times();
    verify_changes_are_pushed();
    verify_http_leaves_drawing_to_the_loop();
    std::cout << "Cooling selector settings: defaults, persistence, partial HTTP updates, atomic rejection, Telnet, minimum times, and deferred drawing passed\n";
}
