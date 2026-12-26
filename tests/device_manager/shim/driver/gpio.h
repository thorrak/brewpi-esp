#pragma once
#include <vector>

enum gpio_num_t : int {};
enum gpio_mode_t { GPIO_MODE_INPUT, GPIO_MODE_OUTPUT };
enum gpio_pull_mode_t { GPIO_PULLUP_ONLY };

namespace Host {
struct PinWrite { int pin; int level; };
inline std::vector<PinWrite> pin_writes;
inline int levels[64] = {};
inline void (*on_pin_write)(int pin) = nullptr;
}
inline int gpio_set_level(gpio_num_t pin, uint32_t level) {
    Host::levels[pin] = level;
    Host::pin_writes.push_back({pin, int(level)});
    if (Host::on_pin_write) Host::on_pin_write(pin);
    return 0;
}
inline int gpio_get_level(gpio_num_t pin) { return Host::levels[pin]; }
inline int gpio_set_direction(gpio_num_t, gpio_mode_t) { return 0; }
inline int gpio_set_pull_mode(gpio_num_t, gpio_pull_mode_t) { return 0; }
