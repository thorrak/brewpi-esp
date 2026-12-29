#include "HttpJsonResponse.h"

#include <lwip/sockets.h>

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <string>

namespace {
bool forbidNew = false;
httpd_req_t* connected = nullptr;
}

void* operator new(size_t size) {
    assert(!forbidNew);
    if (void* memory = malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void* operator new[](size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { free(memory); }
void operator delete[](void* memory) noexcept { free(memory); }
#if defined(__cpp_sized_deallocation)
void operator delete(void* memory, size_t) noexcept { free(memory); }
void operator delete[](void* memory, size_t) noexcept { free(memory); }
#endif

namespace {

esp_err_t sendWithoutNew(httpd_req_t& request, JsonDocument& document) {
    connected = &request;
    forbidNew = true;
    const auto result = HttpJsonResponse::send(&request, document);
    forbidNew = false;
    return result;
}

void append(httpd_req_t* request, const char* data, size_t size) {
    assert(size <= request->body.size() - request->bodySize);
    if (size) memcpy(request->body.data() + request->bodySize, data, size);
    request->bodySize += size;
}

// Writes the way the real server does: every small piece on its own.
esp_err_t writeAll(httpd_req_t* request, const char* data, size_t size) {
    while (size) {
        const int sent = request->sendFunction
            ? request->sendFunction(request->handle, request->socket, data, size, 0)
            : lwip_send(request->socket, data, size, 0);
        if (sent < 0) return ESP_FAIL;
        data += sent;
        size -= sent;
    }
    return ESP_OK;
}

esp_err_t writeText(httpd_req_t* request, const char* text) {
    return writeAll(request, text, strlen(text));
}

esp_err_t writeHeaders(httpd_req_t* request) {
    for (const char* piece : {"HTTP/1.1 ", request->status, "\r\nContent-Type: ", request->type, "\r\n",
                              "Cache-Control", ": ", "no-store", "\r\n", "\r\n"})
        if (writeText(request, piece) != ESP_OK) return ESP_FAIL;
    return ESP_OK;
}

std::string wire(const httpd_req_t& request) {
    return std::string(request.wire.data(), request.wireSize);
}

// The bytes the browser gets must not depend on how they were grouped.
std::string framed(const httpd_req_t& request) {
    std::string text = std::string("HTTP/1.1 ") + request.status + "\r\nContent-Type: " + request.type +
                       "\r\nCache-Control: no-store\r\n\r\n";
    for (size_t i = 0, at = 0; i < request.chunkCalls; at += request.chunks[i++]) {
        char length[16];
        snprintf(length, sizeof(length), "%zx\r\n", request.chunks[i]);
        text += length + std::string(request.body.data() + at, request.chunks[i]) + "\r\n";
    }
    return text;
}

std::string body(const httpd_req_t& request) {
    return std::string(request.body.data(), request.bodySize);
}

void checkResponse(JsonDocument& document, const std::string& expected) {
    httpd_req_t request;
    assert(sendWithoutNew(request, document) == ESP_OK);
    assert(strcmp(request.type, "application/json") == 0);
    assert(strcmp(request.status, "200 OK") == 0);
    assert(request.completed && request.sendCalls == 0);
    assert(request.chunkCalls == (expected.size() + 511) / 512 + 1);
    assert(request.chunks[request.chunkCalls - 1] == 0);
    for (size_t i = 0; i + 1 < request.chunkCalls; ++i)
        assert(request.chunks[i] > 0 && request.chunks[i] <= 512);
    assert(body(request) == expected);
    assert(wire(request) == framed(request));
    assert(request.writeCalls == (request.wireSize + 1439) / 1440);
    for (size_t i = 0; i + 1 < request.writeCalls; ++i) assert(request.writes[i] == 1440);
    JsonDocument parsed;
    assert(deserializeJson(parsed, request.body.data(), request.bodySize) == DeserializationError::Ok);
}

class RejectingAllocator : public ArduinoJson::Allocator {
public:
    bool reject = false;
    size_t deallocations = 0;

    void* allocate(size_t size) override { return reject ? nullptr : malloc(size); }
    void* reallocate(void* memory, size_t size) override {
        return reject ? nullptr : realloc(memory, size);
    }
    void deallocate(void* memory) override {
        if (memory) ++deallocations;
        free(memory);
    }
};

void overflow(JsonDocument& document, RejectingAllocator& allocator) {
    document.clear();
    allocator.reject = false;
    document["kept"] = 1;
    assert(!document.overflowed());
    allocator.reject = true;
    document["missing"] = std::string(4000, 'x');
    assert(document.overflowed());
}

}

esp_err_t httpd_resp_set_type(httpd_req_t* request, const char* value) {
    ++request->typeCalls;
    if (request->typeError != ESP_OK) return request->typeError;
    request->type = value;
    return ESP_OK;
}

esp_err_t httpd_resp_set_status(httpd_req_t* request, const char* value) {
    ++request->statusCalls;
    if (request->statusError != ESP_OK) return request->statusError;
    request->status = value;
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t* request, const char* data, size_t size) {
    ++request->sendCalls;
    if (request->sendError != ESP_OK) return request->sendError;
    append(request, data, size);
    if (writeHeaders(request) != ESP_OK || writeAll(request, data, size) != ESP_OK) return ESP_FAIL;
    request->completed = true;
    return ESP_OK;
}

esp_err_t httpd_resp_send_chunk(httpd_req_t* request, const char* data, size_t size) {
    assert(request->chunkCalls < request->chunks.size());
    assert(size <= 512);
    request->chunks[request->chunkCalls++] = size;
    if (request->chunkCalls == request->failChunk) return request->chunkError;
    append(request, data, size);
    if (request->chunkCalls == 1 && writeHeaders(request) != ESP_OK) return ESP_FAIL;
    char length[16];
    snprintf(length, sizeof(length), "%zx\r\n", size);
    if (writeText(request, length) != ESP_OK || writeAll(request, data, size) != ESP_OK ||
        writeText(request, "\r\n") != ESP_OK)
        return ESP_FAIL;
    if (size == 0) request->completed = true;
    return ESP_OK;
}

int httpd_req_to_sockfd(httpd_req_t* request) { return request->socket; }

esp_err_t httpd_sess_set_send_override(httpd_handle_t server, int socket, httpd_send_func_t function) {
    assert(server == connected && socket == connected->socket);
    if (connected->overrideError != ESP_OK) return connected->overrideError;
    connected->sendFunction = function;
    return ESP_OK;
}

int lwip_send(int socket, const void* data, size_t size, int) {
    assert(socket == connected->socket && connected->writeCalls < connected->writes.size());
    connected->writes[connected->writeCalls++] = size;
    if (connected->writeCalls == connected->failWrite) {
        errno = ECONNRESET;
        return -1;
    }
    size = std::min(size, connected->largestWrite);
    assert(size <= connected->wire.size() - connected->wireSize);
    memcpy(connected->wire.data() + connected->wireSize, data, size);
    connected->wireSize += size;
    return static_cast<int>(size);
}

int main() {
    JsonDocument document;
    checkResponse(document, "null");
    document.to<JsonObject>();
    checkResponse(document, "{}");
    document.set(true);
    checkResponse(document, "true");

    for (size_t length : {510U, 511U, 512U, 1022U, 1023U, 1024U}) {
        document.set(std::string(length, 'x'));
        checkResponse(document, '"' + std::string(length, 'x') + '"');
    }

    document.clear();
    auto records = document["nested"]["records"].to<JsonArray>();
    for (unsigned i = 0; i < 100; ++i) {
        auto record = records.add<JsonObject>();
        record["index"] = i;
        record["value"] = "quotes\" and backslashes\\\n\t\r and UTF-8 \xc2\xb0 C";
        record["temperature"] = 18.125;
    }
    document["large_string"] = std::string(2000, 'z');
    std::string expected;
    serializeJson(document, expected);
    assert(expected.size() > 4096 && !document.overflowed());
    checkResponse(document, expected);

    const size_t finalCall = (expected.size() + 511) / 512 + 1;
    for (size_t failure : {size_t(1), size_t(3), finalCall - 1, finalCall}) {
        httpd_req_t request;
        request.failChunk = failure;
        assert(sendWithoutNew(request, document) == request.chunkError);
        assert(request.chunkCalls == failure && !request.completed);
        assert(request.bodySize == std::min((failure - 1) * 512, expected.size()));
        assert(expected.compare(0, request.bodySize, body(request)) == 0);
        if (failure < finalCall) assert(request.chunks[failure - 1] != 0);
    }

    // A socket that takes a little at a time still gets every byte once.
    httpd_req_t slow;
    slow.largestWrite = 700;
    assert(sendWithoutNew(slow, document) == ESP_OK && slow.completed);
    assert(wire(slow) == framed(slow));

    // A lost connection is reported, whichever packet it hits.
    for (size_t failure : {size_t(1), size_t(2), (slow.wireSize + 1439) / 1440}) {
        httpd_req_t request;
        request.failWrite = failure;
        assert(sendWithoutNew(request, document) == ESP_FAIL);
        assert(request.writeCalls == failure && request.wireSize == (failure - 1) * 1440);
    }

    // The next reply on the connection starts empty, also after a lost one.
    httpd_req_t reused;
    reused.failWrite = 1;
    assert(sendWithoutNew(reused, document) == ESP_FAIL);
    const auto sendFunction = reused.sendFunction;
    reused = httpd_req_t{};
    reused.handle = &reused;
    reused.sendFunction = sendFunction;
    assert(sendWithoutNew(reused, document) == ESP_OK && wire(reused) == framed(reused));

    // A page file sent on the same connection goes straight out, and errors keep their meaning.
    const size_t before = reused.writeCalls;
    assert(sendFunction(&reused, reused.socket, "file", 4, 0) == 4);
    assert(reused.writeCalls == before + 1 && reused.writes[before] == 4);
    assert(sendFunction(&reused, reused.socket, nullptr, 4, 0) == HTTPD_SOCK_ERR_INVALID);
    reused.failWrite = before + 2;
    assert(sendFunction(&reused, reused.socket, "file", 4, 0) == HTTPD_SOCK_ERR_FAIL);

    // Without the override the reply is still complete, only in more writes.
    httpd_req_t plain;
    plain.overrideError = ESP_FAIL;
    assert(sendWithoutNew(plain, document) == ESP_OK && wire(plain) == framed(plain));
    assert(plain.writeCalls > (plain.wireSize + 1439) / 1440);

    httpd_req_t typeFailure;
    typeFailure.typeError = -43;
    assert(sendWithoutNew(typeFailure, document) == -43);
    assert(typeFailure.chunkCalls == 0 && typeFailure.sendCalls == 0);

    httpd_req_t existingStatus;
    existingStatus.status = "422 Unprocessable Content";
    assert(sendWithoutNew(existingStatus, document) == ESP_OK);
    assert(strcmp(existingStatus.status, "422 Unprocessable Content") == 0);

    RejectingAllocator allocator;
    JsonDocument partial(&allocator);
    overflow(partial, allocator);
    const auto freed = allocator.deallocations;
    httpd_req_t unavailable;
    assert(sendWithoutNew(unavailable, partial) == ESP_OK);
    assert(strcmp(unavailable.status, "503 Service Unavailable") == 0);
    assert(strcmp(unavailable.type, "application/json") == 0);
    assert(unavailable.completed && unavailable.chunkCalls == 0 && unavailable.sendCalls == 1);
    assert(partial.isNull() && !partial.overflowed() && allocator.deallocations > freed);
    assert(unavailable.writeCalls == 1);
    JsonDocument error;
    assert(deserializeJson(error, unavailable.body.data(), unavailable.bodySize) == DeserializationError::Ok);
    assert(error["error"].is<const char*>() && error["kept"].isNull());

    for (int failure = 0; failure < 3; ++failure) {
        overflow(partial, allocator);
        httpd_req_t request;
        if (failure == 0) request.statusError = -44;
        if (failure == 1) request.typeError = -44;
        if (failure == 2) request.sendError = -44;
        assert(sendWithoutNew(request, partial) == -44);
        assert(!request.completed && request.chunkCalls == 0 && request.bodySize == 0);
        assert(request.statusCalls == 1);
        assert(request.typeCalls == (failure == 0 ? 0 : 1));
        assert(request.sendCalls == (failure == 2 ? 1 : 0));
    }

    std::cout << "Bounded JSON streaming and low-memory error responses passed.\n";
}
