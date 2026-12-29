#pragma once
// The parts of the ESP-IDF 5 I2C master driver that the LCD driver uses. As in
// ESP-IDF, every successful add allocates a handle that only a remove releases,
// and adding an address that is already on the bus is not an error.
#include <cstddef>
#include <cstdint>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0, ESP_ERR_NO_MEM = 0x101, ESP_ERR_NOT_FOUND = 0x105;

using i2c_master_bus_handle_t = struct NativeBus *;
using i2c_master_dev_handle_t = struct NativeDevice *;
enum gpio_num_t : int {};
enum { I2C_NUM_0, I2C_CLK_SRC_DEFAULT, I2C_ADDR_BIT_LEN_7 };

struct i2c_master_bus_config_t {
    int i2c_port;
    gpio_num_t sda_io_num, scl_io_num;
    int clk_source;
    uint8_t glitch_ignore_cnt;
    struct { bool enable_internal_pullup; } flags;
};
struct i2c_device_config_t {
    int dev_addr_length;
    uint16_t device_address;
    uint32_t scl_speed_hz;
};

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *, i2c_master_bus_handle_t *);
esp_err_t i2c_master_probe(i2c_master_bus_handle_t, uint16_t address, int timeout_ms);
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t *, i2c_master_dev_handle_t *);
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t);
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t, const uint8_t *, size_t, int timeout_ms);
