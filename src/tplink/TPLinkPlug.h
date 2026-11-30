#ifndef TPLINK_KASA_TPLINKPLUG_H
#define TPLINK_KASA_TPLINKPLUG_H

#include <stdint.h>
#include <string>
#include "TPLinkDevice.h"


// How we talk to a given plug
enum class TPLinkTransport : uint8_t {
    LEGACY_XOR = 0, // Original protocol: unauthenticated, "XOR" obfuscated commands over UDP port 9999
    KLAP = 1        // Newer firmware: authenticated & encrypted commands over HTTP (see TPLinkKlapManager)
};

class TPLinkPlug : public TPLinkDevice {

public:
    TPLinkPlug(uint32_t ip, const char * deviceMAC, const char * deviceID, const char * childID, TPLinkConnector* tplink_conn);
    TPLinkPlug(uint32_t ip, const char * deviceMAC, const char * deviceID, const char * childID, const char * devAlias, TPLinkConnector* tplink_conn);

    bool last_read_on;

    bool set_on();
    bool set_off();

    void get_countdown();
    void set_countdown(uint8_t act, uint16_t secs);
    void set_countdown_to_off(uint16_t secs);
    void set_countdown_to_on(uint16_t secs);
    void clear_countdown();

    char child_id[3];

    TPLinkTransport transport = TPLinkTransport::LEGACY_XOR;
    uint64_t last_legacy_response_at = 0;  // When (in ms since boot) this plug last answered the legacy protocol

private:
    std::string build_command(const char *body);

};


#endif //TPLINK_KASA_TPLINKPLUG_H
