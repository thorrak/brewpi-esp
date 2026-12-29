#pragma once
#include <list>
struct TPLinkPlug {
    char device_mac[18];
    char child_id[3];
    char device_alias[33];
    bool last_read_on = false;
    unsigned switched_on = 0, switched_off = 0;
    bool set_on() { ++switched_on; return last_read_on = true; }
    bool set_off() { ++switched_off; last_read_on = false; return true; }
};
struct HostTPLinkScanner {
    std::list<TPLinkPlug> lTPLinkPlugs;
    TPLinkPlug* get_tplink_plug(const char* mac, const char* child) {
        for (auto& plug : lTPLinkPlugs)
            if (!std::strcmp(plug.device_mac, mac) && !std::strcmp(plug.child_id, child)) return &plug;
        return nullptr;
    }
};
inline HostTPLinkScanner tp_link_scanner;
