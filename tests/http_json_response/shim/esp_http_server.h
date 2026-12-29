#pragma once

#include <array>
#include <cstddef>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_FAIL = -1;
constexpr int HTTPD_SOCK_ERR_FAIL = -1;
constexpr int HTTPD_SOCK_ERR_INVALID = -2;
constexpr int HTTPD_SOCK_ERR_TIMEOUT = -3;

using httpd_handle_t = void*;
using httpd_send_func_t = int (*)(httpd_handle_t, int, const char*, size_t, int);

struct httpd_req_t {
    httpd_handle_t handle = this;
    int socket = 57;
    const char* status = "200 OK";
    const char* type = nullptr;
    std::array<char, 32768> body{};
    std::array<size_t, 128> chunks{};
    size_t bodySize = 0;
    size_t chunkCalls = 0;
    size_t failChunk = 0;
    size_t typeCalls = 0;
    size_t statusCalls = 0;
    size_t sendCalls = 0;
    bool completed = false;
    esp_err_t typeError = ESP_OK;
    esp_err_t statusError = ESP_OK;
    esp_err_t sendError = ESP_OK;
    esp_err_t chunkError = -42;
    // What reaches the network: every byte, and the size of each write.
    httpd_send_func_t sendFunction = nullptr;
    esp_err_t overrideError = ESP_OK;
    std::array<char, 40000> wire{};
    std::array<size_t, 256> writes{};
    size_t wireSize = 0;
    size_t writeCalls = 0;
    size_t failWrite = 0;
    size_t largestWrite = 65536;
};

esp_err_t httpd_resp_set_type(httpd_req_t* request, const char* type);
esp_err_t httpd_resp_set_status(httpd_req_t* request, const char* status);
esp_err_t httpd_resp_send(httpd_req_t* request, const char* data, size_t size);
esp_err_t httpd_resp_send_chunk(httpd_req_t* request, const char* data, size_t size);
esp_err_t httpd_sess_set_send_override(httpd_handle_t server, int socket, httpd_send_func_t function);
int httpd_req_to_sockfd(httpd_req_t* request);
