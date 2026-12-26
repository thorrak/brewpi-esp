#include "TempControl.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>

TempControl tempControl;
ControlConstants::ControlConstants() { tempFormat = 'C'; }
ControlSettings::ControlSettings() {}

using Parser = bool (*)(const char*, temperature&);

// Marks a value the parser must leave alone. No input here produces it.
constexpr temperature untouched = 12345;

// The text is copied into a block of exactly its own size, so that the address
// sanitizer reports any read past its end.
static bool parse(Parser parser, const std::string& text, temperature& value) {
    const std::unique_ptr<char[]> copy(new char[text.size() + 1]);
    std::memcpy(copy.get(), text.c_str(), text.size() + 1);
    return parser(copy.get(), value);
}

static temperature parsed(Parser parser, const std::string& text) {
    temperature value = untouched;
    if (!parse(parser, text, value)) {
        std::cerr << "refused \"" << text << "\"\n";
        assert(false);
    }
    return value;
}

static void whole_numbers_and_decimals() {
    tempControl.cc.tempFormat = 'C';
    const struct { const char* text; double value; } numbers[] = {
        {"0", 0}, {"-0", 0}, {"20", 20}, {"020", 20}, {"20.0", 20}, {"20.5", 20.5}, {"-1", -1},
        {"-0.5", -0.5}, {"-0.05", -0.05}, {"0.001", 0.001}, {"20.25", 20.25}, {"19.611", 19.611},
        {"19.61111", 19.61111}, {"19.611111", 19.611111}, {"19.6111111", 19.6111111},
        {"19.999999999", 20}, {"0.99999", 1}, {"-0.000000000000000000001", 0},
        {" 20.5", 20.5}, {"20.5  ", 20.5}, {"  -0.5 ", -0.5},
        {".5", 0.5}, {"-.5", -0.5}, {"5.", 5}, {"5. ", 5}, {"+5", 5}, {"+.5", 0.5},
    };
    for (const auto& number : numbers) {
        // A longer number read just before must not leave anything behind.
        parsed(parseTemp, "68.5555555");
        const temperature fixed = std::lround(number.value * 512);
        assert(parsed(parseTemp, number.text) == fixed + C_OFFSET);
        assert(parsed(parseTempDiff, number.text) == fixed);
        assert(parsed(parseFixedPoint, number.text) == fixed);
    }
}

static void units() {
    for (char format : {'C', 'F'}) {
        tempControl.cc.tempFormat = format;
        // Fermentrack 2 names the unit, whatever the controller uses.
        for (const char* text : {"20 C", "20.00 C", " 20.0 C ", "20C"})
            assert(parsed(parseTemp, text) == intToTemp(20));
        for (const char* text : {"68 F", "68.00 F", " 68.0 F ", "68F"})
            assert(std::abs(parsed(parseTemp, text) - intToTemp(20)) <= 1);
        assert(parsed(parseTemp, "-0.5 C") == C_OFFSET - 256);
    }
    tempControl.cc.tempFormat = 'F';
    for (const char* text : {"68", "68 ", "68.0"})
        assert(parsed(parseTemp, text) == parsed(parseTemp, "68 F"));
    assert(parsed(parseTempDiff, "9") == 5 * 512);
    assert(parsed(parseTempDiff, "-0.9") == -256);
    assert(parsed(parseFixedPoint, "9") == 9 * 512); // Not a temperature
}

static void values_beyond_the_range_are_constrained() {
    for (char format : {'C', 'F'}) {
        tempControl.cc.tempFormat = format;
        for (const char* text : {"300", "9999", "32768", "99999.9", "4194304", "2147483648", "99999999999999999999999999"}) {
            for (Parser parser : {parseTemp, parseTempDiff, parseFixedPoint}) {
                assert(parsed(parser, text) == MAX_TEMP);
                assert(parsed(parser, std::string("-") + text) == MIN_TEMP);
            }
        }
    }
}

static void anything_else_is_refused() {
    for (const char* text : {"", " ", "-", "+", ".", "-.", ". 5", "5. 5", "+-5", "--5", "- 5", "1 2", "20.5.5", "20,5", "20..5",
                             "1e3", "1e-05", "1e+06", "0x10", "nan", "inf", "-inf", "null", "true", "abc", "20abc", "20.5abc",
                             "20 K", "20 c", "20 CF", "20 C 5", "C", "F", "20\n", "20.-5"}) {
        for (Parser parser : {parseTemp, parseTempDiff, parseFixedPoint}) {
            temperature value = untouched;
            if (parse(parser, text, value) || value != untouched) {
                std::cerr << "accepted \"" << text << "\" as " << value << "\n";
                assert(false);
            }
        }
    }
    // Only a temperature has a unit.
    for (const char* text : {"20 C", "20 F"}) {
        temperature value = untouched;
        assert(!parse(parseTempDiff, text, value) && !parse(parseFixedPoint, text, value) && value == untouched);
    }
}

// Every value the controller can hold survives being reported and sent back.
static void every_raw_value_round_trips() {
    for (char format : {'C', 'F'}) {
        tempControl.cc.tempFormat = format;
        for (int raw = MIN_TEMP; raw <= MAX_TEMP; ++raw) {
            for (int decimals = 1; decimals <= 3; ++decimals) {
                char text[16];
                // Half of the last digit, and one step for each truncated F conversion
                const double tolerance = 256 / std::pow(10, decimals) * (format == 'F' ? 5 / 9. : 1) + (format == 'F' ? 2 : 0.5);
                temperature value = parsed(parseTemp, tempToString(text, raw, decimals, sizeof(text)));
                assert(std::abs(value - raw) <= tolerance);
                if (decimals == 1) assert(tempToDouble(value, 1) == std::strtod(text, nullptr)); // Still displays the same
                value = parsed(parseTempDiff, tempDiffToString(text, raw, decimals, sizeof(text)));
                assert(std::abs(value - raw) <= tolerance);
                value = parsed(parseFixedPoint, fixedPointToString(text, long_temperature(raw), decimals, sizeof(text)));
                assert(std::abs(value - raw) <= 256 / std::pow(10, decimals) + 0.5);
            }
        }
        char text[16];
        temperature value = untouched;
        assert(!parse(parseTemp, tempToString(text, INVALID_TEMP, 1, sizeof(text)), value) && value == untouched);
    }
}

// Every hundredth of a degree far beyond both ends of the range, against floating point.
static void every_hundredth_matches_floating_point() {
    for (char format : {'C', 'F'}) {
        tempControl.cc.tempFormat = format;
        int previous = MIN_TEMP;
        for (int hundredths = -40000; hundredths <= 40000; ++hundredths) {
            char text[16];
            std::snprintf(text, sizeof(text), "%s%d.%02d", hundredths < 0 ? "-" : "", std::abs(hundredths) / 100, std::abs(hundredths) % 100);
            const double celsius = format == 'F' ? (hundredths / 100.0 - 32) * 5 / 9 : hundredths / 100.0;
            const double exact = std::min(std::max((celsius - 48) * 512, double(MIN_TEMP)), double(MAX_TEMP));
            const int value = parsed(parseTemp, text);
            assert(std::abs(value - exact) <= (format == 'F' ? 1.5 : 0.5));
            assert(value >= previous);
            previous = value;
        }
    }
}

int main() {
    whole_numbers_and_decimals();
    units();
    values_beyond_the_range_are_constrained();
    anything_else_is_refused();
    every_raw_value_round_trips();
    every_hundredth_matches_floating_point();
    std::cout << "Temperature parser: numbers, units, limits, refusals and the full raw range passed\n";
}
