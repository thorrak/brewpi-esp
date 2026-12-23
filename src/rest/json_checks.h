#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ArduinoJson.h>

/**
 * \brief Check that text is a plain number like "-1.5"
 */
inline bool is_decimal(const char *text) {
    const char *end = text;
    if (*end == '-' || *end == '+') end++;
    size_t digits = 0;
    for (bool point = false; isdigit((unsigned char)*end) || (*end == '.' && !point); end++) {
        if (*end == '.') point = true;
        else digits++;
    }
    return digits != 0 && *end == '\0';
}

/**
 * \brief Check that a JSON value is a finite number, or text that holds one
 */
inline bool is_number(JsonVariantConst value) {
    if (value.is<const char *>())
        return is_decimal(value.as<const char *>());
    return value.is<float>() && std::isfinite(value.as<float>());
}
