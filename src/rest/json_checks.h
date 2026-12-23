#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ArduinoJson.h>

/**
 * \brief Check that text is a plain number like "-1.5", or with allow_unit also "68.00 F" or "20.00 C"
 *
 * The converters in TemperatureFormats turn anything else into some number, mostly 0.
 */
inline bool is_decimal(const char *text, bool allow_unit) {
    const char *end = text;
    if (*end == '-') end++;
    size_t digits = 0;
    for (bool point = false; isdigit((unsigned char)*end) || (*end == '.' && !point); end++) {
        if (*end == '.') point = true;
        else digits++;
    }
    if (digits == 0 || end - text > 18)  // stringToTemp() has room for 18 characters
        return false;
    return *end == '\0' || (allow_unit && (strcmp(end, " F") == 0 || strcmp(end, " C") == 0));
}

/**
 * \brief Check that a JSON value is a finite number, or text that holds one
 */
inline bool is_number(JsonVariantConst value, bool allow_unit) {
    if (value.is<const char *>())
        return is_decimal(value.as<const char *>(), allow_unit);
    return value.is<float>() && std::isfinite(value.as<float>());
}
