#include <ArduinoJson.h>
#include "TPLinkScanner.h"
#include "TPLinkPlug.h"

#include "Config.h"
#include "EepromStructs.h"
#include "EepromManager.h"

#include <esp_wifi.h>
#include "ESP_BP_WiFi.h"
#include <esp_timer.h>
#include <strings.h>
#include <cstring>


TPLinkScanner tp_link_scanner;

void TPLinkScanner::init() {
    tplink_connector.init_udp();
    tp_link_klap.init();
}


TPLinkPlug* TPLinkScanner::get_tplink_plug(const char *deviceMAC, const char *childID)
{
    for(TPLinkPlug & tp : lTPLinkPlugs) {
        if(strcmp(tp.child_id, childID) == 0 && strcmp(tp.device_mac, deviceMAC) == 0) {
            // Access the object through the iterator
            return &tp;
        }
    }
    return nullptr;
}

TPLinkPlug* TPLinkScanner::get_or_create_tplink_plug(uint32_t ip_addr, const char *deviceMAC, const char *deviceID, const char *childID, const char *alias)
{
    if(!alias)
        alias = "";

    TPLinkPlug *found_tp = get_tplink_plug(deviceMAC, childID);

    if(found_tp) {
        found_tp->ip_addr = ip_addr;
        if(strcmp(alias, found_tp->device_alias) != 0)  // Update the alias if it changed
            snprintf(found_tp->device_alias, 32, "%s", alias);
        if(deviceID && strcmp(deviceID, found_tp->device_id) != 0)
            snprintf(found_tp->device_id, 41, "%s", deviceID);
        return found_tp;
    }

    // No matching device was found
    TPLinkPlug newTPLinkPlug(ip_addr, deviceMAC, deviceID, childID, alias, &tplink_connector);
    lTPLinkPlugs.push_front(newTPLinkPlug);

    return get_tplink_plug(deviceMAC, childID);  // We specifically want to access the object as referenced in the list
}


// Update (creating if necessary) the plug described by status, which was read using the given transport
void TPLinkScanner::apply_status(const TPLinkPlugStatus &status, TPLinkTransport transport) {
    const uint64_t now = (uint64_t)(esp_timer_get_time() / 1000ULL);

    if(transport == TPLinkTransport::KLAP && answers_legacy_protocol(status.mac))
        return;  // Some firmware answers both protocols. Stick with the one that needs no credentials.

    TPLinkPlug *this_plug = get_or_create_tplink_plug(status.ip, status.mac, status.device_id, status.child_id, status.alias);
    if(!this_plug)
        return;

    this_plug->transport = transport;
    this_plug->last_read_on = status.on;  // Update the cached state
    if(transport == TPLinkTransport::LEGACY_XOR)
        this_plug->last_legacy_response_at = now;
}


// Whether the device with the given MAC address has (recently) answered the legacy protocol
bool TPLinkScanner::answers_legacy_protocol(const char *deviceMAC) {
    const uint64_t now = (uint64_t)(esp_timer_get_time() / 1000ULL);

    for(TPLinkPlug & tp : lTPLinkPlugs) {
        if(strcasecmp(tp.device_mac, deviceMAC) == 0 && tp.last_legacy_response_at != 0 &&
           now - tp.last_legacy_response_at < (TPLINK_LEGACY_PREFERRED_FOR * 1000ULL))
            return true;
    }
    return false;
}


void TPLinkScanner::process_udp_incoming() {
    uint32_t udp_ip = 0;
    uint16_t udp_port = 0;
    std::string incoming_packet;

    uint64_t scan_until = (unsigned long)(esp_timer_get_time() / 1000ULL) + (5 * 1000); // Read replies for 5 seconds at most
    while((unsigned long)(esp_timer_get_time() / 1000ULL) < scan_until) {
        if(!tplink_connector.receive_raw(incoming_packet, &udp_ip, &udp_port))
            break; // No data returned

        // Devices answer from the port we sent the discovery request to, which tells us which protocol they speak
        if(udp_port == UDP_TPLINK_AUTH_PORT)
            process_auth_discovery_response(incoming_packet, udp_ip);
        else
            process_legacy_response(TPLinkConnector::decrypt(incoming_packet), udp_ip);
    }

    process_authenticated_devices();
}


// Legacy devices answer discovery with their full state
void TPLinkScanner::process_legacy_response(const std::string &packet, uint32_t udp_ip) {
    // Serial.printf("process_udp_incoming: Received %s from IP address %s\n", incoming_packet.c_str(), udp_ip.toString().c_str());

    JsonDocument json_doc;
    if(deserializeJson(json_doc, packet) != DeserializationError::Ok)
        return;  // Invalid, unable to process

    if(!json_doc["system"].is<JsonObject>() || !json_doc["system"]["get_sysinfo"].is<JsonObject>())
        return;  // This is not a scan response

    tplink_parse_iot_sysinfo(json_doc["system"]["get_sysinfo"], udp_ip, nullptr,
        [](const TPLinkPlugStatus &status, void *scanner) {
            static_cast<TPLinkScanner *>(scanner)->apply_status(status, TPLinkTransport::LEGACY_XOR);
        }, this);
}


// Devices running newer firmware answer discovery with a 16 byte header, followed by JSON describing what they are and
// how to talk to them (but not their state). Actually talking to them takes authentication and several blocking HTTP
// requests, so that is left to the TPLinkKlapManager's worker - which reports back via process_authenticated_devices()
void TPLinkScanner::process_auth_discovery_response(const std::string &packet, uint32_t udp_ip) {
    if(packet.length() <= 16)
        return;

    JsonDocument json_doc;
    if(deserializeJson(json_doc, packet.c_str() + 16, packet.length() - 16) != DeserializationError::Ok)
        return;

    JsonVariantConst result = json_doc["result"];
    if(!result["device_type"].is<const char *>() || !result["mac"].is<const char *>())
        return;  // Invalid, unable to process

    TPLinkAuthDiscovery discovery = {};
    const char *device_type = result["device_type"].as<const char *>();

    // As with legacy devices - for now, we can't handle any Kasa accessories other than plugs/switches
    if(strcmp(device_type, "IOT.SMARTPLUGSWITCH") == 0)
        discovery.protocol = TPLinkProtocol::IOT;
    else if(strcmp(device_type, "SMART.KASAPLUG") == 0 || strcmp(device_type, "SMART.KASASWITCH") == 0)
        discovery.protocol = TPLinkProtocol::SMART;
    else
        return;

    tplink_normalize_mac(result["mac"].as<const char *>(), discovery.mac);
    if(answers_legacy_protocol(discovery.mac))
        return;  // Some firmware answers both protocols. Stick with the one that needs no credentials.

    JsonVariantConst scheme = result["mgt_encrypt_schm"];
    const char *encrypt_type = scheme["encrypt_type"] | "";

    if(strcmp(encrypt_type, "KLAP") == 0 && !(scheme["is_support_https"] | false))
        discovery.encryption = TPLinkEncryption::KLAP;
    else if(strcmp(encrypt_type, "AES") == 0)
        discovery.encryption = TPLinkEncryption::AES;
    else if(strcmp(encrypt_type, "TPAP") == 0)
        discovery.encryption = TPLinkEncryption::TPAP;
    else
        discovery.encryption = TPLinkEncryption::OTHER;

    discovery.ip = udp_ip;
    discovery.http_port = scheme["http_port"] | 80;
    // "IOT" devices used the original hashing scheme unless they say otherwise. "SMART" devices only ever used the newer one.
    discovery.login_v2 = (discovery.protocol == TPLinkProtocol::SMART) || ((scheme["lv"] | 1) >= 2);
    discovery.device_id[0] = '\0';  // The ID reported here isn't the one that commands use. The worker fetches that.
    snprintf(discovery.model, sizeof(discovery.model), "%s", result["device_model"] | "Kasa device");

    tp_link_klap.device_discovered(discovery);
}


// Pick up anything the TPLinkKlapManager's worker has learned about the devices it talks to
void TPLinkScanner::process_authenticated_devices() {
    TPLinkPlugStatus status;

    while(tp_link_klap.next_status(status))
        apply_status(status, TPLinkTransport::KLAP);
}


void TPLinkScanner::send_discover() {
    tplink_connector.discover();
}

void TPLinkScanner::send_refresh() {
#ifdef EXTERN_SENSOR_ACTUATOR_SUPPORT
    DeviceConfig dc;

    // We need to check which devices are assigned, and ensure that they are TPLink Switches
    for (int8_t idx=0; idx<Config::EepromFormat::MAX_DEVICES; idx++) {
        dc = eepromManager.fetchDevice(idx);
        if(dc.deviceHardware == DEVICE_HARDWARE_TPLINK_SWITCH) {
            // Run through plugs that are on, clear the timer, and refresh the timer
            TPLinkPlug *tp = get_tplink_plug(dc.hw.tplink_mac, dc.hw.tplink_child_id);
            if(tp && tp->last_read_on) {
                // Countdown is cleared automatically by set_countdown
                // tp.clear_countdown();
                tp->set_countdown_to_off(TPLINK_SAFETY_TIMEOUT);
            }
        }
    }
#endif
}

void TPLinkScanner::scan_and_refresh() {

    if(!bp_wifi_is_connected())
        return;

    if((unsigned long)(esp_timer_get_time() / 1000ULL) > (last_discover_at + (TPLINK_DISCOVER_EVERY * 1000))) {
        tp_link_scanner.send_discover();
        last_discover_at = (unsigned long)(esp_timer_get_time() / 1000ULL);
    }

    if((unsigned long)(esp_timer_get_time() / 1000ULL) > (last_refresh_at + (TPLINK_SAFETY_TIMEOUT_REFRESH * 1000))) {
        tp_link_scanner.send_refresh();
        last_refresh_at = (unsigned long)(esp_timer_get_time() / 1000ULL);
    }

    tp_link_scanner.process_udp_incoming();  // Also picks up updates from devices which we talk to over KLAP
}
