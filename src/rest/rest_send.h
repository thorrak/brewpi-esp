#pragma once

#include "ESP_BP_WiFi.h"
#include <esp_http_client.h>

#include <freertos/FreeRTOS.h>
#include <esp_timer.h>
#include <string>
#include <ArduinoJson.hpp>

#include "http_response.h"


#define FULL_CONFIG_PUSH_DELAY      (5 * 60)        // 5 minute delay on pushing a "full config" to the endpoint
// TODO - Make LCD_PUSH_DELAY configurable
#define LCD_PUSH_DELAY              (25)            // 25 second delay on pushing LCD data to the endpoint
#define REGISTER_DEVICE_DELAY   LCD_PUSH_DELAY      // 30 second delay on reattempting if unregistered
#define RETRY_DELAY_MIN             (5)             // Seconds to wait after a first failure. Doubles with each one after that...
#define RETRY_DELAY_MAX             LCD_PUSH_DELAY  // ...up to this


namespace UpstreamAPIEndpoints {
    constexpr auto fullConfig = "/api/brewpi/device/fullconfig/";
    constexpr auto registerDevice = "/api/brewpi/device/register/";
    constexpr auto status = "/api/brewpi/device/status/";
    constexpr auto messages = "/api/brewpi/device/messages/";
}; // namespace UpstreamAPIEndpoints

/**
 * \brief Strings used for JSON keys
 * \see restMessages
 */
namespace RestMessagesKeys {
constexpr auto messages = "messages";
constexpr auto updated_cs = "updated_cs";
constexpr auto updated_cc = "updated_cc";
constexpr auto updated_mt = "updated_mt";
constexpr auto updated_es = "updated_es";
constexpr auto updated_devices = "updated_devices";
constexpr auto default_cc = "default_cc";
constexpr auto default_cs = "default_cs";
constexpr auto reset_eeprom = "reset_eeprom";
constexpr auto reset_connection = "reset_connection";
constexpr auto restart_device = "restart_device";
constexpr auto refresh_config = "refresh_config";
}; // namespace RestMessagesKeys


enum class sendResult {
    success,
    failure,
    retry
};

class restMessages
{
public:
    bool updated_cs = false;
    bool updated_cc = false;
    bool updated_mt = false;
    bool updated_es = false;
    bool updated_devices = false;
    bool default_cc = false;
    bool default_cs = false;
    bool reset_eeprom = false;
    bool reset_connection = false;
    bool restart_device = false;
    bool refresh_config = false;

    bool requires_processing() {
        return updated_cs || updated_cc || updated_mt || updated_es || updated_devices || default_cc || default_cs || reset_eeprom || reset_connection || restart_device || refresh_config;
    }

};

/**
 * \brief Spaces out attempts at something that keeps failing
 */
class RetryBackoff
{
    uint32_t failed_at_ms = 0;
    uint32_t delay_ms = 0;  // 0 if the last attempt worked

public:
    // The subtraction stays right when the millisecond counter rolls over
    bool waiting(uint32_t now_ms) const { return delay_ms != 0 && now_ms - failed_at_ms < delay_ms; }
    void succeeded() { delay_ms = 0; }
    void failed(uint32_t now_ms) {
        failed_at_ms = now_ms;
        delay_ms = delay_ms == 0 ? RETRY_DELAY_MIN * 1000 : delay_ms * 2;
        if (delay_ms > RETRY_DELAY_MAX * 1000) delay_ms = RETRY_DELAY_MAX * 1000;
    }
};

class restHandler
{
    enum class httpMethod {
        HTTP_PUT,
        HTTP_POST,
        HTTP_PATCH,
        HTTP_GET,
        HTTP_DELETE
    };

    constexpr const char* httpMethodToString(httpMethod method) {
        switch (method) {
            case httpMethod::HTTP_PUT:
                return "PUT";
            case httpMethod::HTTP_POST:
                return "POST";
            case httpMethod::HTTP_PATCH:
                return "PATCH";
            case httpMethod::HTTP_DELETE:
                return "DELETE";
            case httpMethod::HTTP_GET:
            default:
                return "GET";
        }
    }
public:

    restHandler();
    void init();
    bool configured_for_fermentrack_rest();
    void process();

    // Force-send flags — set to trigger an immediate send on the next process() cycle
    // Used by http_server.cpp (registration) and internally (mode/setpoint changes)
    bool force_status_send = false;
    bool force_full_config_send = false;
    bool force_register_attempt = false;

    char pendingDeviceName[64];  // Temporary storage for device name during registration


private:

    // Timing — millis timestamps of last action
    uint32_t last_status_send_ms = 0;
    uint32_t last_full_config_send_ms = 0;
    uint32_t last_register_attempt_ms = 0;

    bool status_send_due();
    bool full_config_send_due();
    bool register_attempt_due();

    // Failed requests. Each kind waits on its own, so one that keeps failing does not hold up the others.
    RetryBackoff message_fetch_retry;
    RetryBackoff ack_retry;
    RetryBackoff config_fetch_retry;
    RetryBackoff full_config_send_retry;
    // No reply at all. An attempt then stops temperature control until it times out, so everything but the status push waits.
    RetryBackoff server_retry;
    bool server_replied = true;  // Whether the last request got a reply, even a bad one
    void record_reply();
    void record_attempt(RetryBackoff &retry, bool successful);

    // Message state
    bool messages_pending_on_server = false;
    bool needs_config_fetch = false;
    bool prefetch_messages_done = false;

    // Fermentrack's changes are applied in this order: extended settings, minimum times, mode. The mode gets here first,
    // so it waits for the others. '\0' if there is none.
    char waiting_mode = '\0';
    std::string waiting_setpoint;
    bool mode_must_wait() const { return messages_pending_on_server || messages.updated_es || messages.updated_mt; }
    void apply_mode(char mode, const char *setpoint);

    // Core operations (each does at most one HTTP call)
    bool send_full_config();
    bool register_device();
    bool send_status();
    bool get_messages(bool override);
    bool set_message_processed(const char* message_type_key);

    // Message processing — split into local apply + one-at-a-time HTTP acks
    restMessages messages;
    restMessages pending_acks;
    bool acks_follow_config = false;  // Whether the updates waiting for an ack were applied, not cancelled by a reset
    void apply_pending_messages();
    bool perform_next_action();
    bool ack_next_pending_message();
    bool reset_eeprom();
    bool reset_connection();
    bool restart_device();
    bool default_cs();
    bool default_cc();
    bool fetch_and_apply_config();
    void load_devices_from_array(JsonArray &root);

    bool get_url(char *url, size_t size, const char *path);
    bool get_url(char *url, size_t size, const char *path, const char *device_id, const char *api_key);
    sendResult send_json_str(std::string &payload, const char *url, httpMethod method);
    sendResult send_json_str(std::string &payload, const char *url, HttpResponse &response, httpMethod method);
    void get_useragent(char *ua, size_t size);

};


extern restHandler rest_handler;


