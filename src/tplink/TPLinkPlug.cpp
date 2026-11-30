#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "TPLinkPlug.h"
#include "TPLinkKlapManager.h"
#include <cstring>
#include <string>


TPLinkPlug::TPLinkPlug(uint32_t ip, const char * deviceMAC, const char * deviceID, const char * childID, TPLinkConnector* tplink_conn) {
    snprintf(device_mac, 18, "%s", deviceMAC);
    snprintf(device_id, 41, "%s", deviceID);
    snprintf(child_id, 3, "%s", childID);

    ip_addr = ip;
    tp_link_connector = tplink_conn;
    last_read_on = false;
}


TPLinkPlug::TPLinkPlug(uint32_t ip, const char * deviceMAC, const char * deviceID, const char * childID, const char * devAlias, TPLinkConnector* tplink_conn) {
    snprintf(device_mac, 18, "%s", deviceMAC);
    snprintf(device_id, 41, "%s", deviceID);
    snprintf(device_alias, 32, "%s", devAlias);
    snprintf(child_id, 3, "%s", childID);


    ip_addr = ip;
    tp_link_connector = tplink_conn;
    last_read_on = false;
}


// Wrap the given module/command in the JSON required to address this plug (or
// this specific outlet, for multi-outlet devices) using the legacy protocol
std::string TPLinkPlug::build_command(const char *body) {
    return tplink_iot_command(device_id, child_id, body);
}


bool TPLinkPlug::set_on() {
    if(transport == TPLinkTransport::KLAP)
        tp_link_klap.set_relay(device_mac, child_id, true);
    else
        send_payload(build_command("\"system\":{\"set_relay_state\":{\"state\":1}}"), false);

    last_read_on = true;  // Update the cache to assume that we processed successfully. If we didn't, the next status update will correct it.
    return true;
}


bool TPLinkPlug::set_off() {
    if(transport == TPLinkTransport::KLAP)
        tp_link_klap.set_relay(device_mac, child_id, false);
    else
        send_payload(build_command("\"system\":{\"set_relay_state\":{\"state\":0}}"), false);

    last_read_on = false;  // Update the cache to assume that we processed successfully. If we didn't, the next status update will correct it.
    return true;
}


void TPLinkPlug::get_countdown() {
    if(transport == TPLinkTransport::KLAP)
        return;  // Nothing listens for the response (for either transport), so don't tie up the worker asking

    send_payload(build_command("\"count_down\":{\"get_rules\":null}"), false);
}

void TPLinkPlug::set_countdown(uint8_t act, uint16_t secs) {
    if(transport == TPLinkTransport::KLAP) {
        // The worker clears any existing countdown as part of setting the new one
        tp_link_klap.set_countdown(device_mac, child_id, act != 0, secs);
        return;
    }

    char body[128];
    snprintf(body, sizeof(body), "\"count_down\":{\"add_rule\":{\"enable\":1,\"delay\":%d,\"act\":%d,\"name\":\"take action\"}}", secs, act);

    // Before we send the command to set a new countdown, clear any countdown that may already exist
    clear_countdown();
    vTaskDelay(pdMS_TO_TICKS(50));

    send_payload(build_command(body), false);
}

void TPLinkPlug::set_countdown_to_off(uint16_t secs) {
    set_countdown(0, secs);
}

void TPLinkPlug::set_countdown_to_on(uint16_t secs) {
    set_countdown(1, secs);
}

void TPLinkPlug::clear_countdown() {
    if(transport == TPLinkTransport::KLAP) {
        tp_link_klap.clear_countdown(device_mac, child_id);
        return;
    }

    send_payload(build_command("\"count_down\":{\"delete_all_rules\":null}"), false);
}
