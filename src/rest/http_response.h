#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

/**
 * \brief Collects the body of one HTTP reply on the heap
 *
 * A body that is too long, or that does not fit in memory, is dropped whole so that a part of it is never used.
 * Uses malloc rather than std::string, because without exceptions a failed allocation there restarts the controller.
 */
class HttpResponse
{
public:
    static constexpr size_t MAX_SIZE = 16 * 1024;

    HttpResponse() = default;
    HttpResponse(const HttpResponse &) = delete;
    HttpResponse &operator=(const HttpResponse &) = delete;
    ~HttpResponse() { free(buffer); }

    const char *c_str() const { return buffer ? buffer : ""; }
    size_t size() const { return length; }
    bool dropped() const { return was_dropped; }
    bool chunked() const { return is_chunked; }
    void set_chunked() { is_chunked = true; }

    void clear() {
        free(buffer);
        buffer = nullptr;
        capacity = length = 0;
        was_dropped = is_chunked = false;
    }

    /**
     * \brief Add the next piece of the body
     *
     * \param expected - Length of the whole body, or -1 if the server did not say
     */
    void append(const void *data, size_t count, int64_t expected) {
        if (was_dropped)
            return;
        if (expected > (int64_t)MAX_SIZE || count > MAX_SIZE - length || !reserve(length + count, expected)) {
            clear();
            was_dropped = true;
            return;
        }
        memcpy(buffer + length, data, count);
        length += count;
        buffer[length] = '\0';
    }

private:
    char *buffer = nullptr;
    size_t capacity = 0;    // Not counting the terminator
    size_t length = 0;
    bool was_dropped = false;
    bool is_chunked = false;

    bool reserve(size_t needed, int64_t expected) {
        if (needed <= capacity)
            return true;
        size_t wanted = capacity ? capacity * 2 : 512;
        if (expected > 0) wanted = expected;
        if (wanted < needed) wanted = needed;
        if (wanted > MAX_SIZE) wanted = MAX_SIZE;

        char *grown = (char *)realloc(buffer, wanted + 1);
        if (grown == nullptr)
            return false;
        buffer = grown;
        capacity = wanted;
        return true;
    }
};
