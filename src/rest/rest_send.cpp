#include <ArduinoJson.h>
#include <string>
#include <ctime>

#include <thorlog.h>
#include <thorlog_espidf.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_timer.h>

#include "rest_send.h"
#include "http_server.h"
#include "Version.h"
#include "Config.h"
#include "getGuid.h"
#include "EepromManager.h"
#include "TempControl.h"
#include "DeviceManager.h"
#include "JsonMessages.h"
#include "JsonKeys.h"
#include "SettingLoader.h"

#ifdef HAS_BLUETOOTH
#include "wireless/BTScanner.h"
#endif


static esp_err_t http_event_handler(esp_http_client_event_t *evt) {
    HttpResponse *response = (HttpResponse *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_HEADERS_SENT) {
        response->clear();  // A redirect sends a second request. Only the last reply counts.
    } else if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (strcasecmp(evt->header_key, "Transfer-Encoding") == 0)
            response->set_chunked();
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        response->append(evt->data, evt->data_len, esp_http_client_get_content_length(evt->client));
    }
    return ESP_OK;
}

/**
 * \brief Check whether the end of the connection is the only sign that the reply is over
 *
 * The server then gave neither a length nor chunks. esp_http_client reads such a reply to its end, but takes it for a
 * chunked one and reports ESP_ERR_HTTP_INCOMPLETE_DATA. Any such reply looks complete. Those that matter are JSON
 * objects, which cannot be read without their end.
 */
static bool ends_with_connection(esp_http_client_handle_t client, const HttpResponse &response) {
    return !response.chunked() && esp_http_client_get_content_length(client) < 0;
}

restHandler rest_handler; // Global data sender


static uint32_t rest_millis() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}


restHandler::restHandler() {
    messages_pending_on_server = false;
    needs_config_fetch = false;
    prefetch_messages_done = false;
    pendingDeviceName[0] = '\0';
}

void restHandler::init()
{
    // Set initial timestamps so first sends are staggered:
    //   register: ~5s, full config: ~15s, status: ~25s
    uint32_t now = rest_millis();
    last_register_attempt_ms = now - (REGISTER_DEVICE_DELAY * 1000) + 5000;
    last_full_config_send_ms = now - (FULL_CONFIG_PUSH_DELAY * 1000) + 15000;
    last_status_send_ms = now;
}


bool restHandler::status_send_due() {
    if (force_status_send) return true;
    return (rest_millis() - last_status_send_ms >= LCD_PUSH_DELAY * 1000);
}

bool restHandler::full_config_send_due() {
    if (force_full_config_send) return true;
    return (rest_millis() - last_full_config_send_ms >= FULL_CONFIG_PUSH_DELAY * 1000);
}

bool restHandler::register_attempt_due() {
    if (force_register_attempt) return true;
    return (rest_millis() - last_register_attempt_ms >= REGISTER_DEVICE_DELAY * 1000);
}


void restHandler::get_useragent(char *ua, size_t size) {
    snprintf(ua, size,
        "brewpi-esp/%s (commit %s)",
        FIRMWARE_REVISION,
        Config::Version::git_tag
    );
}


void restHandler::record_reply() {
    if (server_replied)
        server_retry.succeeded();
    else
        server_retry.failed(rest_millis());
}

void restHandler::record_attempt(RetryBackoff &retry, bool successful) {
    if (successful)
        retry.succeeded();
    else
        retry.failed(rest_millis());
    record_reply();
}


void restHandler::process() {
    if (!configured_for_fermentrack_rest())
        return;

    // Always apply locally-pending messages (no HTTP, just local processing + queue acks)
    if (messages.requires_processing()) {
        apply_pending_messages();
    }

    // The messages were read, and any extended settings and minimum times among them were applied
    if (waiting_mode != '\0' && !mode_must_wait()) {
        apply_mode(waiting_mode, waiting_setpoint.c_str());
        waiting_mode = '\0';
    }

    // P1: Device registration (must happen before anything else)
    if (!upstreamSettings.isRegistered() && register_attempt_due()) {
        register_device();
        return;
    }

    // Everything below requires registration
    if (!upstreamSettings.isRegistered())
        return;

    // P2: Status sends — highest data priority, most frequent
    if (status_send_due()) {
        send_status();
        // A failed push does not add to the wait below. If only status pushes fail, the rest must still get a turn.
        if (server_replied)
            server_retry.succeeded();
        return;
    }

    if (server_retry.waiting(rest_millis()))
        return;

    // P3: Fetch messages from server (when status response indicated messages exist)
    // After a failed ack this waits for the next try, so that an update is fetched right before it is acked.
    if (messages_pending_on_server && !message_fetch_retry.waiting(rest_millis()) && !ack_retry.waiting(rest_millis())) {
        record_attempt(message_fetch_retry, get_messages(false));
        return;
    }

    // P4: Acknowledge messages, processed or about to be — one HTTP PATCH per call
    // If a mode waits for the config, then that goes first. A restart would lose the mode, and a reset must have the last word.
    const bool mode_needs_config = waiting_mode != '\0' && needs_config_fetch && !config_fetch_retry.waiting(rest_millis());
    if (!mode_needs_config && !ack_retry.waiting(rest_millis()) && (perform_next_action() || ack_next_pending_message())) {
        return;
    }

    // P5: Fetch updated config from server (triggered by updated_cs/cc/mt/devices messages)
    if (needs_config_fetch && !config_fetch_retry.waiting(rest_millis())) {
        record_attempt(config_fetch_retry, fetch_and_apply_config());
        return;
    }

    // P6: Full config send (fetch messages first on one call, send on the next)
    // Not while an update may be waiting on the server, because this overwrites it with the values in use here.
    if (full_config_send_due() && !full_config_send_retry.waiting(rest_millis()) && !messages_pending_on_server && !needs_config_fetch) {
        if (!prefetch_messages_done) {
            record_attempt(message_fetch_retry, get_messages(true));
            prefetch_messages_done = true;
            return;
        }
        const bool has_changes = force_full_config_send;
        const bool sent = send_full_config();
        // Until a change arrives, Fermentrack could send back the old settings. A regular push can wait for the next one,
        // since trying again during an outage takes time away from temperature control.
        if (!sent && has_changes)
            force_full_config_send = true;
        record_attempt(full_config_send_retry, sent);
        prefetch_messages_done = false;
        return;
    }
}

sendResult restHandler::send_json_str(std::string &payload, const char *url, httpMethod method) {
    HttpResponse response;
    return send_json_str(payload, url, response, method);
}

sendResult restHandler::send_json_str(std::string &payload, const char *url, HttpResponse &response, httpMethod method) {
    char userAgent[128];
    sendResult result;

    server_replied = false;

    if (!bp_wifi_is_connected()) {
        Log.warning("send_json_str: Wifi not connected, skipping send.\r\n");
        return sendResult::retry;
    }

    get_useragent(userAgent, sizeof(userAgent));

    Log.info("send_json_str: Sending %s to %s\r\n", payload.c_str(), url);

    vTaskDelay(pdMS_TO_TICKS(1));  // Yield before we lock up the radio

    // Map our internal httpMethod enum to esp_http_client method
    esp_http_client_method_t esp_method;
    switch (method) {
        case httpMethod::HTTP_PUT:    esp_method = HTTP_METHOD_PUT;    break;
        case httpMethod::HTTP_POST:   esp_method = HTTP_METHOD_POST;   break;
        case httpMethod::HTTP_PATCH:  esp_method = HTTP_METHOD_PATCH;  break;
        case httpMethod::HTTP_DELETE: esp_method = HTTP_METHOD_DELETE; break;
        case httpMethod::HTTP_GET:
        default:                      esp_method = HTTP_METHOD_GET;    break;
    }

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = esp_method;
    config.event_handler = http_event_handler;
    config.user_data = &response;
    config.timeout_ms = 6000;
    config.disable_auto_redirect = false;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr) {
        Log.error("send_json_str: Unable to create esp_http_client\r\n");
        return sendResult::failure;
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "User-Agent", userAgent);

    if (esp_method != HTTP_METHOD_GET && !payload.empty()) {
        esp_http_client_set_post_field(client, payload.c_str(), payload.length());
    }

    esp_err_t err = esp_http_client_perform(client);

    if (err == ESP_OK || (err == ESP_ERR_HTTP_INCOMPLETE_DATA && ends_with_connection(client, response))) {
        server_replied = true;
        int status_code = esp_http_client_get_status_code(client);

        if (response.dropped()) {
            Log.error("send_json_str: No room for the reply, or it is over %d bytes\r\n", (int)HttpResponse::MAX_SIZE);
            result = sendResult::failure;
        } else if (status_code != 204 && !ends_with_connection(client, response) &&
                   !esp_http_client_is_complete_data_received(client)) {
            Log.error("send_json_str: The reply was cut off\r\n");
            response.clear();
            result = sendResult::failure;
        } else if (status_code < 200 || status_code > 204) {
            Log.error("send_json_str: Send failed (%d). Response:\r\n%s\r\n",
                status_code, response.c_str());
            result = sendResult::failure;
        } else {
            Log.info("send_json_str: success!\r\n");
            result = sendResult::success;
        }
    } else {
        Log.error("send_json_str: HTTP request failed: %s\r\n", esp_err_to_name(err));
        response.clear();
        result = sendResult::failure;
    }

    esp_http_client_cleanup(client);

    return result;
}


bool restHandler::get_url(char *url, size_t size, const char *path) {
    if(strlen(upstreamSettings.upstreamHost) <= 3) {
        Log.error("get_url: No upstream host configured, should skip send.\r\n");
        return false;
    } else if(upstreamSettings.upstreamPort == 0) {
        Log.error("get_url: No upstream port configured, should skip send.\r\n");
        return false;
    }

    if(upstreamSettings.upstreamPort == 80) {
        snprintf(url, size, "http://%s%s", upstreamSettings.upstreamHost, path);
    } else {
        snprintf(url, size, "http://%s:%d%s", upstreamSettings.upstreamHost, upstreamSettings.upstreamPort, path);
    }
    return true;
}

bool restHandler::get_url(char *url, size_t size, const char *path, const char *device_id, const char *api_key) {
    // Used when we need to send the device ID and API key as part of the URL (HTTP_GET)
    if(!get_url(url, size, path))
        return false;
    
    // Ensure the buffer is large enough for the base URL plus the additional parameters
    size_t base_url_length = strlen(url);
    if (base_url_length + strlen(UpstreamSettingsKeys::deviceID) + strlen(device_id) + strlen(UpstreamSettingsKeys::apiKey) + strlen(api_key) + 10 > size) {
        // Handle error: buffer not large enough
        return false;
    }

    // Use a temporary buffer to format the URL with parameters
    char temp_url[size];
    snprintf(temp_url, size, "%s?%s=%s&%s=%s", url, UpstreamSettingsKeys::deviceID, device_id, UpstreamSettingsKeys::apiKey, api_key);
    
    // Copy the formatted URL back into the original buffer
    strncpy(url, temp_url, size);

    return true;
}


bool restHandler::send_full_config() {
    char url[256] = "";
    std::string payload;

    last_full_config_send_ms = rest_millis();
    force_full_config_send = false;  // Before reading the settings, so that a change made while sending is sent as well

    if(!upstreamSettings.isRegistered())
        return false;
    if(!get_url(url, sizeof(url), UpstreamAPIEndpoints::fullConfig))
        return false;

    {
        JsonDocument doc;
        JsonDocument devices;
        JsonDocument cs;
        JsonDocument cc;
        JsonDocument cv;
        JsonDocument es;
        JsonDocument mt;

        tempControl.getControlSettingsDoc(cs);
        tempControl.getControlConstantsDoc(cc);
        tempControl.getControlVariablesDoc(cv);
        extendedSettings.toJson(es);
        minTimes.toJson(mt);

        EnumerateHardware spec;
        spec.values = 0;  // Change if we want to poll values here as well
        deviceManager.enumerateHardware(devices, spec);

        doc["cs"] = cs.as<JsonObject>();
        doc["cc"] = cc.as<JsonObject>();
        doc["cv"] = cv.as<JsonObject>();
        doc["es"] = es.as<JsonObject>();
        doc["mt"] = mt.as<JsonObject>();
        doc["devices"] = devices.as<JsonArray>();
        doc["uptime"] = esp_timer_get_time();

        doc[UpstreamSettingsKeys::deviceID] = upstreamSettings.deviceID;
        doc[UpstreamSettingsKeys::apiKey] = upstreamSettings.apiKey;

        doc[UpstreamSettingsKeys::firmwareRelease] = Config::Version::release;
        doc[UpstreamSettingsKeys::firmwareRevision] = Config::Version::git_rev;
        doc[UpstreamSettingsKeys::firmwareTag] = Config::Version::git_tag;
        doc[UpstreamSettingsKeys::firmwareVersion] = FIRMWARE_REVISION;

        // The TFT settings are reported by every build, but do nothing on an LCD
#ifdef BREWPI_TFT
        doc[UpstreamSettingsKeys::displayType] = "tft";
#else
        doc[UpstreamSettingsKeys::displayType] = "lcd";
#endif

        // Serialize the JSON document
        serializeJson(doc, payload);
    }
    
    return send_json_str(payload, url, httpMethod::HTTP_PUT) == sendResult::success;
}

bool restHandler::configured_for_fermentrack_rest() {
    if(upstreamSettings.isRegistered())
        return true;  // If we're registered, we're obviously configured
    if(strlen(upstreamSettings.username) == 0 && strlen(upstreamSettings.apiKey) == 0)
        return false; 
    if(strlen(upstreamSettings.upstreamHost) <= 3 || upstreamSettings.upstreamPort == 0)
        return false;

    return true;  // We have a username/apiKey and a valid host/port, but aren't registered yet. Clearly the user wants to use fermentrack_rest
}


bool restHandler::register_device() {
    char url[256] = "";
    std::string payload;
    HttpResponse response;

    last_register_attempt_ms = rest_millis();
    force_register_attempt = false;

    // If we've already registered or are missing critical information necessary to register, skip this attempt
    if(upstreamSettings.isRegistered() || (strlen(upstreamSettings.username) == 0 && strlen(upstreamSettings.apiKey) == 0))
        return false;
    if(!get_url(url, sizeof(url), UpstreamAPIEndpoints::registerDevice))
        return false;   // Skip send if the URL is not set

    {
        JsonDocument doc;

        char guid[20];
        getGuid(guid);

        char hw_str[2];
        hw_str[0] = BREWPI_BOARD;
        hw_str[1] = '\0';

        doc["guid"] = guid;
        if(strlen(upstreamSettings.username) > 0)
            doc[UpstreamSettingsKeys::username] = upstreamSettings.username;
        else
            doc[UpstreamSettingsKeys::apiKey] = upstreamSettings.apiKey;
        doc["hardware"] = hw_str;
        doc["version"] = FIRMWARE_REVISION;
        if(strlen(pendingDeviceName) > 0)
            doc[UpstreamSettingsKeys::deviceName] = pendingDeviceName;

        // Serialize the JSON document
        serializeJson(doc, payload);
    }

    sendResult result = send_json_str(payload, url, response, httpMethod::HTTP_PUT);

    {
        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, response.c_str(), response.size());

        // response = {'success': True, 
        // 'message': 'Device registered', 
        // 'msg_code': 0, 
        // 'deviceID': device.id, 
        // 'apiKey': device.api_key, 
        // 'created': created}
        // A refusal comes with an HTTP error, 'success': False, and the reason in 'msg_code'
        const char *deviceID = doc[UpstreamSettingsKeys::deviceID] | "";
        const char *apiKey = doc[UpstreamSettingsKeys::apiKey] | "";
        const int msg_code = doc["msg_code"] | 0;

        if(result == sendResult::success && !error && (doc["success"] | false) &&
           deviceID[0] != '\0' && strlen(deviceID) < sizeof(upstreamSettings.deviceID) &&
           apiKey[0] != '\0' && strlen(apiKey) < sizeof(upstreamSettings.apiKey)) {
            // We successfully set the device ID & API key
            upstreamSettings.upstreamRegistrationError = UpstreamSettings::upstreamRegErrorT::NO_ERROR;
            strlcpy(upstreamSettings.deviceID, deviceID, sizeof(upstreamSettings.deviceID));
            strlcpy(upstreamSettings.apiKey, apiKey, sizeof(upstreamSettings.apiKey));
            upstreamSettings.username[0] = '\0';  // Clear the username since we now have the apiKey
            pendingDeviceName[0] = '\0';  // Clear the pending device name

            // Whatever is still waiting was for the previous registration, which can be on another server
            messages = restMessages();
            pending_acks = restMessages();
            messages_pending_on_server = false;
            needs_config_fetch = false;

            // Store the updated settings
            upstreamSettings.storeToFilesystem(); 

            // Also, trigger sends
            force_status_send = true;
            force_full_config_send = true;
        } else if(!error && doc["success"].is<bool>() && !doc["success"].as<bool>() &&
                  msg_code > (int) UpstreamSettings::upstreamRegErrorT::NO_ERROR &&
                  msg_code < (int) UpstreamSettings::upstreamRegErrorT::NOT_ATTEMPTED_REGISTRATION) {
            // Fermentrack refused, and said why
            upstreamSettings.upstreamRegistrationError = (UpstreamSettings::upstreamRegErrorT) msg_code;
        } else {
            // Invalid response
            upstreamSettings.upstreamRegistrationError = UpstreamSettings::upstreamRegErrorT::REGISTRATION_ENDPOINT_ERR;
        } 

    }

    return true;
}



bool restHandler::send_status() {
    std::string payload;
    char url[256] = "";
    HttpResponse response;

    last_status_send_ms = rest_millis();
    force_status_send = false;

    if(upstreamSettings.isRegistered() == false)
        return false;
    if(!get_url(url, sizeof(url), UpstreamAPIEndpoints::status))
        return false;

    {
        JsonDocument doc;
        JsonDocument lcd;
        JsonDocument temps;

        getLcdContentJson(lcd);
        printTemperaturesJson(temps, "", "", true);

        doc[UpstreamSettingsKeys::deviceID] = upstreamSettings.deviceID;
        doc[UpstreamSettingsKeys::apiKey] = upstreamSettings.apiKey;
        doc["lcd"] = lcd;
        doc["temps"] = temps;
        char tempFormatStr[2] = { tempControl.cc.tempFormat, '\0' };
        char modeStr[2] = { tempControl.cs.mode, '\0' };
        doc["temp_format"] = tempFormatStr;
        doc["mode"] = modeStr;

#ifdef HAS_BLUETOOTH
        tilt* grav_sensor = bt_scanner.get_tilt(extendedSettings.tiltGravSensor);
        if(grav_sensor != nullptr && grav_sensor->hasRecentGravity()) {
            doc["gravity_raw"] = grav_sensor->getGravity();
        }
#endif

        // Serialize the JSON document
        serializeJson(doc, payload);
    }

    sendResult result = send_json_str(payload, url, response, httpMethod::HTTP_PUT);
    if (result != sendResult::success)
        return false;

    // Check if we have any messages pending on the server, and set the flag if so
    {
        JsonDocument doc;
        if(deserializeJson(doc, response.c_str(), response.size())) {
            Log.warning("send_status: Unable to read the reply.\r\n");
            return false;
        }

        if(doc["has_messages"].is<bool>() && doc["has_messages"].as<bool>()) {
            bool has_messages = doc["has_messages"].as<bool>();

            if(has_messages)
                messages_pending_on_server = true;
        }

        const char *mode = doc["updated_mode"] | "";
        const char *setpoint = doc["updated_setpoint"] | "";

        // A change of glycol mode turns temperature control off, and decides which modes there are. So extended settings
        // go before a new mode, and so do the minimum times that it has to run with. Off never waits. Neither does a mode
        // without a setpoint: nobody chose it, Fermentrack only sends it to end a profile.
        if(mode[0] != '\0' && mode[0] != Modes::off && setpoint[0] != '\0' && mode_must_wait()) {
            waiting_mode = mode[0];
            waiting_setpoint = setpoint;
        } else {
            if(mode[0] != '\0')
                waiting_mode = '\0';  // This one replaces it
            apply_mode(mode[0], setpoint);
        }
    }

    return true;
}


/**
 * \brief Apply a mode and setpoint sent by Fermentrack
 *
 * @param mode - The new mode, or '\0' to keep the current one
 * @param setpoint - The new setpoint, or an empty string to keep the current one
 */
void restHandler::apply_mode(char mode, const char *setpoint) {
    // There is no fridge constant mode in glycol mode, and setMode() would pick beer constant instead. The setpoint
    // sent with it is meant for a fridge, so it must not be used for the beer.
    if(extendedSettings.glycol && mode == Modes::fridgeConstant) {
        Log.warningln("Ignoring fridge constant mode, which glycol mode does not have");
        return;
    }

    if (mode == Modes::fridgeConstant || mode == Modes::beerConstant || mode == Modes::beerProfile ||
        mode == Modes::off || mode == Modes::test) {
            // We have a new, valid mode. Update to it.
            if(tempControl.cs.mode != mode) {
                Log.info("Updating to valid mode \"%c\" (0x%02X)\r\n", mode, mode);
                tempControl.setMode(mode);
                force_status_send = true;  // Trigger a send to update the LCD
            }
    } else if (mode != '\0') {
        Log.error("Invalid mode \"%c\" (0x%02X)\r\n", mode, mode);
    }

    // Fermentrack sends the text "None" if a profile has no setpoint, which SettingLoader ignores. It also
    // ignores a temperature outside the limits, and logs a warning for that.
    if(setpoint[0] != '\0') {
        const temperature oldFridgeSetting = tempControl.cs.fridgeSetting;
        const temperature oldBeerSetting = tempControl.cs.beerSetting;

        switch(tempControl.cs.mode) {
            case Modes::fridgeConstant:
                SettingLoader::setFridgeSetting(setpoint);
                break;
            case Modes::beerConstant:
            case Modes::beerProfile:
                SettingLoader::setBeerSetting(setpoint);
                Log.info("Received updated setpoint \"%s\"\r\n", setpoint);
                break;
            default:
                break;
        }

        // Trigger a send to update the LCD. During a profile every reply carries the setpoint, so sending
        // each time would push status without a pause and nothing else would get a turn.
        if(tempControl.cs.fridgeSetting != oldFridgeSetting || tempControl.cs.beerSetting != oldBeerSetting)
            force_status_send = true;
    }
}



bool restHandler::get_messages(bool override=false) {
    std::string payload;
    char url[256] = "";
    HttpResponse response;

    // Only retrieve if we're being forced (via override) or if there are messages on the server
    if(!messages_pending_on_server && !override)
        return false;

    // We can't retrieve messages if we're not registered
    if(upstreamSettings.isRegistered() == false)
        return false;
    // Since this endpoint uses get, we have to add the device ID and apiKey to the URL
    if(!get_url(url, sizeof(url), UpstreamAPIEndpoints::messages, upstreamSettings.deviceID, upstreamSettings.apiKey))
        return false;

    // {
    //     JsonDocument doc;

    //     doc[UpstreamSettingsKeys::deviceID] = upstreamSettings.deviceID;
    //     doc[UpstreamSettingsKeys::apiKey] = upstreamSettings.apiKey;

    //     // Serialize the JSON document
    //     serializeJson(doc, payload);
    // }

    sendResult result = send_json_str(payload, url, response, httpMethod::HTTP_GET);
    if (result != sendResult::success)
        return false;

    // Parse any messages that are on the server
    {
        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, response.c_str(), response.size());

        // Process any flags on the server
        if(!error && doc[RestMessagesKeys::messages].is<JsonObject>()) {
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::updated_cs].is<bool>())
                messages.updated_cs = doc[RestMessagesKeys::messages][RestMessagesKeys::updated_cs].as<bool>();
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::updated_cc].is<bool>())
                messages.updated_cc = doc[RestMessagesKeys::messages][RestMessagesKeys::updated_cc].as<bool>();
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::updated_mt].is<bool>())
                messages.updated_mt = doc[RestMessagesKeys::messages][RestMessagesKeys::updated_mt].as<bool>();
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::updated_es].is<bool>())
                messages.updated_es = doc[RestMessagesKeys::messages][RestMessagesKeys::updated_es].as<bool>();
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::updated_devices].is<bool>())
                messages.updated_devices = doc[RestMessagesKeys::messages][RestMessagesKeys::updated_devices].as<bool>();
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::refresh_config].is<bool>())
                messages.refresh_config = doc[RestMessagesKeys::messages][RestMessagesKeys::refresh_config].as<bool>();

            // One-time actions stay set until they are done, whatever the server says now. It may have accepted our ack
            // without the reply getting here.
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::restart_device] | false)
                messages.restart_device = true;
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::reset_connection] | false)
                messages.reset_connection = true;
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::reset_eeprom] | false)
                messages.reset_eeprom = true;
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::default_cc] | false)
                messages.default_cc = true;
            if(doc[RestMessagesKeys::messages][RestMessagesKeys::default_cs] | false)
                messages.default_cs = true;
        } else {
            Log.warning("get_messages: No messages in the reply.\r\n");
            return false;
        }

    }

    messages_pending_on_server = false;
    return true;
}

bool restHandler::set_message_processed(const char* message_type_key) {
    std::string payload;
    char url[256] = "";
    HttpResponse response;

    // We can't delete messages if we're not registered
    if(upstreamSettings.isRegistered() == false)
        return false;
    if(!get_url(url, sizeof(url), UpstreamAPIEndpoints::messages))
        return false;

    {
        JsonDocument doc;

        doc[UpstreamSettingsKeys::deviceID] = upstreamSettings.deviceID;
        doc[UpstreamSettingsKeys::apiKey] = upstreamSettings.apiKey;
        doc[message_type_key] = false;

        // Serialize the JSON document
        serializeJson(doc, payload);
    }

    // Fermentrack answers with an HTTP error if it did not clear the flag
    return send_json_str(payload, url, response, httpMethod::HTTP_PATCH) == sendResult::success;
}

