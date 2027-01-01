#ifndef TPLINK_KASA_TPLINKKLAPMANAGER_H
#define TPLINK_KASA_TPLINKKLAPMANAGER_H

#include <list>
#include <string>
#include <vector>
#include <stdint.h>

#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "TPLinkKlap.h"

/**
 * Newer Kasa firmware no longer answers on the legacy UDP port. Those devices
 * announce themselves on UDP port 20002 and are then controlled over KLAP
 * (HTTP + AES, see TPLinkKlap.h). Depending on the model they speak either:
 *
 *  - the "IOT" protocol - the same JSON commands as the legacy devices, or
 *  - the "SMART" protocol - a different (Tapo-style) JSON command set.
 *
 * KLAP needs several blocking HTTP round trips, so unlike the legacy fire-and-
 * forget UDP packets it cannot run in the control loop. This class owns a
 * background task which does all of the talking; the main loop only exchanges
 * small messages with it through queues:
 *
 *      main loop --(discovered devices, commands)--> worker
 *      main loop <--------(plug status)------------- worker
 */

enum class TPLinkProtocol : uint8_t {
    IOT,    // e.g. HS100(UK) hw 4.1
    SMART   // e.g. EP25 hw 2.6, KP125M, EP40M
};

enum class TPLinkEncryption : uint8_t {
    KLAP,
    AES,    // Superseded by KLAP in later firmware for the same devices - not implemented
    TPAP,   // Newest scheme - not implemented (python-kasa does not support it yet either)
    OTHER
};

/** A device seen in a port 20002 discovery response (main loop -> worker) */
struct TPLinkAuthDiscovery {
    uint32_t ip;                // Network order
    uint16_t http_port;
    TPLinkProtocol protocol;
    TPLinkEncryption encryption;
    bool login_v2;
    char mac[18];               // Normalized: upper case, colon separated
    char device_id[41];
    char model[20];
};

/** The state of one plug/outlet, as read from the device */
struct TPLinkPlugStatus {
    uint32_t ip;
    char mac[18];
    char device_id[41];
    char child_id[3];
    char alias[32];
    bool on;
};

class TPLinkKlapManager {
public:
    /** Call once, before anything else. Cheap - the worker itself is only started when first needed. */
    void init();

    /** Main loop: hand a discovered device to the worker (starting the worker if necessary) */
    void device_discovered(const TPLinkAuthDiscovery &discovery);

    /** Main loop: queue a command for a plug. These return false if the command could not be queued. */
    bool set_relay(const char *mac, const char *child_id, bool on);
    bool set_countdown(const char *mac, const char *child_id, bool turn_on, uint16_t secs);
    bool clear_countdown(const char *mac, const char *child_id);

    /** Main loop: fetch the next plug status reported by the worker, if any */
    bool next_status(TPLinkPlugStatus &status);

    /** Any task: replace the TP-Link account credentials used to authenticate */
    void set_credentials(const KlapCredentials &credentials);

    /** Any task: list the authenticated devices we know of and how we are getting on with them */
    void describe_devices(JsonArray out);

private:
    enum class DeviceStatus : uint8_t { PENDING, OK, AUTH_FAILED, UNREACHABLE, UNSUPPORTED, ERROR };
    enum class CommandType : uint8_t { SET_RELAY, SET_COUNTDOWN, CLEAR_COUNTDOWN };

    struct Command {
        CommandType type;
        bool on;
        uint16_t secs;
        char mac[18];
        char child_id[3];
    };

    /** One switchable outlet. Single-outlet plugs have exactly one, with an empty child_id. */
    struct Outlet {
        char child_id[3] = {0};
        std::string smart_device_id;        // SMART children are addressed by their full device ID
        char countdown_rule_id[12] = {0};   // SMART countdown rules are edited in place by ID
        uint8_t countdown_failures = 0;
        bool countdown_unsupported = false;
    };

    struct Device {
        TPLinkAuthDiscovery info = {};
        DeviceStatus status = DeviceStatus::PENDING;
        KlapSession session;
        std::vector<Outlet> outlets;
        uint64_t next_poll_ms = 0;
        uint64_t last_discovered_ms = 0;
        bool reported_problem = false;
    };

    bool start_worker();
    bool queue_command(const Command &command);
    static void task_trampoline(void *arg);
    void run();

    void upsert_device(const TPLinkAuthDiscovery &discovery);
    Device *find_device(const char *mac);
    Outlet *find_outlet(Device &device, const char *child_id);
    void set_status(Device &device, DeviceStatus status);
    void note_result(Device &device, KlapSession::Result result);

    void poll(Device &device);
    void execute(const Command &command);
    void emit_status(const TPLinkPlugStatus &status);

    // "IOT" protocol
    KlapSession::Result iot_request(Device &device, const std::string &payload, JsonDocument &response);
    bool iot_poll(Device &device);
    bool iot_command(Device &device, const char *child_id, const char *body);

    // "SMART" protocol
    KlapSession::Result smart_request(Device &device, const Outlet *child, const char *method,
                                      JsonVariantConst params, JsonDocument &response, int &error_code);
    bool smart_poll(Device &device);
    bool smart_set_countdown(Device &device, Outlet &outlet, bool turn_on, uint16_t secs);
    bool smart_arm_countdown(Device &device, Outlet &outlet, bool turn_on, uint16_t secs, bool &rejected);
    bool smart_clear_countdown(Device &device, Outlet &outlet);

    SemaphoreHandle_t _mutex = nullptr;   // Guards _devices (structure + status fields) and _credentials
    QueueHandle_t _discovery_queue = nullptr;
    QueueHandle_t _command_queue = nullptr;
    QueueHandle_t _status_queue = nullptr;
    TaskHandle_t _task = nullptr;

    std::list<Device> _devices;           // Only ever modified by the worker
    KlapCredentials _credentials;
    volatile uint32_t _credentials_generation = 0;
    char _terminal_uuid[28] = {0};
};

extern TPLinkKlapManager tp_link_klap;

/**
 * Build an "IOT" protocol command, addressing a single outlet of a multi-outlet
 * device when child_id is set. `body` is the module portion of the command,
 * e.g. "system":{"set_relay_state":{"state":1}}
 */
std::string tplink_iot_command(const char *device_id, const char *child_id, const char *body);

/**
 * Report the state of every outlet described by an "IOT" protocol get_sysinfo
 * response. If override_mac is set it is reported in place of the MAC address
 * in the response.
 * \return false if the response does not describe a plug/switch we can use
 */
bool tplink_parse_iot_sysinfo(JsonVariantConst sysinfo, uint32_t ip, const char *override_mac,
                              void (*emit)(const TPLinkPlugStatus &status, void *context), void *context);

/** Normalize a MAC address to the "AA:BB:CC:DD:EE:FF" form used by legacy devices */
void tplink_normalize_mac(const char *in, char out[18]);

#endif //TPLINK_KASA_TPLINKKLAPMANAGER_H
