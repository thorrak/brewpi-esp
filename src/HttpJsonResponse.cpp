#include "HttpJsonResponse.h"

#ifdef ENABLE_HTTP_INTERFACE

#include <lwip/sockets.h>

#include <cerrno>
#include <cstdint>
#include <cstring>

namespace {

#ifdef CONFIG_LWIP_TCP_MSS
constexpr size_t packetBytes = CONFIG_LWIP_TCP_MSS;
#else
constexpr size_t packetBytes = 1440;
#endif

int sendNow(int socket, const char* data, size_t size, int flags) {
    const int sent = lwip_send(socket, data, size, flags);
    if (sent >= 0) return sent;
    return errno == EAGAIN || errno == EINTR ? HTTPD_SOCK_ERR_TIMEOUT : HTTPD_SOCK_ERR_FAIL;
}

// The server writes the status line, each header and each chunk separately, and
// lwIP gives a write that starts a segment a whole packet buffer, 1.5 KB, until
// the browser acknowledges it. A short reply held three of them. This collects
// the writes of one reply, so that it goes out in as few packets as it needs.
class ReplyBuffer {
public:
    explicit ReplyBuffer(httpd_req_t* request) : socket_(httpd_req_to_sockfd(request)) {
        if (httpd_sess_set_send_override(request->handle, socket_, write) == ESP_OK) active_ = this;
    }
    ~ReplyBuffer() { active_ = nullptr; }
    ReplyBuffer(const ReplyBuffer&) = delete;
    ReplyBuffer& operator=(const ReplyBuffer&) = delete;

    esp_err_t flush() {
        for (size_t sent = 0; sent < used_;) {
            const int count = sendNow(socket_, data_ + sent, used_ - sent, 0);
            if (count <= 0) return ESP_FAIL;
            sent += count;
        }
        used_ = 0;
        return ESP_OK;
    }

private:
    // Stays set on the session afterwards, where it sends directly.
    static int write(httpd_handle_t, int socket, const char* data, size_t size, int flags) {
        if (!data) return HTTPD_SOCK_ERR_INVALID;
        ReplyBuffer* reply = active_;
        if (!reply || reply->socket_ != socket) return sendNow(socket, data, size, flags);
        if (reply->used_ == packetBytes && reply->flush() != ESP_OK) return HTTPD_SOCK_ERR_FAIL;
        const size_t available = packetBytes - reply->used_;
        const size_t count = size < available ? size : available;
        memcpy(reply->data_ + reply->used_, data, count);
        reply->used_ += count;
        return static_cast<int>(count);
    }

    static ReplyBuffer* active_; // only used by the web server's task
    int socket_;
    size_t used_ = 0;
    char data_[packetBytes];
};
ReplyBuffer* ReplyBuffer::active_ = nullptr;

class ChunkWriter {
public:
    explicit ChunkWriter(httpd_req_t* request) : request_(request) {}

    size_t write(uint8_t byte) {
        return write(&byte, 1);
    }

    size_t write(const uint8_t* data, size_t size) {
        if (error_ != ESP_OK) return 0;
        size_t copied = 0;
        while (copied < size) {
            const size_t available = sizeof(buffer_) - used_;
            const size_t remaining = size - copied;
            const size_t count = remaining < available ? remaining : available;
            memcpy(buffer_ + used_, data + copied, count);
            used_ += count;
            copied += count;
            if (used_ == sizeof(buffer_) && flush() != ESP_OK) return 0;
        }
        return copied;
    }

    esp_err_t finish() {
        if (flush() != ESP_OK) return error_;
        return httpd_resp_send_chunk(request_, nullptr, 0);
    }

private:
    esp_err_t flush() {
        if (error_ != ESP_OK || used_ == 0) return error_;
        error_ = httpd_resp_send_chunk(request_, buffer_, used_);
        used_ = 0;
        return error_;
    }

    httpd_req_t* request_;
    char buffer_[512];
    size_t used_ = 0;
    esp_err_t error_ = ESP_OK;
};

}

static esp_err_t sendNoMemoryReply(httpd_req_t* request) {
    esp_err_t error = httpd_resp_set_status(request, "503 Service Unavailable");
    if (error != ESP_OK) return error;
    error = httpd_resp_set_type(request, "application/json");
    if (error != ESP_OK) return error;
    constexpr char body[] = "{\"error\":\"Not enough memory to prepare the response.\"}";
    return httpd_resp_send(request, body, sizeof(body) - 1);
}

static esp_err_t sendReply(httpd_req_t* request, JsonDocument& document) {
    if (document.overflowed()) {
        document.clear();
        return sendNoMemoryReply(request);
    }

    const esp_err_t error = httpd_resp_set_type(request, "application/json");
    if (error != ESP_OK) return error;
    ChunkWriter writer(request);
    serializeJson(document, writer);
    return writer.finish();
}

esp_err_t HttpJsonResponse::send(httpd_req_t* request, JsonDocument& document) {
    ReplyBuffer reply(request);
    const esp_err_t error = sendReply(request, document);
    return error == ESP_OK ? reply.flush() : error;
}

esp_err_t HttpJsonResponse::sendNoMemory(httpd_req_t* request) {
    ReplyBuffer reply(request);
    const esp_err_t error = sendNoMemoryReply(request);
    return error == ESP_OK ? reply.flush() : error;
}

#endif
