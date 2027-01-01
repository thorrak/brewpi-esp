#pragma once

// A just-enough stand-in for ESP-IDF's HTTP client: one blocking request per client, over a plain socket.

#include "native_compat.h"

#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <string>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <utility>
#include <vector>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_FAIL = -1;

enum esp_http_client_event_id_t { HTTP_EVENT_ERROR, HTTP_EVENT_ON_HEADER, HTTP_EVENT_ON_DATA };
enum esp_http_client_method_t { HTTP_METHOD_GET, HTTP_METHOD_POST };

struct esp_http_client;
using esp_http_client_handle_t = esp_http_client *;

struct esp_http_client_event_t {
    esp_http_client_event_id_t event_id;
    esp_http_client_handle_t client;
    void *data;
    int data_len;
    void *user_data;
    char *header_key;
    char *header_value;
};

using http_event_handle_cb = esp_err_t (*)(esp_http_client_event_t *evt);

struct esp_http_client_config_t {
    const char *url;
    esp_http_client_method_t method;
    http_event_handle_cb event_handler;
    void *user_data;
    int timeout_ms;
    bool disable_auto_redirect;
};

struct esp_http_client {
    std::string host;
    int port = 80;
    std::string path;
    http_event_handle_cb handler = nullptr;
    void *user_data = nullptr;
    int timeout_ms = 1000;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int status = -1;
};

inline esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
    const std::string url = config->url;
    if (url.rfind("http://", 0) != 0) return nullptr;
    const size_t path_at = url.find('/', 7);
    const std::string authority = url.substr(7, path_at == std::string::npos ? std::string::npos : path_at - 7);
    const size_t colon = authority.find(':');

    esp_http_client *client = new esp_http_client();
    client->host = authority.substr(0, colon);
    if (colon != std::string::npos) client->port = atoi(authority.c_str() + colon + 1);
    client->path = path_at == std::string::npos ? "/" : url.substr(path_at);
    client->handler = config->event_handler;
    client->user_data = config->user_data;
    client->timeout_ms = config->timeout_ms;
    return client;
}

inline esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key, const char *value) {
    client->headers.emplace_back(key, value);
    return ESP_OK;
}

inline esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int len) {
    client->body.assign(data, static_cast<size_t>(len));
    return ESP_OK;
}

inline esp_err_t esp_http_client_perform(esp_http_client_handle_t client) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return ESP_FAIL;

    timeval timeout;
    timeout.tv_sec = client->timeout_ms / 1000;
    timeout.tv_usec = (client->timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(client->port));
    if (inet_pton(AF_INET, client->host.c_str(), &address.sin_addr) != 1 ||
        connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        close(fd);
        return ESP_FAIL;
    }

    std::string request = "POST " + client->path + " HTTP/1.1\r\nHost: " + client->host + "\r\nConnection: close\r\n";
    for (const auto &header : client->headers) request += header.first + ": " + header.second + "\r\n";
    request += "Content-Length: " + std::to_string(client->body.size()) + "\r\n\r\n" + client->body;

    size_t sent = 0;
    while (sent < request.size()) {
        const ssize_t written = send(fd, request.data() + sent, request.size() - sent, 0);
        if (written <= 0) {
            close(fd);
            return ESP_FAIL;
        }
        sent += static_cast<size_t>(written);
    }

    std::string response;
    char buffer[2048];
    ssize_t received;
    while ((received = recv(fd, buffer, sizeof(buffer), 0)) > 0) response.append(buffer, static_cast<size_t>(received));
    close(fd);

    const size_t header_end = response.find("\r\n\r\n");
    if (received < 0 || header_end == std::string::npos || response.compare(0, 5, "HTTP/") != 0) return ESP_FAIL;
    client->status = atoi(response.c_str() + response.find(' ') + 1);

    esp_http_client_event_t event = {};
    event.client = client;
    event.user_data = client->user_data;

    size_t line_start = response.find("\r\n") + 2;
    while (line_start < header_end + 2) {
        const size_t line_end = response.find("\r\n", line_start);
        std::string line = response.substr(line_start, line_end - line_start);
        const size_t colon = line.find(':');
        if (colon != std::string::npos && client->handler) {
            std::string key = line.substr(0, colon);
            std::string value = line.substr(line.find_first_not_of(' ', colon + 1));
            event.event_id = HTTP_EVENT_ON_HEADER;
            event.header_key = &key[0];
            event.header_value = &value[0];
            client->handler(&event);
        }
        line_start = line_end + 2;
    }

    // Deliver the body in pieces, as the real client does
    std::string body = response.substr(header_end + 4);
    event.event_id = HTTP_EVENT_ON_DATA;
    event.header_key = nullptr;
    event.header_value = nullptr;
    for (size_t offset = 0; offset < body.size() && client->handler; offset += 37) {
        event.data = &body[offset];
        event.data_len = static_cast<int>(body.size() - offset < 37 ? body.size() - offset : 37);
        client->handler(&event);
    }
    return ESP_OK;
}

inline int esp_http_client_get_status_code(esp_http_client_handle_t client) {
    return client->status;
}

inline esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) {
    delete client;
    return ESP_OK;
}
