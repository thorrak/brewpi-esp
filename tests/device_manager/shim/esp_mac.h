#pragma once
inline int esp_efuse_mac_get_default(uint8_t* mac) { std::memset(mac, 0, 6); return 0; }
