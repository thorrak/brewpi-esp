#ifndef BREWPI_HTTP_SERVER_H
#define BREWPI_HTTP_SERVER_H

#ifdef ENABLE_HTTP_INTERFACE

#define WEB_SERVER_PORT 80

#include <atomic>
#include <esp_http_server.h>
#include <ArduinoJson.h>
#include "DeviceManager.h"  // For DeviceDefinition


class httpServer {
public:
    void init();          // Combined start + register (legacy)
    void startServer();   // Start httpd only (call before WiFi init)
    void registerRoutes(); // Register all URI handlers (call after WiFi)

    httpd_handle_t getHandle() const { return server_handle; }

    std::atomic<bool> lcd_reinit_rqd{false};
    bool restart_requested = false;
    bool name_reset_requested = false;
    bool wifi_reset_requested = false;
    bool config_reset_requested = false;
    bool ota_update_requested = false;

    bool queueDeviceDefinition(const DeviceDefinition& definition);
    bool deviceDefinitionPending() const { return definitions_queued != definitions_processed; }
    void processQueuedDeviceDefinition();
    void processQueuedDisplayReinit();
    void processQueuedActions();

    // JSON response/request helpers (public so handler templates can use them)
    static esp_err_t sendJsonDoc(httpd_req_t *req, JsonDocument &doc);
    static esp_err_t parseJsonBody(httpd_req_t *req, JsonDocument &doc);

private:
    httpd_handle_t server_handle = nullptr;

    // Written only by the HTTP task and read only by the control loop. A slot
    // belongs to the loop from when it is counted as queued until it is counted
    // as processed, so neither task sees the other's half-written definition.
    static constexpr uint32_t DEFINITION_QUEUE_SIZE = 4;  // Must be a power of 2, as the counts wrap
    DeviceDefinition queued_definitions[DEFINITION_QUEUE_SIZE];
    std::atomic<uint32_t> definitions_queued{0};
    std::atomic<uint32_t> definitions_processed{0};

    void setStaticPages();
    void setJsonPages();
    void setPutPages();

    static const char* getContentType(const char* filename);
    static esp_err_t handleFileRead(httpd_req_t *req, const char* path);
    static esp_err_t static_file_handler(httpd_req_t *req);
    static esp_err_t not_found_handler(httpd_req_t *req, httpd_err_code_t err);
};

extern httpServer http_server;

#endif //ENABLE_HTTP_INTERFACE

#endif //BREWPI_HTTP_SERVER_H
