#include "SettingLoader.h"
#include "Display.h"
#include "PiLink.h"
#include "TempControl.h"
#include "http_server.h"
#include <cassert>
#include <iostream>
#include <string>

Display display;
PiLink piLink;
Logger Log;
TempControl tempControl;
ExtendedSettings extendedSettings;
ExtendedSettings::ExtendedSettings() { glycol = false; }

constexpr temperature celsius(double degrees) { return temperature(degrees * 512 + C_OFFSET); }

// None of these may be taken for a number, a switch, a mode or a unit.
static const char* const unusable[] = {"null", "\"null\"", "\"\"", "\" \"", "\"abc\"", "[]", "[20]", "{}", "{\"a\":20}",
                                       "1e999", "-1e999", "\"nan\"", "\"inf\"", "\"1e3\"", "\"20.5.5\""};

// Both ends of what may be set, and the nearest tenth of a degree outside them. A client can send either as a number
// or as text, and text can name a unit that is not the configured one.
struct Setpoint { char format; const char* text; double celsius; };
static const Setpoint at_the_limits[] = {
    {'C', "-5", -5}, {'C', "45", 45}, {'F', "23", -5}, {'F', "113", 45},
    {'F', "\"-5.0 C\"", -5}, {'F', "\"45.0 C\"", 45}, {'C', "\"23.0 F\"", -5}, {'C', "\"113.0 F\"", 45}};
static const struct { char format; const char* text; } outside_the_limits[] = {
    {'C', "-5.1"}, {'C', "45.1"}, {'F', "22.9"}, {'F', "113.1"},
    {'F', "\"-5.1 C\""}, {'F', "\"45.1 C\""}, {'C', "\"22.9 F\""}, {'C', "\"113.1 F\""},
    {'C', "68"}, {'F', "20"}, // Meant in the other unit
    {'C', "1000000"}, {'F', "1000000"}, {'C', "-1e30"}, {'F', "-1e30"}};

struct Number { const char* key; temperature ControlConstants::* field; };
static const Number temperatures[] = {
    {"tempSetMin", &ControlConstants::tempSettingMin}, {"tempSetMax", &ControlConstants::tempSettingMax}};
static const Number differences[] = {
    {"pidMax", &ControlConstants::pidMax}, {"iMaxErr", &ControlConstants::iMaxError},
    {"idleRangeH", &ControlConstants::idleRangeHigh}, {"idleRangeL", &ControlConstants::idleRangeLow},
    {"heatTargetH", &ControlConstants::heatingTargetUpper}, {"heatTargetL", &ControlConstants::heatingTargetLower},
    {"coolTargetH", &ControlConstants::coolingTargetUpper}, {"coolTargetL", &ControlConstants::coolingTargetLower}};
static const Number factors[] = {
    {"Kp", &ControlConstants::Kp}, {"Ki", &ControlConstants::Ki}, {"Kd", &ControlConstants::Kd}};
static const char* const counts[] = {"maxHeatTimeForEst", "maxCoolTimeForEst", "fridgeFastFilt", "fridgeSlowFilt",
                                     "fridgeSlopeFilt", "beerFastFilt", "beerSlowFilt", "beerSlopeFilt"};

// Everything a refused setting must leave alone
static std::string snapshot() {
    const auto& cc = tempControl.cc;
    const auto& cs = tempControl.cs;
    std::string text = {cs.mode, ' ', cc.tempFormat};
    for (int value : {int(cs.beerSetting), int(cs.fridgeSetting), int(cs.heatEstimator), int(cs.coolEstimator),
                      int(cc.Kp_heat), int(cc.Ki_heat), int(cc.Kd_heat), int(cc.pidMax_heat),
                      int(cc.maxHeatTimeForEstimate), int(cc.maxCoolTimeForEstimate),
                      int(cc.fridgeFastFilter), int(cc.fridgeSlowFilter), int(cc.fridgeSlopeFilter),
                      int(cc.beerFastFilter), int(cc.beerSlowFilter), int(cc.beerSlopeFilter),
                      int(cc.lightAsHeater), int(cc.rotaryHalfSteps),
                      tempControl.fridge.fast, tempControl.fridge.slow, tempControl.fridge.slope,
                      tempControl.beer.fast, tempControl.beer.slow, tempControl.beer.slope})
        text += " " + std::to_string(value);
    for (const auto& number : temperatures) text += " " + std::to_string(cc.*number.field);
    for (const auto& number : differences) text += " " + std::to_string(cc.*number.field);
    for (const auto& number : factors) text += " " + std::to_string(cc.*number.field);
    return text;
}

static void start(char mode = Modes::beerConstant, char format = 'C') {
    extendedSettings.glycol = false;
    tempControl.cc.setDefaults();
    tempControl.cc.tempFormat = format;
    tempControl.cs.mode = mode;
    tempControl.cs.beerSetting = celsius(12);
    tempControl.cs.fridgeSetting = celsius(4);
    tempControl.cs.heatEstimator = 100;
    tempControl.cs.coolEstimator = 200;
    tempControl.beer = tempControl.fridge = Sensor();
    tempControl.settings_writes = tempControl.constants_writes = 0;
    piLink = PiLink();
}

static std::string pair(const char* key, const std::string& value) { return "\"" + std::string(key) + "\":" + value; }

static void serial(const std::string& message) {
    piLink.output.clear();
    piLink.incoming = message;
    CommandProcessor::processSettingsJson();
}

static void serial_accepts_what_clients_send() {
    // brewpi-script sends numbers and leaves the keys unquoted; serial_to_fermentrack sends text.
    for (const char* message : {"{mode:\"b\", beerSet:20.5}", "{mode:\"b\", beerSet:\"20.5\"}", "{\"mode\": \"b\", \"beerSet\": \"20.50 C\"}"}) {
        start(Modes::off);
        serial(message);
        assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == celsius(20.5));
        assert(piLink.beer_note.find("Beer temp set to 20.5") == 0 && piLink.output.empty());
    }
    start();
    serial("{beerSet:20.5}");
    for (const char* whole : {"20", "20.0", "\"20\"", "\"20.0\""}) {
        serial("{" + pair("beerSet", whole) + "}");
        assert(tempControl.cs.beerSetting == celsius(20)); // No fraction left over from 20.5
    }
    serial("{beerSet:\"-4.5\"}");
    assert(tempControl.cs.beerSetting == celsius(-4.5));
    serial("{beerSet:-0.5}");
    assert(tempControl.cs.beerSetting == celsius(-0.5));

    start(Modes::fridgeConstant, 'F');
    serial("{mode:\"f\", fridgeSet:68}");
    assert(std::abs(tempControl.cs.fridgeSetting - celsius(20)) <= 1);
    assert(piLink.fridge_note == "Fridge temp set to 68 in web interface");
    serial("{\"tempFormat\":\"C\",\"fridgeSet\":4.25}");
    assert(tempControl.cc.tempFormat == 'C' && tempControl.cs.fridgeSetting == celsius(4.25));

    // An unset setpoint is reported as null. Sending that back changes only the rest.
    for (const char* unset : {"null", "\"null\"", "\"\""}) {
        start(Modes::off);
        serial(std::string("{\"mode\":\"b\",\"fridgeSet\":") + unset + ",\"beerSet\":\"18.0\"}");
        assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == celsius(18));
        assert(tempControl.cs.fridgeSetting == INVALID_TEMP || tempControl.cs.fridgeSetting == celsius(4));
    }
}

static void serial_constants() {
    for (const char* format : {"%g", "\"%g\""}) {
        start();
        auto send = [&](const char* key, double value) {
            char text[32];
            std::snprintf(text, sizeof(text), format, value);
            serial("{" + pair(key, text) + "}");
            assert(piLink.output.empty());
        };
        for (const auto& number : temperatures) { send(number.key, 2.5); assert(tempControl.cc.*number.field == celsius(2.5)); }
        for (const auto& number : differences) { send(number.key, -0.25); assert(tempControl.cc.*number.field == -128); }
        for (const auto& number : factors) { send(number.key, 5.123); assert(tempControl.cc.*number.field == 2623); }
        send("heatEst", 0.199); assert(tempControl.cs.heatEstimator == 102);
        send("coolEst", 9.787); assert(tempControl.cs.coolEstimator == 5011);
        for (const char* key : counts) send(key, 7);
        assert(tempControl.cc.maxHeatTimeForEstimate == 7 && tempControl.cc.maxCoolTimeForEstimate == 7);
        for (const Sensor& sensor : {tempControl.beer, tempControl.fridge})
            assert(sensor.fast == 7 && sensor.slow == 7 && sensor.slope == 7);
    }
    for (const char* on : {"true", "1", "\"1\""}) for (const char* off : {"false", "0", "\"0\""}) {
        start();
        serial("{" + pair("lah", on) + "," + pair("hs", on) + "}");
        assert(tempControl.cc.lightAsHeater == 1 && tempControl.cc.rotaryHalfSteps == 1);
        serial("{" + pair("lah", off) + "," + pair("hs", off) + "}");
        assert(tempControl.cc.lightAsHeater == 0 && tempControl.cc.rotaryHalfSteps == 0);
    }
    // Numbers that need an exponent, or do not fit, end up at zero or at the limit.
    start();
    serial("{\"Kp\":0.00001,\"Ki\":100,\"Kd\":-1e30,\"tempSetMax\":1000000,\"tempSetMin\":-1e30}");
    assert(tempControl.cc.Kp == 0 && tempControl.cc.Ki == MAX_TEMP && tempControl.cc.Kd == MIN_TEMP);
    assert(tempControl.cc.tempSettingMax == MAX_TEMP && tempControl.cc.tempSettingMin == MIN_TEMP);
}

static void serial_setpoint_limits() {
    for (const Setpoint& sent : at_the_limits) {
        start(Modes::beerConstant, sent.format);
        serial("{" + pair("beerSet", sent.text) + "," + pair("fridgeSet", sent.text) + "}");
        assert(piLink.output.empty());
        assert(tempControl.cs.beerSetting == celsius(sent.celsius) && tempControl.cs.fridgeSetting == celsius(sent.celsius));
    }
    for (const auto& sent : outside_the_limits) for (const char* key : {"beerSet", "fridgeSet"}) {
        start(Modes::fridgeConstant, sent.format);
        const std::string before = snapshot();
        serial("{" + pair(key, sent.text) + "}");
        if (snapshot() != before || piLink.output.find(std::string("Invalid ") + key) != 0) {
            std::cerr << "applied or did not report " << key << ": " << sent.text << " in " << sent.format << "\n";
            assert(false);
        }
        assert(piLink.beer_note.empty() && piLink.fridge_note.empty());
    }
    // The limits of the fridge do not apply: a cold crash is below their default minimum of 1 C.
    start(Modes::beerConstant, 'F');
    serial("{beerSet:33}");
    assert(tempControl.cs.beerSetting < tempControl.cc.tempSettingMin && std::abs(tempControl.cs.beerSetting - celsius(5 / 9.)) <= 1);
}

static void serial_ignores_unusable_values() {
    start();
    const std::string before = snapshot();
    auto refuse = [&](const char* key, const char* value) {
        serial("{" + pair(key, value) + "}");
        if (snapshot() != before || piLink.output.find("Invalid") != 0 || !piLink.beer_note.empty() || !piLink.fridge_note.empty()) {
            std::cerr << "applied or did not report " << key << ": " << value << "\n";
            assert(false);
        }
    };
    for (const char* value : unusable) {
        for (const auto& number : temperatures) refuse(number.key, value);
        for (const auto& number : differences) refuse(number.key, value);
        for (const auto& number : factors) refuse(number.key, value);
        for (const char* key : {"mode", "tempFormat", "beerSet", "fridgeSet", "heatEst", "coolEst", "lah", "hs"}) refuse(key, value);
        for (const char* key : counts) refuse(key, value);
    }
    for (const char* key : {"beerSet", "fridgeSet", "Kp", "pidMax", "tempSetMax", "mode", "tempFormat"}) refuse(key, "true");
    for (const char* key : {"mode", "tempFormat"}) refuse(key, "1");
    for (const char* key : counts) for (const char* value : {"-1", "70000", "\"-1\"", "true"}) refuse(key, value);
    for (const char* message : {"null", "[]", "42", "{broken", ""}) {
        serial(message);
        assert(snapshot() == before);
    }

    // The rest of the message still applies.
    serial("{\"mode\":null,\"beerSet\":\"abc\",\"Kp\":[],\"fridgeSet\":5}");
    assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == celsius(12));
    assert(tempControl.cc.Kp == 5 * 512 && tempControl.cs.fridgeSetting == celsius(5));

    piLink.incoming = "{\"a\":\"Beer\",\"b\":null,\"c\":5,\"d\":[],\"e\":\"\"}";
    CommandProcessor::setDeviceNames();
    assert((DeviceNameManager::names == std::map<std::string, std::string>{{"a", "Beer"}, {"e", ""}}));
}

// Fermentrack 2 passes its text straight to the setters.
static void upstream_setpoints() {
    for (char format : {'C', 'F'}) {
        start(Modes::beerProfile, format);
        SettingLoader::setBeerSetting("20.00 C");
        SettingLoader::setFridgeSetting("5.00 C");
        assert(tempControl.cs.beerSetting == celsius(20) && tempControl.cs.fridgeSetting == celsius(5));
        assert(piLink.beer_note == "Beer temp set to 20.00 C by temperature profile");
        piLink.beer_note.clear();
        for (const char* text : {"", "null", "None", "abc", "20.00 K"}) {
            SettingLoader::setBeerSetting(text);
            SettingLoader::setFridgeSetting(text);
            assert(tempControl.cs.beerSetting == celsius(20) && tempControl.cs.fridgeSetting == celsius(5));
            assert(piLink.beer_note.empty());
        }
        SettingLoader::setBeerSetting("68.00 F");
        assert(std::abs(tempControl.cs.beerSetting - celsius(20)) <= 1);
    }
}

static bool put(bool (*handler)(const JsonDocument&, bool), const std::string& text) {
    JsonDocument doc;
    assert(!deserializeJson(doc, text));
    return handler(doc, true);
}

static bool constants(const std::string& text) { return put(processControlConstantsJson, text); }

static void http_constants() {
    start();
    assert(constants("{\"tempFormat\":\"F\"}")); // All the web page sends
    assert(tempControl.cc.tempFormat == 'F' && tempControl.constants_writes == 1);
    assert(constants("{\"tempFormat\":\"F\"}") && constants("{}"));
    assert(tempControl.constants_writes == 1);

    // Temperatures in the same request are in the new unit.
    assert(constants("{\"tempSetMin\":2.5,\"tempFormat\":\"C\",\"tempSetMax\":25}"));
    assert(tempControl.cc.tempSettingMin == celsius(2.5) && tempControl.cc.tempSettingMax == celsius(25));

    start();
    for (const auto& number : differences) assert(constants("{" + pair(number.key, "-0.5") + "}") && tempControl.cc.*number.field == -256);
    for (const auto& number : factors) assert(constants("{" + pair(number.key, "5.123") + "}") && tempControl.cc.*number.field == 2623);
    for (const auto& number : factors) assert(constants("{" + pair(number.key, "-12345.678") + "}") && tempControl.cc.*number.field == MIN_TEMP);
    for (const auto& number : temperatures) assert(constants("{" + pair(number.key, "1e30") + "}") && tempControl.cc.*number.field == MAX_TEMP);
    for (const char* key : counts) assert(constants("{" + pair(key, "7") + "}"));
    for (const Sensor& sensor : {tempControl.beer, tempControl.fridge})
        assert(sensor.fast == 7 && sensor.slow == 7 && sensor.slope == 7);
    // The switches are reported as numbers, so take them back that way too.
    for (const char* on : {"true", "1"}) for (const char* off : {"false", "0"}) {
        assert(constants("{" + pair("lah", on) + "," + pair("hs", on) + "}"));
        assert(tempControl.cc.lightAsHeater == 1 && tempControl.cc.rotaryHalfSteps == 1);
        assert(constants("{" + pair("lah", off) + "," + pair("hs", off) + "}"));
        assert(tempControl.cc.lightAsHeater == 0 && tempControl.cc.rotaryHalfSteps == 0);
    }
}

static void http_constants_are_all_or_nothing() {
    start();
    const std::string before = snapshot();
    auto refuse = [&](const char* key, const char* value) {
        std::string valid;
        for (const auto& other : {"tempFormat", "Ki", "tempSetMin", "beerSlopeFilt", "lah", "KpHeat"})
            if (std::strcmp(other, key)) valid += (valid.empty() ? "" : ",") + pair(other, std::strcmp(other, "tempFormat") ? "1" : "\"F\"");
        for (const std::string& body : {"{" + valid + "," + pair(key, value) + "}", "{" + pair(key, value) + "," + valid + "}"}) {
            if (constants(body) || snapshot() != before || tempControl.constants_writes) {
                std::cerr << "applied or did not refuse " << body << "\n";
                assert(false);
            }
        }
    };
    for (const char* value : unusable) {
        for (const auto& number : temperatures) refuse(number.key, value);
        for (const auto& number : differences) refuse(number.key, value);
        for (const auto& number : factors) refuse(number.key, value);
        for (const char* key : {"tempFormat", "lah", "hs", "KpHeat", "KiHeat", "KdHeat", "pidMaxHeat"}) refuse(key, value);
        for (const char* key : counts) refuse(key, value);
    }
    for (const char* value : {"1", "true", "\"K\"", "\"CF\""}) refuse("tempFormat", value);
    for (const char* key : {"tempSetMin", "pidMax", "Kd", "beerFastFilt", "maxCoolTimeForEst"}) refuse(key, "true");
    for (const char* key : counts) for (const char* value : {"-1", "70000", "1.5"}) refuse(key, value);
    for (const char* body : {"null", "[]", "42", "\"C\""}) assert(!constants(body) && snapshot() == before);
}

static bool mode(const std::string& text) { return put(processUpdateModeJson, text); }

static void http_mode() {
    // What the web page sends: always both keys, with 0 when the mode takes no setpoint.
    start(Modes::off);
    assert(mode("{\"newMode\":\"b\",\"setPoint\":20.5}"));
    assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == celsius(20.5));
    assert(tempControl.cs.fridgeSetting == celsius(4));
    assert(mode("{\"newMode\":\"f\",\"setPoint\":3}"));
    assert(tempControl.cs.mode == Modes::fridgeConstant && tempControl.cs.fridgeSetting == celsius(3));
    assert(tempControl.cs.beerSetting == celsius(20.5));
    assert(mode("{\"newMode\":\"o\",\"setPoint\":0.0}"));
    assert(tempControl.cs.mode == Modes::off);
    assert(tempControl.cs.beerSetting == INVALID_TEMP && tempControl.cs.fridgeSetting == INVALID_TEMP);

    // Zero is a temperature like any other when it is sent on purpose.
    start(Modes::beerConstant);
    assert(mode("{\"setPoint\":0}") && tempControl.cs.beerSetting == celsius(0));
    // Only the setpoint of the current mode changes; numbers keep one decimal, text may name its unit.
    start(Modes::fridgeConstant, 'F');
    assert(mode("{\"setPoint\":68.04}") && tempControl.cs.beerSetting == celsius(12));
    assert(std::abs(tempControl.cs.fridgeSetting - celsius(20)) <= 1);
    assert(mode("{\"setPoint\":\"5.5 C\"}") && tempControl.cs.fridgeSetting == celsius(5.5));

    // Fridge Constant becomes Beer Constant on glycol, and so does its setpoint.
    start(Modes::off);
    extendedSettings.glycol = true;
    assert(mode("{\"newMode\":\"f\",\"setPoint\":18}"));
    assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == celsius(18));
    assert(tempControl.cs.fridgeSetting == celsius(4));
}

static void http_mode_setpoint_limits() {
    for (char next : {Modes::beerConstant, Modes::fridgeConstant}) {
        const std::string new_mode = pair("newMode", std::string("\"") + next + "\"") + ",";
        for (const Setpoint& sent : at_the_limits) {
            start(Modes::off, sent.format);
            assert(mode("{" + new_mode + pair("setPoint", sent.text) + "}") && tempControl.cs.mode == next);
            assert((next == Modes::beerConstant ? tempControl.cs.beerSetting : tempControl.cs.fridgeSetting) == celsius(sent.celsius));
        }
        for (const auto& sent : outside_the_limits) {
            // With a change of mode, and for the mode already in use
            for (char current : {char(Modes::off), next}) {
                start(current, sent.format);
                const std::string before = snapshot();
                const std::string body = "{" + (current == next ? "" : new_mode) + pair("setPoint", sent.text) + "}";
                if (mode(body) || snapshot() != before || tempControl.settings_writes) {
                    std::cerr << "applied or did not refuse " << body << " in " << sent.format << "\n";
                    assert(false);
                }
            }
        }
    }
}

static void http_mode_without_a_setpoint() {
    for (char next : {Modes::beerConstant, Modes::fridgeConstant, Modes::beerProfile, Modes::test}) {
        start(Modes::off);
        assert(mode("{" + pair("newMode", std::string("\"") + next + "\"") + "}"));
        assert(tempControl.cs.mode == next);
        assert(tempControl.cs.beerSetting == celsius(12) && tempControl.cs.fridgeSetting == celsius(4));
        // One that was never set stays unset, which holds the outputs off.
        start(Modes::beerConstant);
        assert(mode("{\"newMode\":\"o\"}") && mode("{" + pair("newMode", std::string("\"") + next + "\"") + "}"));
        assert(tempControl.cs.beerSetting == INVALID_TEMP && tempControl.cs.fridgeSetting == INVALID_TEMP);
    }
    start();
    const std::string before = snapshot();
    assert(mode("{}") && snapshot() == before);
}

// Off, Beer Profile and the test mode do not take a setpoint from here, whatever came with the request.
static void http_mode_ignores_a_setpoint_it_does_not_take() {
    for (char next : {Modes::off, Modes::beerProfile, Modes::test}) {
        for (std::string value : {"0", "20.5", "null", "\"\"", "\"abc\"", "[]", "{}", "true", "1e999"}) {
            start(Modes::beerConstant);
            assert(mode("{" + pair("setPoint", value) + "," + pair("newMode", std::string("\"") + next + "\"") + "}"));
            const temperature beer = next == Modes::off ? INVALID_TEMP : celsius(12);
            const temperature fridge = next == Modes::off ? INVALID_TEMP : celsius(4);
            assert(tempControl.cs.mode == next && tempControl.cs.beerSetting == beer && tempControl.cs.fridgeSetting == fridge);
            assert(mode("{" + pair("setPoint", value) + "}")); // And while already in that mode
            assert(tempControl.cs.mode == next && tempControl.cs.beerSetting == beer && tempControl.cs.fridgeSetting == fridge);
        }
    }
}

static void http_mode_is_all_or_nothing() {
    auto refuse = [](const std::string& body, char current) {
        for (bool glycol : {false, true}) {
            start(current);
            extendedSettings.glycol = glycol;
            const std::string before = snapshot();
            if (mode(body) || snapshot() != before || tempControl.settings_writes) {
                std::cerr << "applied or did not refuse " << body << " in mode " << current << "\n";
                assert(false);
            }
        }
    };
    for (char current : {Modes::off, Modes::beerConstant, Modes::fridgeConstant, Modes::beerProfile, Modes::test}) {
        for (const char* value : unusable) {
            for (const char* next : {"\"b\"", "\"f\""})
                refuse("{" + pair("newMode", next) + "," + pair("setPoint", value) + "}", current);
            if (current == Modes::beerConstant || current == Modes::fridgeConstant)
                refuse("{" + pair("setPoint", value) + "}", current);
        }
        for (const char* value : {"null", "1", "true", "\"\"", "\"x\"", "\"bf\"", "\"B\"", "[]", "[\"b\"]", "{}"}) {
            refuse("{" + pair("newMode", value) + ",\"setPoint\":20}", current);
            refuse("{" + pair("newMode", value) + "}", current);
        }
        for (const char* body : {"null", "[]", "42", "\"b\""}) refuse(body, current);
    }
    refuse("{\"newMode\":\"b\",\"setPoint\":true}", Modes::off);
}

int main() {
    serial_accepts_what_clients_send();
    serial_constants();
    serial_setpoint_limits();
    serial_ignores_unusable_values();
    upstream_setpoints();
    http_constants();
    http_constants_are_all_or_nothing();
    http_mode();
    http_mode_setpoint_limits();
    http_mode_without_a_setpoint();
    http_mode_ignores_a_setpoint_it_does_not_take();
    http_mode_is_all_or_nothing();
    std::cout << "Settings from clients: serial, upstream and HTTP values passed\n";
}
