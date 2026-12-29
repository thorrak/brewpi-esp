#include <ArduinoJson.h>
#include <cassert>
#include <cstddef>

// A page is only built when enough memory is left for it. The Chill Test's
// buttons are POST requests with their own handler and are never refused.
using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
struct httpd_req_t { int pages = 0, refusals = 0; };

constexpr unsigned MALLOC_CAP_8BIT = 4;
size_t freeBytes = 0, largestBlock = 0;
size_t heap_caps_get_free_size(unsigned caps) { assert(caps == MALLOC_CAP_8BIT); return freeBytes; }
size_t heap_caps_get_largest_free_block(unsigned caps) { assert(caps == MALLOC_CAP_8BIT); return largestBlock; }
esp_err_t httpd_resp_set_hdr(httpd_req_t*, const char*, const char*) { return ESP_OK; }

struct httpServer {
    static esp_err_t sendJsonDoc(httpd_req_t* request, JsonDocument&) { ++request->pages; return ESP_OK; }
};
namespace HttpJsonResponse {
esp_err_t sendNoMemory(httpd_req_t* request) { ++request->refusals; return ESP_OK; }
}
int built = 0;
void page(JsonDocument&) { ++built; }
namespace WaterTest { void status(JsonDocument&) { ++built; } }

#include "production_get_handler.h"

void expect(size_t free, size_t block, bool served) {
    freeBytes = free;
    largestBlock = block;
    for (auto handler : {get_json_handler<page>, water_test_status}) {
        httpd_req_t request;
        built = 0;
        assert(handler(&request) == ESP_OK);
        assert(built == served && request.pages == served && request.refusals == !served);
    }
    // The memory page has to work when memory is low.
    httpd_req_t request;
    assert((get_json_handler<page, true>(&request) == ESP_OK) && request.pages == 1 && !request.refusals);
}

int main() {
    expect(30000, 20000, true);
    expect(pageMinimumFree, pageMinimumBlock, true);
    expect(pageMinimumFree - 1, 7000, false);
    expect(30000, pageMinimumBlock - 1, false); // enough in total, but in pieces
    expect(0, 0, false);
}
