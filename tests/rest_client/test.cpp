#define REST_TEST
#include "rest_client_host.h"

// --- Requests while the server is down or unhappy ---------------------------

// Temperature control only runs between requests, so count what a dead server costs.
static void test_dead_server_leaves_time_for_control() {
    Fermentrack server;
    boot(server);
    run_for(60);
    server.flags["updated_cc"] = true;
    server.config_reply = [](Reply& reply) { reply.answered = false; };
    run_for(60); // The device knows about the update but cannot fetch it
    server.down = true;
    requests.clear();
    const uint64_t blocked_before = blocked_ms;
    run_for(600);
    const double blocked = double(blocked_ms - blocked_before) / 600000;
    std::cout << "  dead server: " << requests.size() << " requests in 10 minutes, blocked "
              << int(blocked * 100) << "% of the time\n";
    assert(blocked < 0.5);
    assert(count("PUT", "/status/") >= 20); // Status pushes keep their place

    server.down = false;
    server.config_reply = nullptr;
    const uint64_t back = now_ms();
    while (server.flags["updated_cc"] && now_ms() - back < 60000) pass();
    assert(now_ms() - back <= 35000);
    assert(tempControl.cc.Kp == stringToFixedPoint("7.0"));
}

// A reply that can never be used must not be fetched over and over.
static void test_unusable_config_is_not_fetched_in_a_loop() {
    for (const char* body : {"not json", "{}", R"({"success":false,"message":"no","msg_code":4})"}) {
        Fermentrack server;
        boot(server);
        server.flags["updated_cc"] = true;
        server.config_reply = [body](Reply& reply) { reply.body = body; };
        run_for(60);
        requests.clear();
        run_for(600);
        assert(count("GET", "/fullconfig/") >= 10);
        assert(count("GET", "/fullconfig/") <= 40);
        assert(count("PUT", "/status/") >= 23);
        // Pushing the old values would undo the edit waiting on the server.
        assert(count("PUT", "/fullconfig/") == 0);
        assert(server.flags["updated_cc"]);
    }
}

static void test_failed_message_fetch_waits_and_recovers() {
    Fermentrack server;
    boot(server);
    server.flags["refresh_config"] = true;
    server.messages_status = 500;
    run_for(60);
    requests.clear();
    run_for(600);
    assert(count("GET", "/messages/") >= 10);
    assert(count("GET", "/messages/") <= 40);
    assert(count("PUT", "/status/") >= 23);
    assert(count("PUT", "/fullconfig/") == 0); // The unread message may be an edit
    server.messages_status = 200;
    run_for(35);
    assert(!server.flags["refresh_config"]);
}

static void test_failed_acknowledgement_waits_and_is_sent_again() {
    Fermentrack server;
    boot(server);
    server.flags["refresh_config"] = true;
    server.patch_status = 500;
    run_for(60);
    requests.clear();
    run_for(600);
    assert(count("PATCH", "/messages/") >= 10);
    assert(count("PATCH", "/messages/") <= 40);
    assert(count("PUT", "/status/") >= 23);
    assert(count("PUT", "/fullconfig/") >= 1); // Not starved
    server.patch_status = 200;
    run_for(35);
    assert(!server.flags["refresh_config"]);
}

// The first retry comes quickly, so one lost request does not hold up an update.
static void test_single_failure_is_retried_within_seconds() {
    Fermentrack server;
    boot(server);
    run_for(60);
    server.flags["updated_cc"] = true;
    int failures = 1;
    server.config_reply = [&](Reply& reply) { if (failures-- > 0) reply.status = 500; };
    while (count("GET", "/fullconfig/") < 1) pass();
    const uint64_t failed = now_ms();
    while (server.flags["updated_cc"] && now_ms() - failed < 60000) pass();
    assert(now_ms() - failed >= 4000);
    assert(now_ms() - failed <= 7000);
}

static void test_backoff_across_millisecond_rollover() {
    Fermentrack server;
    boot(server, (uint64_t(1) << 32) - 60000);
    server.flags["updated_cc"] = true;
    server.config_reply = [](Reply& reply) { reply.answered = false; };
    run_for(240); // The counter wraps in the middle of the retries
    assert(count("PUT", "/status/") >= 7);
    assert(count("GET", "/fullconfig/") >= 5);
    assert(count("GET", "/fullconfig/") <= 15);
    server.config_reply = nullptr;
    run_for(35);
    assert(!server.flags["updated_cc"]);
}

// Fermentrack sends the setpoint with every status reply while a profile runs.
static void test_profile_does_not_push_status_continuously() {
    Fermentrack server;
    boot(server);
    server.mode = "p";
    server.setpoint = "68.00 F";
    tempControl.cs.mode = Modes::beerProfile;
    run_for(60);
    assert(tempControl.cs.beerSetting == stringToTemp("68.00 F"));
    requests.clear();
    server.flags["updated_cc"] = true;
    run_for(100);
    assert(count("PUT", "/status/") >= 3);
    assert(count("PUT", "/status/") <= 5);
    assert(!server.flags["updated_cc"]);
    // A new setpoint is still reported straight away.
    server.setpoint = "70.00 F";
    while (tempControl.cs.beerSetting != stringToTemp("70.00 F")) pass();
    requests.clear();
    run_for(1);
    assert(count("PUT", "/status/") == 1);
}

// --- Reply bodies -------------------------------------------------------------

static std::string devices_reply(int count) {
    std::string devices = "[";
    for (int i = 0; i < count; i++)
        devices += std::string(i ? "," : "") + R"({"i":)" + std::to_string(i) +
            R"(,"c":1,"b":1,"f":5,"h":2,"p":25,"x":false,"a":"28FF641F0016034F","j":" 0.000"})";
    return devices + "]";
}

// Fermentrack sends every device in one reply, which can be longer than 2 KiB.
static void test_long_config_is_applied_whole() {
    for (Reply::Framing framing : {Reply::ContentLength, Reply::Chunked}) {
        Fermentrack server;
        boot(server);
        server.devices = devices_reply(40);
        server.config_reply = [framing](Reply& reply) {
            assert(reply.body.size() > 3000 && reply.body.size() < 16384);
            reply.framing = framing;
        };
        server.flags["updated_devices"] = true;
        run_for(60);
        assert(deviceManager.updated.size() == 40);
        assert(!server.flags["updated_devices"]);
    }
}

// Nothing is used from a reply the device could not take in whole, and it is asked for again later.
static void check_reply_is_refused(const std::function<void(Reply&)>& damage, size_t largest_block = SIZE_MAX) {
    Fermentrack server;
    boot(server);
    server.devices = devices_reply(40);
    server.config_reply = damage;
    server.flags["updated_devices"] = server.flags["updated_cc"] = true;
    FakeHeap::largest = largest_block;
    run_for(300);
    assert(deviceManager.updated.empty());
    assert(tempControl.cc.Kp == stringToFixedPoint("5.0"));
    assert(server.flags["updated_devices"] && server.flags["updated_cc"]);
    assert(count("GET", "/fullconfig/") >= 5);
    assert(count("GET", "/fullconfig/") <= 16);
    assert(count("PUT", "/status/") >= 10);
    assert(FakeHeap::biggest_request <= 16385);
    server.config_reply = nullptr;
    FakeHeap::largest = SIZE_MAX;
    run_for(35);
    assert(deviceManager.updated.size() == 40);
    assert(!server.flags["updated_devices"] && !server.flags["updated_cc"]);
}

static void test_oversized_reply_is_refused() {
    for (Reply::Framing framing : {Reply::ContentLength, Reply::Chunked})
        check_reply_is_refused([framing](Reply& reply) {
            reply.framing = framing;
            // Everything needed comes first, so cutting it off could still look usable
            reply.body += std::string(20000, ' ');
        });
}

static void test_reply_without_memory_is_refused() {
    for (Reply::Framing framing : {Reply::ContentLength, Reply::Chunked})
        check_reply_is_refused([framing](Reply& reply) { reply.framing = framing; }, 2048);
}

static void test_cut_off_reply_is_refused() {
    for (Reply::Framing framing : {Reply::ContentLength, Reply::Chunked})
        check_reply_is_refused([framing](Reply& reply) {
            reply.framing = framing;
            reply.body += "  ";
            reply.delivered = reply.body.size() - 1;
        });
    check_reply_is_refused([](Reply& reply) { reply.framing = Reply::UntilClose; });
}

int main(int argc, char** argv) {
    const struct { const char* name; void (*run)(); } tests[] = {
#define TEST(name) {#name, name}
        TEST(test_dead_server_leaves_time_for_control),
        TEST(test_unusable_config_is_not_fetched_in_a_loop),
        TEST(test_failed_message_fetch_waits_and_recovers),
        TEST(test_failed_acknowledgement_waits_and_is_sent_again),
        TEST(test_single_failure_is_retried_within_seconds),
        TEST(test_backoff_across_millisecond_rollover),
        TEST(test_profile_does_not_push_status_continuously),
        TEST(test_long_config_is_applied_whole),
        TEST(test_oversized_reply_is_refused),
        TEST(test_reply_without_memory_is_refused),
        TEST(test_cut_off_reply_is_refused),
    };
    for (const auto& test : tests) {
        if (argc > 1 && !strstr(test.name, argv[1])) continue; // Run one test by part of its name
        std::cout << "  " << test.name << std::endl;
        test.run();
    }
}
