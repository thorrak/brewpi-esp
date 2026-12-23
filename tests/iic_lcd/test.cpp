#include "displays/IicLcd.h"

#include <cassert>
#include <set>

struct NativeBus {} bus;
struct NativeDevice { uint16_t address; };

static uint16_t displayAddress = 0;  // 0 = nothing answers
static bool failAdd = false;
static std::set<NativeDevice *> live;
static unsigned buses = 0, adds = 0, writes = 0;

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *, i2c_master_bus_handle_t *result) {
    ++buses;
    *result = &bus;
    return ESP_OK;
}
esp_err_t i2c_master_probe(i2c_master_bus_handle_t handle, uint16_t address, int) {
    assert(handle == &bus);
    return address == displayAddress ? ESP_OK : ESP_ERR_NOT_FOUND;
}
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t *config,
                                    i2c_master_dev_handle_t *result) {
    ++adds;
    if (failAdd) return ESP_ERR_NO_MEM;  // ESP-IDF leaves *result alone
    *result = new NativeDevice{config->device_address};
    live.insert(*result);
    return ESP_OK;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device) {
    assert(live.erase(device) == 1);
    delete device;
    return ESP_OK;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device, const uint8_t *, size_t, int) {
    assert(live.count(device) == 1);
    assert(device->address == displayAddress);
    ++writes;
    return ESP_OK;
}

static unsigned writesDuringInit(IIClcd &lcd) {
    const unsigned before = writes;
    lcd.init();
    assert(buses == 1);
    return writes - before;
}

int main() {
    IIClcd lcd(0, 20, 4);

    // No display at power-up: nothing is written, and it is picked up later.
    assert(writesDuringInit(lcd) == 0 && live.empty());

    // A failed allocation leaves no handle to write through, and is retried.
    displayAddress = 0x27;
    failAdd = true;
    assert(writesDuringInit(lcd) == 0 && live.empty());
    failAdd = false;
    const unsigned initWrites = writesDuringInit(lcd);
    assert(initWrites > 0 && live.size() == 1 && adds == 2);

    // The main loop re-initialises the display every 180 seconds: a day's worth.
    for (unsigned n = 0; n < 480; ++n)
        assert(writesDuringInit(lcd) == initWrites && live.size() == 1);
    assert(adds == 2);

    // A replacement display at another address takes over the single handle.
    displayAddress = 0x3f;
    assert(writesDuringInit(lcd) == initWrites && live.size() == 1 && adds == 3);

    // Losing the old handle and failing to get a new one must not leave writes
    // going through the released handle.
    displayAddress = 0x27;
    failAdd = true;
    assert(writesDuringInit(lcd) == 0 && live.empty());
    lcd.clear();
    failAdd = false;
    assert(writesDuringInit(lcd) == initWrites && live.size() == 1);
}
