#pragma once

enum DeviceHardware { DEVICE_HARDWARE_NONE, DEVICE_HARDWARE_TPLINK_SWITCH };

struct DeviceConfig {
    DeviceHardware deviceHardware = DEVICE_HARDWARE_NONE;
    struct {
        char tplink_mac[18] = "";
        char tplink_child_id[3] = "";
    } hw;
};
