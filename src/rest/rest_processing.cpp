#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <ArduinoJson.h>
#include <string>
#include <ctime>

#include <thorlog.h>
#include <thorlog_espidf.h>
#include <esp_system.h>

#include "rest_send.h"
#include "json_checks.h"
#include "http_server.h"
#include "Version.h"
#include "Config.h"
#include "getGuid.h"
#include "EepromManager.h"
#include "TempControl.h"
#include "DeviceManager.h"
#include "JsonMessages.h"
#include "JsonKeys.h"
#include "SettingsManager.h"
#include "SettingLoader.h"


void restHandler::apply_pending_messages() {
    // Apply locally and queue acks for one-at-a-time processing. One-time actions wait for perform_next_action().

    // Settings updates require an HTTP GET to fetch config — defer to fetch_and_apply_config()
    if(messages.updated_cs || messages.updated_cc || messages.updated_mt || messages.updated_es || messages.updated_devices) {
        needs_config_fetch = true;
    }

    if(messages.refresh_config) {
        messages.refresh_config = false;
        pending_acks.refresh_config = true;
        force_full_config_send = true;
    }
}

bool restHandler::perform_next_action() {
    // Actions that must happen only once. Fermentrack keeps sending the message until it accepts the ack, so ack first
    // and act only if that worked. Acting anyway could restart or reset the controller again and again.
    // Returns true if an ack was sent.
    static constexpr struct { const char *key; bool restMessages::*flag; bool (restHandler::*perform)(); } actions[] = {
        { RestMessagesKeys::restart_device,   &restMessages::restart_device,   &restHandler::restart_device },
        { RestMessagesKeys::reset_connection, &restMessages::reset_connection, &restHandler::reset_connection },
        { RestMessagesKeys::reset_eeprom,     &restMessages::reset_eeprom,     &restHandler::reset_eeprom },
        { RestMessagesKeys::default_cc,       &restMessages::default_cc,       &restHandler::default_cc },
        { RestMessagesKeys::default_cs,       &restMessages::default_cs,       &restHandler::default_cs },
    };

    for (const auto &action : actions) {
        if (!(messages.*action.flag))
            continue;

        const bool accepted = set_message_processed(action.key);
        record_attempt(ack_retry, accepted);
        if (accepted) {
            messages.*action.flag = false;
            (this->*action.perform)();
        }
        return true;
    }
    return false;
}

bool restHandler::ack_next_pending_message() {
    // Send one HTTP PATCH per call, in priority order. Returns true if an ack was sent.
    static constexpr struct { const char *key; bool restMessages::*flag; } acks[] = {
        { RestMessagesKeys::updated_cs,      &restMessages::updated_cs },
        { RestMessagesKeys::updated_cc,      &restMessages::updated_cc },
        { RestMessagesKeys::updated_mt,      &restMessages::updated_mt },
        { RestMessagesKeys::updated_devices, &restMessages::updated_devices },
        { RestMessagesKeys::updated_es,      &restMessages::updated_es },
        { RestMessagesKeys::refresh_config,  &restMessages::refresh_config },
    };

    for (const auto &ack : acks) {
        if (!(pending_acks.*ack.flag))
            continue;

        const bool accepted = set_message_processed(ack.key);
        if (accepted) {
            pending_acks.*ack.flag = false;
        } else if (acks_follow_config && ack.flag != &restMessages::refresh_config) {
            // The settings can be edited again before the next try, and that ack would then discard the edit.
            // So read the messages again, and fetch and ack the update as if it were new if it is still there.
            pending_acks.*ack.flag = false;
            messages_pending_on_server = true;
        }
        // Any other failed ack is kept, or the server would send the same message again
        record_attempt(ack_retry, accepted);
        return true;
    }
    return false;
}

bool restHandler::reset_eeprom() {
    Log.infoln("Message received: reset_eeprom");
    if(eepromManager.initializeEeprom()) {
        logInfo(INFO_EEPROM_INITIALIZED);
        settingsManager.loadSettings();
    }
    // Discard dependent updates and queue their acks too
    if(messages.updated_cs) { messages.updated_cs = false; pending_acks.updated_cs = true; }
    if(messages.updated_cc) { messages.updated_cc = false; pending_acks.updated_cc = true; }
    if(messages.updated_mt) { messages.updated_mt = false; pending_acks.updated_mt = true; }
    if(messages.updated_devices) { messages.updated_devices = false; pending_acks.updated_devices = true; }
    acks_follow_config = false;
    needs_config_fetch = false;
    force_full_config_send = true;
    return true;
}

bool restHandler::reset_connection() {
    Log.infoln("Message received: reset_connection");

    // Reset the Fermentrack upstream settings
    upstreamSettings.setDefaults();
    upstreamSettings.storeToFilesystem();

    // Then disconnect WiFi and restart
    bp_wifi_disconnect(false);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return true;
}

bool restHandler::restart_device() {
    Log.infoln("Message received: restart_device");
    esp_restart();
    return true;
}

bool restHandler::default_cc() {
    Log.infoln("Message received: default_cc");
    TempControl::resetConstantsToDefaults();
    // Cancel pending cc update
    messages.updated_cc = false;
    pending_acks.updated_cc = true;
    acks_follow_config = false;
    needs_config_fetch = false;  // Set again if other updates are waiting
    return true;
}

bool restHandler::default_cs() {
    Log.infoln("Message received: default_cs");
    TempControl::resetSettingsToDefaults();
    // Cancel pending cs update
    messages.updated_cs = false;
    pending_acks.updated_cs = true;
    acks_follow_config = false;
    needs_config_fetch = false;  // Set again if other updates are waiting
    return true;
}


void load_settings_from_doc(JsonObject &root) {
    // Process
    for (JsonPair kv : root) {
        SettingLoader::processSettingKeypair(kv);
    }
}

// SettingLoader only sets these on the sensors in use. Keep them as constants too, or they are neither saved nor reported.
static void load_filters_from_doc(JsonObject &root) {
    static constexpr struct { const char *key; uint8_t ControlConstants::*value; } filters[] = {
        { "fridgeFastFilt",  &ControlConstants::fridgeFastFilter },
        { "fridgeSlowFilt",  &ControlConstants::fridgeSlowFilter },
        { "fridgeSlopeFilt", &ControlConstants::fridgeSlopeFilter },
        { "beerFastFilt",    &ControlConstants::beerFastFilter },
        { "beerSlowFilt",    &ControlConstants::beerSlowFilter },
        { "beerSlopeFilt",   &ControlConstants::beerSlopeFilter },
    };

    for (const auto &filter : filters) {
        if (root[filter.key].is<uint8_t>())
            tempControl.cc.*filter.value = root[filter.key].as<uint8_t>();
    }
}

/**
 * \brief Apply the minimum times sent by Fermentrack
 *
 * Takes all of the times or, if any of them is missing or is not a time, none.
 */
static void load_min_times_from_doc(JsonVariantConst times) {
    static constexpr struct { const char *key; uint16_t MinTimes::*value; } fields[] = {
        { MinTimesKeys::MIN_COOL_OFF_TIME,                 &MinTimes::MIN_COOL_OFF_TIME },
        { MinTimesKeys::MIN_HEAT_OFF_TIME,                 &MinTimes::MIN_HEAT_OFF_TIME },
        { MinTimesKeys::MIN_COOL_ON_TIME,                  &MinTimes::MIN_COOL_ON_TIME },
        { MinTimesKeys::MIN_HEAT_ON_TIME,                  &MinTimes::MIN_HEAT_ON_TIME },
        { MinTimesKeys::MIN_COOL_OFF_TIME_FRIDGE_CONSTANT, &MinTimes::MIN_COOL_OFF_TIME_FRIDGE_CONSTANT },
        { MinTimesKeys::MIN_SWITCH_TIME,                   &MinTimes::MIN_SWITCH_TIME },
        { MinTimesKeys::COOL_PEAK_DETECT_TIME,             &MinTimes::COOL_PEAK_DETECT_TIME },
        { MinTimesKeys::HEAT_PEAK_DETECT_TIME,             &MinTimes::HEAT_PEAK_DETECT_TIME },
    };

    bool changed = false;
    for (const auto &field : fields) {
        if (!times[field.key].is<uint16_t>()) {
            Log.warning("Ignoring minimum times: %s is missing or invalid\r\n", field.key);
            return;
        }
        if (times[field.key].as<uint16_t>() != minTimes.*field.value)
            changed = true;
    }
    if (!changed)
        return;

    for (const auto &field : fields)
        minTimes.*field.value = times[field.key].as<uint16_t>();
    minTimes.settings_choice = MIN_TIMES_CUSTOM;  // The other choices ignore saved times
    minTimes.storeToFilesystem();
}

/**
 * \brief Apply the extended settings sent by Fermentrack
 *
 * Settings that were not sent are left alone. If any of them is invalid, none are applied.
 */
static void load_extended_settings_from_doc(JsonVariantConst settings) {
    JsonDocument doc;
    doc.set(settings);
    if (!ExtendedSettings::validateSettingsJson(doc)) {
        Log.warningln("Ignoring extended settings: missing or invalid");
        return;
    }

    for (JsonPair kv : doc.as<JsonObject>())
        extendedSettings.processSettingKeypair(kv);
    extendedSettings.storeToFilesystem();
}

bool restHandler::fetch_and_apply_config() {
    Log.infoln("Message received: updated_cs/cc/mt/es");

    std::string payload;
    char url[256] = "";
    HttpResponse response;

    // We can't retrieve config if we're not registered
    if(upstreamSettings.isRegistered() == false) {
        needs_config_fetch = false;
        return false;
    }
    if(!get_url(url, sizeof(url), UpstreamAPIEndpoints::fullConfig, upstreamSettings.deviceID, upstreamSettings.apiKey)) {
        needs_config_fetch = false;
        return false;
    }

    sendResult result = send_json_str(payload, url, response, httpMethod::HTTP_GET);
    if (result != sendResult::success) {
        needs_config_fetch = false;
        return false;
    }

    Log.verbose("Response: %s\r\n", response.c_str());

    {
        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, response.c_str(), response.size());

        if(error) {
            Log.warning("deserializeJson() failed: %s\r\n", error.c_str());
            needs_config_fetch = false;
            return false;
        }

        if((doc["success"].is<bool>() && doc["success"].as<bool>() == false) || !doc["config"].is<JsonObject>()) {
            Log.warning("Error retrieving full config: ");
            Log.warningln(doc["message"] | "no reason given");
            needs_config_fetch = false;
            return false;
        }

        if(doc["config"]["cs"].is<JsonObject>() && messages.updated_cs) {
            Log.verboseln("Updating control settings");
            JsonObject root = doc["config"]["cs"].as<JsonObject>();
            load_settings_from_doc(root);
            TempControl::storeSettings();
            pending_acks.updated_cs = true;
        }

        if(doc["config"]["cc"].is<JsonObject>() && messages.updated_cc) {
            Log.verboseln("Updating control constants");
            JsonObject root = doc["config"]["cc"].as<JsonObject>();
            load_settings_from_doc(root);
            load_filters_from_doc(root);
            TempControl::storeConstants();
            pending_acks.updated_cc = true;
        }

        if(doc["config"]["devices"].is<JsonArray>() && messages.updated_devices) {
            Log.verboseln("Updating devices");
            JsonArray root = doc["config"]["devices"].as<JsonArray>();
            load_devices_from_array(root);
            pending_acks.updated_devices = true;
        }

        const bool was_glycol = extendedSettings.glycol;
        if(messages.updated_es) {
            Log.verboseln("Updating extended settings");
            load_extended_settings_from_doc(doc["config"]["es"]);
            pending_acks.updated_es = true;  // Even if they were refused, or the same ones would be fetched again
        }

        if(messages.updated_mt) {
            // After a change of controller type these are for the other type, and glycol times would short cycle a compressor
            if(extendedSettings.glycol == was_glycol) {
                Log.verboseln("Updating minimum times");
                load_min_times_from_doc(doc["config"]["mt"]);
            }
            pending_acks.updated_mt = true;  // Even if they were refused, or the same ones would be fetched again
        }
    }

    // Clear message flags regardless of outcome, to avoid spamming the server
    messages.updated_cs = false;
    messages.updated_cc = false;
    messages.updated_devices = false;
    messages.updated_mt = false;
    messages.updated_es = false;

    acks_follow_config = true;
    needs_config_fetch = false;
    force_full_config_send = true;  // Always send a full config after processing an update

    return true;
}


// A field that cannot be read would become 0. For the function, that removes the device.
static bool is_usable_device(JsonVariantConst device) {
    for (const char *key : { DeviceDefinitionKeys::index, DeviceDefinitionKeys::chamber, DeviceDefinitionKeys::beer,
                             DeviceDefinitionKeys::function, DeviceDefinitionKeys::hardware })
        if (!device[key].is<uint8_t>())
            return false;

    if (device[DeviceDefinitionKeys::function].as<uint8_t>() == DEVICE_NONE)
        return true;  // Removes the device, so the rest does not matter

    const char *address = device[DeviceDefinitionKeys::address] | "";
    const JsonVariantConst invert = device[DeviceDefinitionKeys::invert];
    const JsonVariantConst calibration = device[DeviceDefinitionKeys::calibrateadjust];

    switch (device[DeviceDefinitionKeys::hardware].as<uint8_t>()) {
        case DEVICE_HARDWARE_PIN:
            return device[DeviceDefinitionKeys::pin].is<uint8_t>() &&
                   (invert.is<bool>() || invert.is<uint8_t>() || strlen(invert | "") > 0);
        case DEVICE_HARDWARE_ONEWIRE_TEMP:
            if (strlen(address) != 16 || strspn(address, "0123456789ABCDEFabcdef") != 16)
                return false;
            break;
        case DEVICE_HARDWARE_BLUETOOTH_INKBIRD:
        case DEVICE_HARDWARE_BLUETOOTH_TILT:
            if (address[0] == '\0')
                return false;
            break;
        case DEVICE_HARDWARE_TPLINK_SWITCH:
            return address[0] != '\0' && device[DeviceDefinitionKeys::child_id].is<const char *>();
        default:
            return true;  // The device manager refuses hardware it does not know
    }

    // Temperature sensors. Fermentrack returns the calibration as it got it from here, padded with spaces.
    if (calibration.is<const char *>()) {
        const char *text = calibration.as<const char *>();
        return is_decimal(text + strspn(text, " "));
    }
    return is_number(calibration);
}

void restHandler::load_devices_from_array(JsonArray &root) {
    // Process
    for (JsonVariant item : root) {
        if (!is_usable_device(item)) {
            // Index -1 is a device that was found but is not in use
            if (item[DeviceDefinitionKeys::index] != -1)
                Log.warning("Ignoring a device with an invalid field\r\n");
            continue;
        }

        Log.verboseln("Processing device");
        DeviceDefinition dev;
        JsonDocument kv;
        kv.set(item);

        // serializeJsonPretty(kv, Serial);  // Print the received JSON to the console
        // piLink.receiveJsonMessage(doc);                                   // Read the JSON off the line from the Pi
        dev = DeviceManager::readJsonIntoDeviceDef(kv);                  // Parse the JSON into a DeviceDefinition object
        /*DeviceConfig print =*/ 
        deviceManager.updateDeviceDefinition(dev);   // Save the device definition (if valid)
        Log.verboseln("\r\nProcessed device.");
    }
}