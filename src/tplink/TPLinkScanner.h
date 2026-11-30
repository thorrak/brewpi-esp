#ifndef TPLINK_KASA_TPLINKSCANNER_H
#define TPLINK_KASA_TPLINKSCANNER_H

#include <list>
#include <stdint.h>
#include "TPLinkPlug.h"
#include "TPLinkConnector.h"
#include "TPLinkKlapManager.h"


#define TPLINK_DISCOVER_EVERY           30  // How frequently to send discovery packets (in seconds)
#define TPLINK_SAFETY_TIMEOUT_REFRESH   20  // How frequently to refresh the "safety" off countdown (in seconds)
#define TPLINK_SAFETY_TIMEOUT           (TPLINK_SAFETY_TIMEOUT_REFRESH * 3 + 5)  // How long to set the "safety" off countdown to turn the device off after
#define TPLINK_LEGACY_PREFERRED_FOR     (TPLINK_DISCOVER_EVERY * 3)  // How long after a device last answered the legacy protocol we keep using it (in seconds)

class TPLinkScanner {

public:
    TPLinkConnector tplink_connector;

    // Device Lists
    std::list<TPLinkPlug> lTPLinkPlugs;

    TPLinkPlug* get_tplink_plug(const char *deviceMAC, const char *childID);
    TPLinkPlug* get_or_create_tplink_plug(uint32_t ip_addr, const char *deviceMAC, const char *deviceID, const char *childID, const char *alias);

    void init();
    void process_udp_incoming();
    void process_authenticated_devices();
    void send_discover();
    void send_refresh();

    void scan_and_refresh();

    uint64_t last_discover_at=0;
    uint64_t last_refresh_at=0;

private:
    void process_legacy_response(const std::string &packet, uint32_t udp_ip);
    void process_auth_discovery_response(const std::string &packet, uint32_t udp_ip);
    void apply_status(const TPLinkPlugStatus &status, TPLinkTransport transport);
    bool answers_legacy_protocol(const char *deviceMAC);
};

extern TPLinkScanner tp_link_scanner;

#endif //TPLINK_KASA_TPLINKSCANNER_H
