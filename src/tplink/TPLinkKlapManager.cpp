#include "TPLinkKlapManager.h"

#include <thorlog.h>
#include <thorlog_espidf.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <lwip/ip4_addr.h>
#include <mbedtls/base64.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <strings.h>

#define KLAP_WORKER_STACK_BYTES     8192
#define KLAP_WORKER_PRIORITY        1
#define KLAP_STALE_AFTER_MS         (5 * 60 * 1000)   // Stop polling devices that no longer answer discovery

// (These can be overridden, so that the host tests needn't take minutes to run)
#ifndef KLAP_POLL_INTERVAL_MS
#define KLAP_POLL_INTERVAL_MS       (30 * 1000)       // How often to re-read the state of each device
#endif
#ifndef KLAP_RESYNC_DELAY_MS
#define KLAP_RESYNC_DELAY_MS        (3 * 1000)        // How soon to re-read a device after a command failed
#endif
#ifndef KLAP_UNREACHABLE_RETRY_MS
#define KLAP_UNREACHABLE_RETRY_MS   (15 * 1000)
#endif
#ifndef KLAP_AUTH_RETRY_MS
#define KLAP_AUTH_RETRY_MS          (60 * 1000)
#endif
#define SMART_SESSION_TIMEOUT_ERROR 9999

TPLinkKlapManager tp_link_klap;

namespace {

uint64_t now_ms() {
    return (uint64_t) (esp_timer_get_time() / 1000LL);
}

class Lock {
public:
    explicit Lock(SemaphoreHandle_t mutex) : _mutex(mutex) {
        if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    }
    ~Lock() {
        if (_mutex) xSemaphoreGive(_mutex);
    }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
private:
    SemaphoreHandle_t _mutex;
};

// SMART devices report their name base64 encoded
void decode_nickname(const char *nickname, char *out, size_t out_len) {
    out[0] = '\0';
    if (!nickname) return;

    unsigned char decoded[96];
    size_t decoded_len = 0;
    if (mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &decoded_len,
                              (const unsigned char *) nickname, strlen(nickname)) != 0)
        return;
    decoded[decoded_len] = '\0';
    strlcpy(out, (const char *) decoded, out_len);
}

// Every "IOT" command reports its own err_code, nested under the module it belongs to
bool iot_response_ok(const JsonDocument &response) {
    if (!response.is<JsonObjectConst>()) return false;
    for (JsonPairConst module : response.as<JsonObjectConst>()) {
        if (!module.value().is<JsonObjectConst>()) continue;
        if (module.value()["err_code"].is<int>() && module.value()["err_code"].as<int>() != 0) return false;
        for (JsonPairConst command : module.value().as<JsonObjectConst>()) {
            if (command.value()["err_code"].is<int>() && command.value()["err_code"].as<int>() != 0) return false;
        }
    }
    return true;
}

const char *encryption_name(TPLinkEncryption encryption) {
    switch (encryption) {
        case TPLinkEncryption::KLAP: return "KLAP";
        case TPLinkEncryption::AES:  return "AES";
        case TPLinkEncryption::TPAP: return "TPAP";
        default:                     return "UNKNOWN";
    }
}

} // namespace


std::string tplink_iot_command(const char *device_id, const char *child_id, const char *body) {
    std::string command = "{";
    if (child_id && child_id[0] != '\0') {
        command += "\"context\":{\"child_ids\":[\"";
        command += device_id ? device_id : "";
        command += child_id;
        command += "\"]},";
    }
    command += body;
    command += "}";
    return command;
}

bool tplink_parse_iot_sysinfo(JsonVariantConst sysinfo, uint32_t ip, const char *override_mac,
                              void (*emit)(const TPLinkPlugStatus &status, void *context), void *context) {
    if (!sysinfo.is<JsonObjectConst>()) return false;

    // Recent TP Link devices have a type rather than a mic_type
    const char *type = sysinfo["mic_type"].is<const char *>() ? sysinfo["mic_type"].as<const char *>()
                                                              : sysinfo["type"].as<const char *>();
    if (!type || strcmp(type, "IOT.SMARTPLUGSWITCH") != 0)
        return false;  // For now, we can't handle any Kasa accessories other than SMARTPLUGSWITCH

    const char *mac = override_mac ? override_mac : sysinfo["mac"].as<const char *>();
    const char *device_id = sysinfo["deviceId"].as<const char *>();
    if (!mac || !device_id) return false;

    TPLinkPlugStatus status = {};
    status.ip = ip;
    strlcpy(status.mac, mac, sizeof(status.mac));
    strlcpy(status.device_id, device_id, sizeof(status.device_id));

    if (!sysinfo["child_num"].is<int>()) {
        // If we're missing the child_num key, this is a single-plug switch
        strlcpy(status.alias, sysinfo["alias"] | "", sizeof(status.alias));
        status.on = sysinfo["relay_state"].as<int>() != 0;
        emit(status, context);
        return true;
    }

    if (!sysinfo["children"].is<JsonArrayConst>()) return false;  // Children has to be populated to loop through them

    for (JsonObjectConst child : sysinfo["children"].as<JsonArrayConst>()) {
        if (!child["id"].is<const char *>() || !child["state"].is<int>()) continue;

        // Depending on the firmware the ID is either the two digit outlet number
        // on its own, or that same number appended to the device ID
        const char *id = child["id"].as<const char *>();
        const size_t id_len = strlen(id);
        if (id_len > 2) id += id_len - 2;

        strlcpy(status.child_id, id, sizeof(status.child_id));
        strlcpy(status.alias, child["alias"] | "", sizeof(status.alias));
        status.on = child["state"].as<int>() != 0;
        emit(status, context);
    }
    return true;
}

void tplink_normalize_mac(const char *in, char out[18]) {
    char digits[13];
    size_t count = 0;
    for (const char *c = in; c && *c; c++) {
        if (!isxdigit((unsigned char) *c)) continue;
        if (count == 12) { count = 13; break; }
        digits[count++] = (char) toupper((unsigned char) *c);
    }

    if (count != 12) {
        strlcpy(out, in ? in : "", 18);  // Not a MAC address as we know it. Leave it be.
        return;
    }
    snprintf(out, 18, "%c%c:%c%c:%c%c:%c%c:%c%c:%c%c", digits[0], digits[1], digits[2], digits[3], digits[4],
             digits[5], digits[6], digits[7], digits[8], digits[9], digits[10], digits[11]);
}


void TPLinkKlapManager::init() {
    if (!_mutex) _mutex = xSemaphoreCreateMutex();
}

bool TPLinkKlapManager::start_worker() {
    if (_task) return true;
    if (!_mutex) init();

    if (!_discovery_queue) _discovery_queue = xQueueCreate(8, sizeof(TPLinkAuthDiscovery));
    if (!_command_queue) _command_queue = xQueueCreate(16, sizeof(Command));
    if (!_status_queue) _status_queue = xQueueCreate(16, sizeof(TPLinkPlugStatus));
    if (!_mutex || !_discovery_queue || !_command_queue || !_status_queue) return false;

    // SMART requests carry a "terminal UUID" identifying the client
    unsigned char random_bytes[16];
    size_t written = 0;
    esp_fill_random(random_bytes, sizeof(random_bytes));
    mbedtls_base64_encode((unsigned char *) _terminal_uuid, sizeof(_terminal_uuid), &written, random_bytes, sizeof(random_bytes));
    _terminal_uuid[written < sizeof(_terminal_uuid) ? written : sizeof(_terminal_uuid) - 1] = '\0';

    if (xTaskCreate(task_trampoline, "tplink-klap", KLAP_WORKER_STACK_BYTES, this, KLAP_WORKER_PRIORITY, &_task) != pdPASS) {
        _task = nullptr;
        Log.error("TPLink: unable to start the worker for authenticated devices\r\n");
        return false;
    }
    return true;
}

void TPLinkKlapManager::task_trampoline(void *arg) {
    static_cast<TPLinkKlapManager *>(arg)->run();
    vTaskDelete(nullptr);
}

void TPLinkKlapManager::device_discovered(const TPLinkAuthDiscovery &discovery) {
    if (!start_worker()) return;
    xQueueSend(_discovery_queue, &discovery, 0);  // If the queue is full, we'll hear from this device again shortly
}

bool TPLinkKlapManager::queue_command(const Command &command) {
    if (!_task || !_command_queue) return false;
    return xQueueSend(_command_queue, &command, 0) == pdTRUE;
}

bool TPLinkKlapManager::set_relay(const char *mac, const char *child_id, bool on) {
    Command command = {};
    command.type = CommandType::SET_RELAY;
    command.on = on;
    strlcpy(command.mac, mac, sizeof(command.mac));
    strlcpy(command.child_id, child_id, sizeof(command.child_id));
    return queue_command(command);
}

bool TPLinkKlapManager::set_countdown(const char *mac, const char *child_id, bool turn_on, uint16_t secs) {
    Command command = {};
    command.type = CommandType::SET_COUNTDOWN;
    command.on = turn_on;
    command.secs = secs;
    strlcpy(command.mac, mac, sizeof(command.mac));
    strlcpy(command.child_id, child_id, sizeof(command.child_id));
    return queue_command(command);
}

bool TPLinkKlapManager::clear_countdown(const char *mac, const char *child_id) {
    Command command = {};
    command.type = CommandType::CLEAR_COUNTDOWN;
    strlcpy(command.mac, mac, sizeof(command.mac));
    strlcpy(command.child_id, child_id, sizeof(command.child_id));
    return queue_command(command);
}

bool TPLinkKlapManager::next_status(TPLinkPlugStatus &status) {
    if (!_status_queue) return false;
    return xQueueReceive(_status_queue, &status, 0) == pdTRUE;
}

void TPLinkKlapManager::set_credentials(const KlapCredentials &credentials) {
    init();
    Lock lock(_mutex);
    _credentials = credentials;
    _credentials_generation = _credentials_generation + 1;  // Tells the worker to authenticate again
}

void TPLinkKlapManager::describe_devices(JsonArray out) {
    if (!_mutex) return;
    Lock lock(_mutex);

    for (const Device &device : _devices) {
        JsonObject entry = out.add<JsonObject>();

        ip4_addr_t addr;
        addr.addr = device.info.ip;
        char ip_str[IP4ADDR_STRLEN_MAX];
        ip4addr_ntoa_r(&addr, ip_str, sizeof(ip_str));

        entry["mac"] = device.info.mac;
        entry["model"] = device.info.model;
        entry["ip"] = ip_str;
        entry["protocol"] = device.info.protocol == TPLinkProtocol::SMART ? "SMART" : "IOT";
        entry["encryption"] = encryption_name(device.info.encryption);

        const char *status = "pending";
        switch (device.status) {
            case DeviceStatus::OK:          status = "ok"; break;
            case DeviceStatus::AUTH_FAILED: status = "auth_failed"; break;
            case DeviceStatus::UNREACHABLE: status = "unreachable"; break;
            case DeviceStatus::UNSUPPORTED: status = "unsupported"; break;
            case DeviceStatus::ERROR:       status = "error"; break;
            case DeviceStatus::PENDING:     break;
        }
        entry["status"] = status;
    }
}


// ---------------------------------------------------------------------------
// Everything below runs on the worker task
// ---------------------------------------------------------------------------

void TPLinkKlapManager::run() {
    uint32_t seen_generation = _credentials_generation;

    for (;;) {
        // Commands are what the control loop is waiting on, so they always go first
        Command command;
        if (xQueueReceive(_command_queue, &command, pdMS_TO_TICKS(250)) == pdTRUE) {
            execute(command);
            continue;
        }

        TPLinkAuthDiscovery discovery;
        while (xQueueReceive(_discovery_queue, &discovery, 0) == pdTRUE)
            upsert_device(discovery);

        if (seen_generation != _credentials_generation) {
            // New credentials - give every device another go straight away
            seen_generation = _credentials_generation;
            for (Device &device : _devices) {
                device.session.reset();
                device.next_poll_ms = 0;
                device.reported_problem = false;
            }
        }

        const uint64_t now = now_ms();
        for (Device &device : _devices) {
            if (now < device.next_poll_ms) continue;
            if (now - device.last_discovered_ms > KLAP_STALE_AFTER_MS) continue;  // Gone, or moved to a new address
            poll(device);
            break;  // Look for commands again before polling anything else
        }
    }
}

TPLinkKlapManager::Device *TPLinkKlapManager::find_device(const char *mac) {
    for (Device &device : _devices) {
        if (strcasecmp(device.info.mac, mac) == 0) return &device;
    }
    return nullptr;
}

TPLinkKlapManager::Outlet *TPLinkKlapManager::find_outlet(Device &device, const char *child_id) {
    for (Outlet &outlet : device.outlets) {
        if (strcmp(outlet.child_id, child_id) == 0) return &outlet;
    }
    return nullptr;
}

void TPLinkKlapManager::set_status(Device &device, DeviceStatus status) {
    Lock lock(_mutex);
    device.status = status;
}

void TPLinkKlapManager::upsert_device(const TPLinkAuthDiscovery &discovery) {
    Device *device = find_device(discovery.mac);

    Lock lock(_mutex);
    if (!device) {
        _devices.emplace_back();
        device = &_devices.back();
        device->info = discovery;
        Log.info("TPLink: found %s (%s) using %s encryption\r\n", discovery.model, discovery.mac, encryption_name(discovery.encryption));
    } else {
        const bool changed = device->info.ip != discovery.ip || device->info.http_port != discovery.http_port ||
                             device->info.protocol != discovery.protocol || device->info.encryption != discovery.encryption ||
                             device->info.login_v2 != discovery.login_v2;
        // Discovery doesn't carry the device ID that commands use. Keep the one we've since learned.
        char device_id[sizeof(device->info.device_id)];
        strlcpy(device_id, device->info.device_id, sizeof(device_id));
        device->info = discovery;
        strlcpy(device->info.device_id, device_id, sizeof(device->info.device_id));
        if (changed) {
            // New address, or new firmware. Either way, start over.
            device->status = DeviceStatus::PENDING;
            device->next_poll_ms = 0;
            device->reported_problem = false;
        }
    }

    device->last_discovered_ms = now_ms();
    device->session.configure(discovery.ip, discovery.http_port, discovery.login_v2);
}

void TPLinkKlapManager::emit_status(const TPLinkPlugStatus &status) {
    xQueueSend(_status_queue, &status, 0);  // If the queue is full, the next poll will catch the main loop up
}

/** Track how the last exchange with a device went, and when to next try it */
void TPLinkKlapManager::note_result(Device &device, KlapSession::Result result) {
    switch (result) {
        case KlapSession::Result::OK:
            set_status(device, DeviceStatus::OK);
            device.reported_problem = false;
            break;
        case KlapSession::Result::UNREACHABLE:
            set_status(device, DeviceStatus::UNREACHABLE);
            device.next_poll_ms = now_ms() + KLAP_UNREACHABLE_RETRY_MS;
            break;
        case KlapSession::Result::AUTH_FAILED:
            set_status(device, DeviceStatus::AUTH_FAILED);
            device.next_poll_ms = now_ms() + KLAP_AUTH_RETRY_MS;
            if (!device.reported_problem) {
                device.reported_problem = true;
                Log.warning("TPLink: %s (%s) rejected our credentials. Check the Kasa account e-mail/password in the controller settings.\r\n",
                            device.info.model, device.info.mac);
            }
            break;
        case KlapSession::Result::PROTOCOL_ERROR:
            set_status(device, DeviceStatus::ERROR);
            device.next_poll_ms = now_ms() + KLAP_POLL_INTERVAL_MS;
            break;
    }
}

void TPLinkKlapManager::poll(Device &device) {
    if (device.info.encryption != TPLinkEncryption::KLAP) {
        set_status(device, DeviceStatus::UNSUPPORTED);
        device.next_poll_ms = now_ms() + KLAP_AUTH_RETRY_MS;
        if (!device.reported_problem) {
            device.reported_problem = true;
            Log.warning("TPLink: %s (%s) uses %s encryption, which is not supported\r\n",
                        device.info.model, device.info.mac, encryption_name(device.info.encryption));
        }
        return;
    }

    device.next_poll_ms = now_ms() + KLAP_POLL_INTERVAL_MS;  // Failures bring this forward (see note_result)
    const bool ok = device.info.protocol == TPLinkProtocol::SMART ? smart_poll(device) : iot_poll(device);
    if (!ok && device.status == DeviceStatus::OK) set_status(device, DeviceStatus::ERROR);
}

void TPLinkKlapManager::execute(const Command &command) {
    Device *device = find_device(command.mac);
    if (!device || device->info.encryption != TPLinkEncryption::KLAP) return;

    // Don't hold everything else up for a device we already know we can't talk
    // to. Once it is back, the next poll reports its real state to the control
    // loop, which then re-issues whatever it still wants.
    if ((device->status == DeviceStatus::UNREACHABLE || device->status == DeviceStatus::AUTH_FAILED) &&
        now_ms() < device->next_poll_ms)
        return;

    // Outlets are learned by polling, which is also what (re)creates the plug in the main loop
    Outlet *outlet = find_outlet(*device, command.child_id);
    if (!outlet) return;

    bool ok = false;

    if (device->info.protocol == TPLinkProtocol::IOT) {
        char body[128];
        switch (command.type) {
            case CommandType::SET_RELAY:
                snprintf(body, sizeof(body), "\"system\":{\"set_relay_state\":{\"state\":%d}}", command.on ? 1 : 0);
                ok = iot_command(*device, command.child_id, body);
                break;
            case CommandType::SET_COUNTDOWN:
                // Only one countdown can exist at a time, so clear any existing one first
                snprintf(body, sizeof(body), "\"count_down\":{\"add_rule\":{\"enable\":1,\"delay\":%u,\"act\":%d,\"name\":\"take action\"}}",
                         (unsigned) command.secs, command.on ? 1 : 0);
                ok = iot_command(*device, command.child_id, "\"count_down\":{\"delete_all_rules\":null}") &&
                     iot_command(*device, command.child_id, body);
                break;
            case CommandType::CLEAR_COUNTDOWN:
                ok = iot_command(*device, command.child_id, "\"count_down\":{\"delete_all_rules\":null}");
                break;
        }
    } else {
        switch (command.type) {
            case CommandType::SET_RELAY: {
                JsonDocument params;
                JsonDocument response;
                int error_code = -1;
                params["device_on"] = command.on;
                ok = smart_request(*device, outlet, "set_device_info", params.as<JsonVariantConst>(), response, error_code) == KlapSession::Result::OK &&
                     error_code == 0;
                break;
            }
            case CommandType::SET_COUNTDOWN:
                // Not every device supports countdowns. That shouldn't trigger a resync.
                ok = smart_set_countdown(*device, *outlet, command.on, command.secs) || outlet->countdown_unsupported;
                break;
            case CommandType::CLEAR_COUNTDOWN:
                ok = smart_clear_countdown(*device, *outlet);
                break;
        }
    }

    if (!ok) {
        // The control loop assumed that worked. Re-read the device soon, so that it finds out otherwise.
        const uint64_t resync_at = now_ms() + KLAP_RESYNC_DELAY_MS;
        if (device->status == DeviceStatus::OK && resync_at < device->next_poll_ms) device->next_poll_ms = resync_at;
    }
}


// ---------------------------------------------------------------------------
// "IOT" protocol - the legacy command set, carried over KLAP
// ---------------------------------------------------------------------------

KlapSession::Result TPLinkKlapManager::iot_request(Device &device, const std::string &payload, JsonDocument &response) {
    KlapCredentials credentials;
    {
        Lock lock(_mutex);
        credentials = _credentials;
    }

    std::string raw;
    KlapSession::Result result = device.session.request(payload, raw, credentials);
    if (result == KlapSession::Result::OK && deserializeJson(response, raw) != DeserializationError::Ok)
        result = KlapSession::Result::PROTOCOL_ERROR;

    note_result(device, result);
    return result;
}

bool TPLinkKlapManager::iot_poll(Device &device) {
    JsonDocument response;
    if (iot_request(device, "{\"system\":{\"get_sysinfo\":{}}}", response) != KlapSession::Result::OK) return false;

    struct Context {
        TPLinkKlapManager *manager;
        Device *device;
    } context = {this, &device};

    // Plugs are identified by the (normalized) MAC from discovery rather than
    // the one in sysinfo, as that is what commands are routed back to us with
    return tplink_parse_iot_sysinfo(response["system"]["get_sysinfo"], device.info.ip, device.info.mac,
        [](const TPLinkPlugStatus &status, void *raw_context) {
            Context *ctx = static_cast<Context *>(raw_context);
            strlcpy(ctx->device->info.device_id, status.device_id, sizeof(ctx->device->info.device_id));
            if (!ctx->manager->find_outlet(*ctx->device, status.child_id)) {
                ctx->device->outlets.emplace_back();
                strlcpy(ctx->device->outlets.back().child_id, status.child_id, sizeof(Outlet::child_id));
            }
            ctx->manager->emit_status(status);
        }, &context);
}

bool TPLinkKlapManager::iot_command(Device &device, const char *child_id, const char *body) {
    JsonDocument response;
    const std::string payload = tplink_iot_command(device.info.device_id, child_id, body);
    return iot_request(device, payload, response) == KlapSession::Result::OK && iot_response_ok(response);
}


// ---------------------------------------------------------------------------
// "SMART" protocol
// ---------------------------------------------------------------------------

/**
 * Send a SMART request, to one outlet of a multi-outlet device if `child` has
 * a device ID of its own.
 *
 * On return `error_code` is the device's verdict (0 = success), and the result
 * (if any) is at response["result"] - for outlets as well as whole devices.
 */
KlapSession::Result TPLinkKlapManager::smart_request(Device &device, const Outlet *child, const char *method,
                                                     JsonVariantConst params, JsonDocument &response, int &error_code) {
    const bool wrapped = child && !child->smart_device_id.empty();
    error_code = -1;

    JsonDocument request;
    if (wrapped) {
        request["method"] = "control_child";
        JsonObject wrapper = request["params"].to<JsonObject>();
        wrapper["device_id"] = child->smart_device_id;
        JsonObject data = wrapper["requestData"].to<JsonObject>();
        data["method"] = method;
        if (!params.isNull()) data["params"] = params;
    } else {
        request["method"] = method;
        if (!params.isNull()) request["params"] = params;
    }
    request["request_time_milis"] = (int64_t) time(nullptr) * 1000LL;
    request["terminal_uuid"] = (const char *) _terminal_uuid;

    std::string payload;
    serializeJson(request, payload);

    KlapCredentials credentials;
    {
        Lock lock(_mutex);
        credentials = _credentials;
    }

    std::string raw;
    KlapSession::Result result = device.session.request(payload, raw, credentials);
    if (result == KlapSession::Result::OK && deserializeJson(response, raw) != DeserializationError::Ok)
        result = KlapSession::Result::PROTOCOL_ERROR;
    note_result(device, result);
    if (result != KlapSession::Result::OK) return result;

    error_code = response["error_code"] | -1;
    if (error_code == SMART_SESSION_TIMEOUT_ERROR) device.session.reset();

    if (error_code == 0 && wrapped) {
        // Hoist the outlet's own response up to where a direct response would be
        JsonDocument inner;
        inner.set(response["result"]["responseData"]);
        error_code = inner["error_code"] | -1;
        response = inner;
    }
    return result;
}

bool TPLinkKlapManager::smart_poll(Device &device) {
    JsonDocument response;
    int error_code = -1;
    if (smart_request(device, nullptr, "get_device_info", JsonVariantConst(), response, error_code) != KlapSession::Result::OK)
        return false;
    if (error_code != 0) {
        device.session.reset();  // Whatever went wrong, a fresh session is the best chance of fixing it
        return false;
    }

    JsonVariantConst info = response["result"];
    TPLinkPlugStatus status = {};
    status.ip = device.info.ip;
    strlcpy(status.mac, device.info.mac, sizeof(status.mac));
    if (info["device_id"].is<const char *>())
        strlcpy(device.info.device_id, info["device_id"].as<const char *>(), sizeof(device.info.device_id));
    strlcpy(status.device_id, device.info.device_id, sizeof(status.device_id));

    if (info["device_on"].is<bool>()) {
        // A single plug/switch
        if (!find_outlet(device, "")) device.outlets.emplace_back();
        decode_nickname(info["nickname"].as<const char *>(), status.alias, sizeof(status.alias));
        if (status.alias[0] == '\0') strlcpy(status.alias, device.info.model, sizeof(status.alias));
        status.on = info["device_on"].as<bool>();
        emit_status(status);
        return true;
    }

    // No relay of its own, so this should be a multi-outlet device
    int start_index = 0;
    for (uint8_t page = 0; page < 4; page++) {
        JsonDocument params;
        JsonDocument children;
        params["start_index"] = start_index;
        if (smart_request(device, nullptr, "get_child_device_list", params.as<JsonVariantConst>(), children, error_code) != KlapSession::Result::OK ||
            error_code != 0)
            return false;

        JsonArrayConst list = children["result"]["child_device_list"].as<JsonArrayConst>();
        if (list.isNull() || list.size() == 0) break;

        for (JsonObjectConst child : list) {
            const char *child_device_id = child["device_id"].as<const char *>();
            if (!child_device_id || !child["device_on"].is<bool>()) continue;

            // We identify outlets by a two character ID. Use the outlet's position
            // where we're told it, as that is what is printed on the device.
            const size_t id_len = strlen(child_device_id);
            if (child["position"].is<int>())
                snprintf(status.child_id, sizeof(status.child_id), "%02u", (unsigned) (child["position"].as<unsigned>() % 100U));
            else
                strlcpy(status.child_id, id_len > 2 ? child_device_id + id_len - 2 : child_device_id, sizeof(status.child_id));

            Outlet *outlet = find_outlet(device, status.child_id);
            if (!outlet) {
                device.outlets.emplace_back();
                outlet = &device.outlets.back();
                strlcpy(outlet->child_id, status.child_id, sizeof(outlet->child_id));
            }
            outlet->smart_device_id = child_device_id;

            decode_nickname(child["nickname"].as<const char *>(), status.alias, sizeof(status.alias));
            if (status.alias[0] == '\0') {
                strlcpy(status.alias, device.info.model, sizeof(status.alias));
                strlcat(status.alias, " ", sizeof(status.alias));
                strlcat(status.alias, status.child_id, sizeof(status.alias));
            }
            status.on = child["device_on"].as<bool>();
            emit_status(status);
        }

        start_index += (int) list.size();
        if (start_index >= (children["result"]["sum"] | 0)) break;
    }
    return true;
}

/**
 * Have the outlet switch itself on/off after `secs` seconds.
 *
 * SMART devices hold a single countdown rule, which is created once and then
 * re-armed by editing it. NOTE - python-kasa (which the rest of this is ported
 * from) only reads these rules, so the add/edit calls here follow the Tapo
 * API that this protocol shares.
 */
bool TPLinkKlapManager::smart_set_countdown(Device &device, Outlet &outlet, bool turn_on, uint16_t secs) {
    if (outlet.countdown_unsupported) return false;

    bool rejected = false;
    if (smart_arm_countdown(device, outlet, turn_on, secs, rejected)) {
        outlet.countdown_failures = 0;
        return true;
    }

    // Give up on devices that keep refusing, rather than pestering them every few seconds
    if (rejected && ++outlet.countdown_failures >= 3) {
        outlet.countdown_unsupported = true;
        outlet.countdown_rule_id[0] = '\0';
        Log.warning("TPLink: %s (%s) did not accept a countdown timer. It will NOT turn itself off if this controller goes offline.\r\n",
                    device.info.model, device.info.mac);
    }
    return false;
}

/** \param rejected set if the device was reachable, but would not do as it was asked */
bool TPLinkKlapManager::smart_arm_countdown(Device &device, Outlet &outlet, bool turn_on, uint16_t secs, bool &rejected) {
    JsonDocument params;
    JsonDocument response;
    int error_code = -1;
    params["delay"] = secs;
    params["desired_states"]["on"] = turn_on;
    params["enable"] = true;
    params["remain"] = secs;

    if (outlet.countdown_rule_id[0] != '\0') {
        params["id"] = (const char *) outlet.countdown_rule_id;
        if (smart_request(device, &outlet, "edit_countdown_rule", params.as<JsonVariantConst>(), response, error_code) != KlapSession::Result::OK)
            return false;
        if (error_code == 0) return true;

        outlet.countdown_rule_id[0] = '\0';  // The rule has gone away. Start again.
        params.remove("id");
    }

    if (smart_request(device, &outlet, "add_countdown_rule", params.as<JsonVariantConst>(), response, error_code) != KlapSession::Result::OK)
        return false;
    const bool added = error_code == 0;
    if (added && response["result"]["id"].is<const char *>()) {
        strlcpy(outlet.countdown_rule_id, response["result"]["id"].as<const char *>(), sizeof(outlet.countdown_rule_id));
        return true;
    }

    // Either the rule was added and we weren't told its ID, or there is one
    // already (e.g. created in the Kasa app) which we need to take over
    JsonDocument rules;
    if (smart_request(device, &outlet, "get_countdown_rules", JsonVariantConst(), rules, error_code) != KlapSession::Result::OK)
        return added;
    const char *rule_id = rules["result"]["rule_list"][0]["id"].as<const char *>();
    if (error_code == 0 && rule_id) {
        strlcpy(outlet.countdown_rule_id, rule_id, sizeof(outlet.countdown_rule_id));
        if (added) return true;

        params["id"] = (const char *) outlet.countdown_rule_id;
        if (smart_request(device, &outlet, "edit_countdown_rule", params.as<JsonVariantConst>(), response, error_code) != KlapSession::Result::OK)
            return false;
        if (error_code == 0) return true;
    }

    rejected = !added;
    return added;
}

bool TPLinkKlapManager::smart_clear_countdown(Device &device, Outlet &outlet) {
    if (outlet.countdown_rule_id[0] == '\0') return true;  // We never set one

    JsonDocument params;
    JsonDocument response;
    int error_code = -1;
    params["id"] = (const char *) outlet.countdown_rule_id;
    params["delay"] = 0;
    params["desired_states"]["on"] = false;
    params["enable"] = false;
    params["remain"] = 0;
    return smart_request(device, &outlet, "edit_countdown_rule", params.as<JsonVariantConst>(), response, error_code) == KlapSession::Result::OK &&
           error_code == 0;
}
