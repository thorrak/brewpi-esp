#pragma once
#include <string>
class NimBLEAddress {
public:
    NimBLEAddress() = default;
    NimBLEAddress(const std::string& address, uint8_t type) : text(address), kind(type) {}
    bool operator==(const NimBLEAddress& other) const { return text == other.text && kind == other.kind; }
    bool operator!=(const NimBLEAddress& other) const { return !(*this == other); }
    std::string toString() const { return text; }

private:
    std::string text;
    uint8_t kind = 0;
};
