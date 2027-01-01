#define REST_TEST
#include "rest_client_host.h"

static temperature tempFrom(const char *text) {
    temperature value = 0;
    assert(parseTemp(text, value));
    return value;
}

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

// An acknowledgement clears the flag for good, so it must not be sent for an edit that was not fetched.
static void test_edit_during_a_failed_acknowledgement_is_applied() {
    for (bool answered : {true, false}) {
        for (unsigned seconds_later : {0, 2}) {
            Fermentrack server;
            boot(server);
            run_for(40);
            server.flags["updated_cc"] = true;
            bool failed = false, edited = false;
            respond = [&](const Request& request) {
                // Fermentrack stores what is pushed, so this would replace the edit.
                if (edited && request.method == "PUT" && request.url.find("/fullconfig/") != std::string::npos)
                    assert(tempControl.cc.Kp == stringToFixedPoint("9.0"));
                if (request.method != "PATCH" || failed) return server(request);
                failed = true;
                Reply reply;
                reply.status = 500;
                reply.answered = answered;
                return reply;
            };
            while (!failed) pass();
            assert(tempControl.cc.Kp == stringToFixedPoint("7.0"));
            run_for(seconds_later);
            server.cc.replace(server.cc.find("\"Kp\":7.0"), 8, "\"Kp\":9.0");
            server.flags["updated_cc"] = edited = true;
            run_for(120);
            assert(!server.flags["updated_cc"]);
            assert(tempControl.cc.Kp == stringToFixedPoint("9.0"));
        }
    }
}

// These updates were made before the reset, so fetching them again would undo it.
static void test_failed_acknowledgement_does_not_undo_a_reset() {
    for (const char* action : {"reset_eeprom", "default_cc"}) {
        Fermentrack server;
        boot(server);
        server.flags[action] = server.flags["updated_cc"] = true;
        int acks = 0;
        respond = [&](const Request& request) {
            if (request.method == "PATCH" && ++acks == 2) { Reply reply; reply.status = 500; return reply; }
            return server(request);
        };
        while (acks < 3) pass();
        assert(count("GET", "/fullconfig/") == 0);
        assert(!server.flags[action] && !server.flags["updated_cc"]);
    }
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
    assert(tempControl.cs.beerSetting == tempFrom("68.00 F"));
    requests.clear();
    server.flags["updated_cc"] = true;
    run_for(100);
    assert(count("PUT", "/status/") >= 3);
    assert(count("PUT", "/status/") <= 5);
    assert(!server.flags["updated_cc"]);
    // A new setpoint is still reported straight away.
    server.setpoint = "70.00 F";
    while (tempControl.cs.beerSetting != tempFrom("70.00 F")) pass();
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
    // Without a length only the missing end of the JSON gives it away.
    check_reply_is_refused([](Reply& reply) {
        reply.framing = Reply::UntilClose;
        reply.delivered = reply.body.size() - 1;
    });
}

static void test_reply_without_a_length_is_used() {
    Fermentrack server;
    boot(server);
    server.devices = devices_reply(40);
    respond = [&](const Request& request) {
        Reply reply = server(request);
        reply.framing = Reply::UntilClose;
        return reply;
    };
    upstreamSettings.deviceID[0] = upstreamSettings.apiKey[0] = '\0';
    strcpy(upstreamSettings.username, "brewer");
    run_for(10);
    assert(upstreamSettings.isRegistered());
    server.flags["refresh_config"] = server.flags["updated_devices"] = true;
    run_for(60);
    assert(!server.flags["refresh_config"] && !server.flags["updated_devices"]);
    assert(deviceManager.updated.size() == 40);
    assert(count("PATCH", "/messages/") == 2);
}

// --- Messages -------------------------------------------------------------------

static const char* const MIN_TIMES = R"({"MIN_COOL_OFF_TIME":301,"MIN_HEAT_OFF_TIME":302,"MIN_COOL_ON_TIME":183,)"
    R"("MIN_HEAT_ON_TIME":184,"MIN_COOL_OFF_TIME_FRIDGE_CONSTANT":605,"MIN_SWITCH_TIME":606,)"
    R"("COOL_PEAK_DETECT_TIME":1807,"HEAT_PEAK_DETECT_TIME":908})";

static std::vector<int> min_times() {
    return {minTimes.settings_choice, minTimes.MIN_COOL_OFF_TIME, minTimes.MIN_HEAT_OFF_TIME, minTimes.MIN_COOL_ON_TIME,
            minTimes.MIN_HEAT_ON_TIME, minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT, minTimes.MIN_SWITCH_TIME,
            minTimes.COOL_PEAK_DETECT_TIME, minTimes.HEAT_PEAK_DETECT_TIME};
}

static void test_min_times_are_applied_and_kept() {
    Fermentrack server;
    boot(server);
    const std::vector<int> before = min_times();
    server.mt = MIN_TIMES;
    server.flags["updated_mt"] = true;
    run_for(60);
    const std::vector<int> expected = {MIN_TIMES_CUSTOM, 301, 302, 183, 184, 605, 606, 1807, 908};
    assert(min_times() == expected);
    assert(!server.flags["updated_mt"]);
    minTimes = MinTimes();
    minTimes.loadFromFilesystem(); // As after a restart
    assert(min_times() == expected);
    assert(count("PUT", "/fullconfig/") >= 1); // The server is told what is in use now
}

static void test_bad_min_times_change_nothing() {
    std::vector<std::string> bad = {"{}", "[]", "null", "[1,2,3]", "\"300\""};
    for (const char* value : {"-1", "65536", "300.5", "null", "\"300\"", "true", "{}", "[]"}) {
        std::string times = MIN_TIMES; // The last of them is wrong
        times.replace(times.find("908"), 3, value);
        bad.push_back(times);
    }
    std::string missing = MIN_TIMES;
    missing.replace(missing.find("MIN_COOL_OFF_TIME"), 17, "UNKNOWN");
    bad.push_back(missing);
    for (const std::string& times : bad) {
        Fermentrack server;
        boot(server);
        const std::vector<int> before = min_times();
        server.mt = times;
        server.flags["updated_mt"] = true;
        run_for(60);
        assert(min_times() == before);
        assert(!server.flags["updated_mt"]); // Or the same bad times would be fetched forever
    }
}

// Saving Fermentrack's form without a change must not turn the preset into a custom one.
static void test_unchanged_min_times_keep_the_preset() {
    Fermentrack server;
    boot(server);
    minTimes.settings_choice = MIN_TIMES_LOW_DELAY;
    minTimes.setDefaults();
    JsonDocument doc;
    minTimes.toJson(doc);
    serializeJson(doc, server.mt);
    server.flags["updated_mt"] = true;
    run_for(60);
    assert(minTimes.settings_choice == MIN_TIMES_LOW_DELAY);
    assert(!server.flags["updated_mt"]);
}

// --- Extended settings ----------------------------------------------------------

static const std::vector<int> GLYCOL_TIMES = {MIN_TIMES_GLYCOL, 300, 30, 180, 10, 600, 60, 1800, 900};
static const std::vector<int> COMPRESSOR_TIMES = {MIN_TIMES_DEFAULT, 300, 300, 180, 180, 600, 600, 1800, 900};

static bool is_push(const Request& request) {
    return request.method == "PUT" && request.url.find("/fullconfig/") != std::string::npos;
}

static JsonDocument last_push() {
    for (auto request = requests.rbegin(); request != requests.rend(); ++request)
        if (is_push(*request)) {
            JsonDocument doc;
            assert(!deserializeJson(doc, request->body));
            return doc;
        }
    assert(!"Nothing was pushed");
    return JsonDocument();
}

static ExtendedSettings saved_extended_settings() {
    ExtendedSettings saved;
    saved.loadFromFilesystem();
    return saved;
}

static void test_glycol_mode_is_applied_and_reported() {
    for (bool on : {true, false}) {
        Fermentrack server;
        boot(server);
        extendedSettings.setGlycol(!on);
        tempControl.cs.mode = Modes::beerConstant;
        run_for(40); // Past the push that follows a restart
        requests.clear();
        server.es = on ? R"({"glycol":true,"invertTFT":false})" : R"({"glycol":false,"invertTFT":false})";
        server.flags["updated_es"] = true;
        const uint64_t asked = now_ms();
        while (extendedSettings.glycol != on || count("PUT", "/fullconfig/") == 0) {
            assert(now_ms() - asked < 35000); // Not left for the push every 5 minutes
            pass();
        }
        assert(tempControl.cs.mode == Modes::off);
        assert(min_times() == (on ? GLYCOL_TIMES : COMPRESSOR_TIMES));
        assert(saved_extended_settings().glycol == on);
        // The push comes after the ack, so Fermentrack can tell a refusal from a change still on its way.
        assert(!server.flags["updated_es"] && count("PATCH", "/messages/") == 1);
        assert(last_push()["es"]["glycol"] == on);

        // Once is enough. The mode chosen afterwards stays.
        tempControl.cs.mode = Modes::beerConstant;
        run_for(600);
        assert(count("GET", "/fullconfig/") == 1 && count("PATCH", "/messages/") == 1);
        assert(tempControl.cs.mode == Modes::beerConstant);
    }
}

// Until a change made here is pushed, Fermentrack has the old settings and could send those back.
static void test_failed_push_is_sent_again() {
    for (bool answered : {true, false}) {
        Fermentrack server;
        boot(server);
        run_for(40); // Past the push that follows a restart
        bool failing = true;
        respond = [&](const Request& request) {
            if (!failing || !is_push(request)) return server(request);
            Reply reply;
            reply.status = 500;
            reply.answered = answered;
            return reply;
        };
        extendedSettings.setGlycol(true);
        rest_handler.force_full_config_send = true; // As the web interface does
        requests.clear();
        run_for(600);
        assert(count("PUT", "/fullconfig/") >= 10);
        assert(count("PUT", "/fullconfig/") <= 40);
        assert(count("PUT", "/status/") >= 20);

        failing = false;
        requests.clear();
        run_for(35);
        assert(count("PUT", "/fullconfig/") == 1);
        assert(last_push()["es"]["glycol"] == true);
        run_for(240);
        assert(count("PUT", "/fullconfig/") == 1); // Back to every 5 minutes
    }
}

// It has nothing new, and during an outage every try takes time away from temperature control.
static void test_failed_regular_push_waits_for_the_next() {
    Fermentrack server;
    boot(server);
    run_for(40);
    respond = [&](const Request& request) {
        if (!is_push(request)) return server(request);
        Reply reply;
        reply.answered = false;
        return reply;
    };
    requests.clear();
    run_for(1200);
    assert(count("PUT", "/fullconfig/") >= 3);
    assert(count("PUT", "/fullconfig/") <= 4);
}

// The settings were already read for the push that is under way, so that one doesn't have the change.
static void test_change_during_a_push_is_pushed_too() {
    Fermentrack server;
    boot(server);
    run_for(40);
    int pushes = 0;
    respond = [&](const Request& request) {
        if (is_push(request) && ++pushes == 1) {
            extendedSettings.setGlycol(true);
            rest_handler.force_full_config_send = true;
        }
        return server(request);
    };
    rest_handler.force_full_config_send = true;
    run_for(10);
    assert(pushes == 2);
    assert(last_push()["es"]["glycol"] == true);
}

// Fermentrack stores what is pushed, so sending it again must not replace an edit made since the first try.
static void test_edit_during_a_failed_push_is_applied() {
    Fermentrack server;
    boot(server);
    run_for(40);
    bool failed = false;
    respond = [&](const Request& request) {
        if (!is_push(request)) return server(request);
        if (failed) {
            assert(tempControl.cc.Kp == stringToFixedPoint("9.0"));
            return server(request);
        }
        failed = true;
        Reply reply;
        reply.status = 500;
        return reply;
    };
    rest_handler.force_full_config_send = true;
    while (!failed) pass();
    requests.clear();
    server.cc.replace(server.cc.find("\"Kp\":7.0"), 8, "\"Kp\":9.0");
    server.flags["updated_cc"] = true;
    run_for(10); // Before the next status could tell the device about it
    assert(!server.flags["updated_cc"]);
    assert(count("PUT", "/fullconfig/") == 1);
}

// Fermentrack only shows the TFT settings if there is a TFT. run.py builds this for both types.
static void test_display_type_is_reported() {
    Fermentrack server;
    boot(server);
    run_for(40);
#ifdef BREWPI_TFT
    assert(last_push()["displayType"] == "tft");
#else
    assert(last_push()["displayType"] == "lcd");
#endif
}

static void test_other_extended_settings_are_kept() {
    Fermentrack server;
    boot(server);
    extendedSettings.largeTFT = extendedSettings.resetScreenOnPin = true;
    extendedSettings.glycolCoolingAlgorithm = GlycolCooling::Algorithm::PulseDose;
    server.es = R"({"glycol":true,"invertTFT":true,"unknown":1})";
    server.flags["updated_es"] = true;
    run_for(60);
    for (const ExtendedSettings& settings : {extendedSettings, saved_extended_settings()}) {
        assert(settings.glycol && settings.largeTFT && settings.resetScreenOnPin && settings.invertTFT);
        assert(settings.glycolCoolingAlgorithm == GlycolCooling::Algorithm::PulseDose);
    }
}

static void test_bad_extended_settings_change_nothing() {
    for (const char* settings : {"{}", "null", "[]", "true", R"({"glycol":1})", R"({"glycol":"true"})", R"({"glycol":null})",
                                 R"({"glycol":true,"largeTFT":1})", R"({"glycol":true,"glycolCoolingAlgorithm":"unknown"})",
                                 R"({"glycol":false})"}) {
        Fermentrack server;
        boot(server);
        tempControl.cs.mode = Modes::beerConstant;
        const std::vector<int> before = min_times();
        server.es = settings;
        server.flags["updated_es"] = true;
        run_for(60);
        assert(!extendedSettings.glycol && !extendedSettings.largeTFT);
        assert(tempControl.cs.mode == Modes::beerConstant && min_times() == before);
        assert(!server.flags["updated_es"]); // Or the same settings would be fetched forever
        assert(count("GET", "/fullconfig/") == 1);
        assert(last_push()["es"]["glycol"] == false);
    }
    // A server that sets the flag without having the settings
    Fermentrack server;
    boot(server);
    server.config_reply = [](Reply& reply) { reply.body = R"({"success":true,"config":{"cc":{},"mt":{},"devices":[]}})"; };
    server.flags["updated_es"] = true;
    run_for(60);
    assert(!extendedSettings.glycol && !server.flags["updated_es"]);
}

// A change of glycol mode resets the minimum times, so any that were set after it must be applied after it.
static void test_min_times_are_applied_after_a_change_of_glycol_mode() {
    for (bool on : {true, false}) {
        for (bool custom_in_use : {true, false}) {
            for (bool updated : {true, false}) {
                Fermentrack server;
                boot(server);
                extendedSettings.setGlycol(!on);
                if (custom_in_use) {
                    minTimes.settings_choice = MIN_TIMES_CUSTOM;
                    minTimes.MIN_COOL_OFF_TIME = 31;
                }
                server.es = on ? R"({"glycol":true,"invertTFT":false})" : R"({"glycol":false,"invertTFT":false})";
                server.mt = MIN_TIMES; // Always sent, but only to be used if they were updated
                server.flags["updated_es"] = true;
                server.flags["updated_mt"] = updated;
                run_for(60);
                const std::vector<int> expected = updated
                    ? std::vector<int>{MIN_TIMES_CUSTOM, 301, 302, 183, 184, 605, 606, 1807, 908}
                    : on ? GLYCOL_TIMES : COMPRESSOR_TIMES;
                assert(extendedSettings.glycol == on);
                assert(min_times() == expected);
                assert(count("GET", "/fullconfig/") == 1); // Both at once
                assert(!server.flags["updated_es"] && !server.flags["updated_mt"]);
                assert(last_push()["mt"]["MIN_COOL_OFF_TIME"] == expected[1]);
                minTimes = MinTimes();
                minTimes.loadFromFilesystem(); // As after a restart
                assert(min_times() == expected);
            }
        }
    }
}

// Fermentrack sends the extended settings as a whole, so glycol mode comes along when only another one was changed.
static void test_unchanged_glycol_mode_keeps_min_times_and_mode() {
    for (bool on : {true, false}) {
        for (MinTimesSettingsChoice choice : {MIN_TIMES_DEFAULT, MIN_TIMES_LOW_DELAY, MIN_TIMES_CUSTOM, MIN_TIMES_GLYCOL}) {
            Fermentrack server;
            boot(server);
            extendedSettings.setGlycol(on);
            minTimes.settings_choice = choice;
            minTimes.setDefaults();
            if (choice == MIN_TIMES_CUSTOM) {
                minTimes.MIN_COOL_OFF_TIME = 31;
                minTimes.MIN_SWITCH_TIME = 77;
            }
            minTimes.storeToFilesystem();
            tempControl.cs.mode = Modes::beerConstant;
            const std::vector<int> before = min_times();
            const bool invert = !extendedSettings.invertTFT;
            server.es = std::string(R"({"glycol":)") + (on ? "true" : "false") + R"(,"invertTFT":)" + (invert ? "true}" : "false}");
            server.flags["updated_es"] = true;
            run_for(60);
            assert(extendedSettings.invertTFT == invert && extendedSettings.glycol == on);
            assert(min_times() == before && tempControl.cs.mode == Modes::beerConstant);
            minTimes = MinTimes();
            minTimes.loadFromFilesystem(); // As after a restart
            assert(min_times() == before);
        }
    }
}

// A reset leaves the extended settings alone, so it does not replace this change either.
static void test_extended_settings_are_applied_after_a_reset() {
    for (const char* action : {"reset_eeprom", "default_cc", "default_cs"}) {
        Fermentrack server;
        boot(server);
        server.es = R"({"glycol":true,"invertTFT":false})";
        server.flags[action] = server.flags["updated_es"] = true;
        run_for(60);
        assert(extendedSettings.glycol);
        assert(!server.flags[action] && !server.flags["updated_es"]);
    }
}

// The setpoint is for a fridge. Beer constant mode would chill the beer to it.
static void test_fridge_constant_does_not_reach_the_beer() {
    for (char mode : {Modes::beerConstant, Modes::beerProfile, Modes::off}) {
        Fermentrack server;
        boot(server);
        extendedSettings.setGlycol(true);
        tempControl.cs.mode = mode;
        tempControl.cs.beerSetting = tempFrom("68.00 F");
        server.mode = "f";
        server.setpoint = "34.00 F";
        server.flags["refresh_config"] = true;
        run_for(60);
        assert(tempControl.cs.mode == mode && tempControl.cs.beerSetting == tempFrom("68.00 F"));
        assert(!server.flags["refresh_config"]); // The rest of the reply still counts
        server.mode = "b";
        server.setpoint = "66.00 F";
        run_for(30);
        assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == tempFrom("66.00 F"));
    }
    // It still works with a fridge.
    Fermentrack server;
    boot(server);
    server.mode = "f";
    server.setpoint = "34.00 F";
    run_for(30);
    assert(tempControl.cs.mode == Modes::fridgeConstant && tempControl.cs.fridgeSetting == tempFrom("34.00 F"));
}

static bool restarts_within(unsigned seconds) {
    try {
        run_for(seconds);
    } catch (const Restart&) {
        return true;
    }
    return false;
}

// Fermentrack sends a mode only once, in the reply to the next status push. Returns once it did.
static void send_mode_once(Fermentrack& server, const char* mode, const char* setpoint) {
    run_for(1);
    server.mode = mode;
    server.setpoint = setpoint;
    requests.clear();
    while (count("PUT", "/status/") == 0) pass();
    server.mode = server.setpoint = "";
}

static void change_glycol(Fermentrack& server, bool on) {
    server.es = on ? R"({"glycol":true,"invertTFT":false})" : R"({"glycol":false,"invertTFT":false})";
    server.flags["updated_es"] = true;
}

static temperature setpoint_in_use() {
    return tempControl.cs.mode == Modes::fridgeConstant ? tempControl.cs.fridgeSetting : tempControl.cs.beerSetting;
}

// A change of glycol mode turns temperature control off, so a mode chosen after it must be applied after it.
static void test_mode_is_applied_after_a_change_of_glycol_mode() {
    for (bool on : {true, false}) {
        for (char before : {Modes::off, Modes::beerConstant, Modes::beerProfile}) {
            for (const char* mode : {"b", "p", "f"}) {
                if (on && *mode == Modes::fridgeConstant) continue; // Glycol mode does not have it
                for (int failures : {0, 1, 2}) { // Of each request that comes in between
                    Fermentrack server;
                    boot(server);
                    extendedSettings.setGlycol(!on);
                    tempControl.cs.mode = before;
                    tempControl.cs.beerSetting = tempFrom("60.00 F");
                    run_for(40);
                    change_glycol(server, on);
                    int message_failures = failures, config_failures = failures;
                    respond = [&](const Request& request) {
                        Reply reply = server(request);
                        if (request.method == "GET" && (request.url.find("/messages/") != std::string::npos
                                                        ? message_failures-- : config_failures--) > 0) reply.status = 500;
                        return reply;
                    };
                    send_mode_once(server, mode, "66.00 F");
                    const uint64_t sent = now_ms();
                    while (extendedSettings.glycol != on) {
                        // Until then it is for the other type of cooling
                        assert(tempControl.cs.mode == before && setpoint_in_use() == tempFrom("60.00 F"));
                        assert(now_ms() - sent < 35000);
                        pass();
                    }
                    pass();
                    assert(tempControl.cs.mode == *mode && setpoint_in_use() == tempFrom("66.00 F"));
                    if (failures == 0) {
                        assert(now_ms() - sent < 1000);
                        // Fermentrack ends the profile if it hears about another mode in between
                        assert(count("PUT", "/status/") == 2);
                        JsonDocument status;
                        for (const Request& request : requests)
                            if (request.url.find("/status/") != std::string::npos) assert(!deserializeJson(status, request.body));
                        assert(status["mode"] == mode);
                    }
                    run_for(120);
                    assert(tempControl.cs.mode == *mode && setpoint_in_use() == tempFrom("66.00 F"));
                    assert(!server.flags["updated_es"] && saved_extended_settings().glycol == on);
                }
            }
        }
    }
}

// The order is: extended settings, minimum times, mode.
static void test_mode_is_applied_after_minimum_times() {
    for (bool glycol_changes : {true, false}) {
        for (int config_failures : {0, 1}) {
            Fermentrack server;
            boot(server);
            extendedSettings.setGlycol(glycol_changes);
            tempControl.cs.mode = Modes::beerConstant;
            tempControl.cs.beerSetting = tempFrom("60.00 F");
            run_for(40);
            if (glycol_changes) change_glycol(server, false);
            server.mt = MIN_TIMES;
            server.flags["updated_mt"] = true;
            int failures = config_failures;
            server.config_reply = [&](Reply& reply) { if (failures-- > 0) reply.status = 500; };
            send_mode_once(server, "f", "40.00 F");
            const uint64_t sent = now_ms();
            while (minTimes.MIN_COOL_OFF_TIME != 301) {
                assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == tempFrom("60.00 F"));
                assert(now_ms() - sent < 35000);
                pass();
            }
            pass();
            run_for(120);
            assert(!extendedSettings.glycol && minTimes.settings_choice == MIN_TIMES_CUSTOM && minTimes.MIN_COOL_OFF_TIME == 301);
            assert(tempControl.cs.mode == Modes::fridgeConstant && tempControl.cs.fridgeSetting == tempFrom("40.00 F"));
            assert(!server.flags["updated_es"] && !server.flags["updated_mt"]);
        }
    }
}

// Extended settings that change nothing, or are refused, don't get in the way of a mode either.
static void test_mode_is_applied_whatever_the_messages_are() {
    for (const char* settings : {R"({"glycol":false,"invertTFT":true})", R"({"glycol":1})", ""}) {
        Fermentrack server;
        boot(server);
        run_for(40);
        server.es = settings;
        server.flags[*settings ? "updated_es" : "updated_cc"] = true;
        send_mode_once(server, "f", "40.00 F");
        run_for(2);
        assert(tempControl.cs.mode == Modes::fridgeConstant && tempControl.cs.fridgeSetting == tempFrom("40.00 F"));
        assert(extendedSettings.invertTFT == (server.es.find("invertTFT") != std::string::npos));
    }
    // Nothing to wait for
    Fermentrack server;
    boot(server);
    run_for(40);
    send_mode_once(server, "b", "66.00 F");
    assert(tempControl.cs.mode == Modes::beerConstant && tempControl.cs.beerSetting == tempFrom("66.00 F"));
}

static void test_off_does_not_wait() {
    Fermentrack server;
    boot(server);
    tempControl.cs.mode = Modes::beerConstant;
    run_for(40);
    change_glycol(server, true);
    server.messages_status = 500;
    send_mode_once(server, "b", "66.00 F");
    assert(tempControl.cs.mode == Modes::beerConstant);
    send_mode_once(server, "o", "68.00 F");
    assert(tempControl.cs.mode == Modes::off);
    server.messages_status = 200;
    run_for(120);
    assert(extendedSettings.glycol && tempControl.cs.mode == Modes::off); // Nor does the earlier one come back
}

// Fermentrack does this by itself when a profile is gone. The change of glycol mode still has to end in off.
static void test_end_of_a_profile_does_not_undo_a_change_of_glycol_mode() {
    Fermentrack server;
    boot(server);
    tempControl.cs.mode = Modes::beerProfile;
    run_for(40);
    change_glycol(server, true);
    send_mode_once(server, "b", "");
    run_for(120);
    assert(extendedSettings.glycol && tempControl.cs.mode == Modes::off);
}

static void test_waiting_mode_is_applied_before_a_restart_or_reset() {
    for (bool glycol_changes : {true, false}) {
        for (const char* action : {"restart_device", "reset_eeprom", "default_cs"}) {
            Fermentrack server;
            boot(server);
            run_for(40);
            if (glycol_changes) change_glycol(server, true);
            server.flags[action] = true;
            send_mode_once(server, "b", "66.00 F");
            const bool restarts = !strcmp(action, "restart_device");
            assert(restarts_within(20) == restarts);
            assert(extendedSettings.glycol == glycol_changes && !server.flags[action]);
            assert(tempControl.cs.mode == (restarts ? Modes::beerConstant : Modes::off));
        }
    }
    // A config that can't be fetched does not stop someone from restarting the controller.
    Fermentrack server;
    boot(server);
    run_for(40);
    change_glycol(server, true);
    server.flags["restart_device"] = true;
    server.config_reply = [](Reply& reply) { reply.status = 500; };
    send_mode_once(server, "b", "66.00 F");
    assert(restarts_within(20));
}

static void test_restart_waits_for_its_acknowledgement() {
    Fermentrack server;
    boot(server);
    server.flags["restart_device"] = true;
    server.patch_status = 500;
    // Restarting now would find the same message after the restart, and so on without end.
    assert(!restarts_within(300));
    assert(count("PATCH", "/messages/") >= 5);
    assert(count("PATCH", "/messages/") <= 16);
    assert(count("PUT", "/status/") >= 10);
    server.patch_status = 200;
    assert(restarts_within(35));
    assert(!server.flags["restart_device"]);
    reboot();
    assert(!restarts_within(120));
}

static void test_restart_pending_through_an_outage() {
    Fermentrack server;
    boot(server);
    run_for(20);
    server.flags["restart_device"] = true;
    while (count("GET", "/messages/") < 2) pass(); // Read, but not acknowledged yet
    server.down = true;
    assert(!restarts_within(300));
    server.down = false;
    assert(restarts_within(35));
    reboot();
    assert(!restarts_within(120));
}

// The server did clear the message, but its answer never arrived.
static void test_restart_with_a_lost_reply_still_happens_once() {
    Fermentrack server;
    boot(server);
    server.flags["restart_device"] = true;
    server.flags["refresh_config"] = true; // Keeps the messages being fetched
    bool lost = false;
    respond = [&](const Request& request) {
        Reply reply = server(request);
        if (request.method == "PATCH" && !lost) {
            lost = true;
            reply.answered = false;
            rest_handler.force_status_send = true; // So the messages are read again before the next try
        }
        return reply;
    };
    assert(restarts_within(60));
    assert(!server.flags["restart_device"]);
    reboot();
    assert(!restarts_within(120));
}

static void test_wifi_reset_waits_for_its_acknowledgement() {
    Fermentrack server;
    boot(server);
    server.flags["reset_connection"] = true;
    server.patch_status = 500;
    assert(!restarts_within(120));
    assert(wifi_resets == 0);
    assert(upstreamSettings.isRegistered());
    server.patch_status = 200;
    assert(restarts_within(35));
    assert(wifi_resets == 1);
    assert(!upstreamSettings.isRegistered());
    assert(!server.flags["reset_connection"]);
}

static void test_factory_reset_runs_once() {
    Fermentrack server;
    boot(server);
    server.flags["reset_eeprom"] = server.flags["updated_cc"] = true;
    server.patch_status = 500;
    run_for(120);
    assert(factory_resets == 0);
    server.patch_status = 200;
    run_for(600);
    assert(factory_resets == 1);
    assert(!server.flags["reset_eeprom"] && !server.flags["updated_cc"]);
}

static void test_default_resets_run_once() {
    Fermentrack server;
    boot(server);
    server.flags["default_cc"] = server.flags["default_cs"] = true;
    server.patch_status = 500;
    tempControl.cc.Kp = stringToFixedPoint("9.0");
    tempControl.cs.mode = Modes::fridgeConstant;
    run_for(120);
    assert(tempControl.cc.Kp == stringToFixedPoint("9.0"));
    assert(tempControl.cs.mode == Modes::fridgeConstant);
    server.patch_status = 200;
    run_for(35);
    assert(tempControl.cc.Kp == stringToFixedPoint("5.0"));
    assert(tempControl.cs.mode == Modes::off);
    assert(!server.flags["default_cc"] && !server.flags["default_cs"]);
    // What the user enters afterwards stays.
    tempControl.cc.Kp = stringToFixedPoint("9.0");
    run_for(120);
    assert(tempControl.cc.Kp == stringToFixedPoint("9.0"));
}

// A restart after a default reset must not bring the old values back.
static void test_default_resets_are_saved() {
    Fermentrack server;
    boot(server);
    tempControl.cc.Kp = stringToFixedPoint("9.0");
    tempControl.cc.beerFastFilter = 6;
    TempControl::storeConstants();
    tempControl.cs.mode = Modes::fridgeConstant;
    tempControl.cs.fridgeSetting = tempFrom("40.0");
    TempControl::storeSettings();
    TempControl::initFilters();
    server.flags["default_cc"] = server.flags["default_cs"] = true;
    run_for(60);
    assert(!server.flags["default_cc"] && !server.flags["default_cs"]);
    assert(tempControl.beerSensor->fast == ControlConstants().beerFastFilter);
    tempControl.cc.loadFromFilesystem();
    tempControl.cs.loadFromFilesystem();
    assert(tempControl.cc.Kp == stringToFixedPoint("5.0"));
    assert(tempControl.cc.beerFastFilter == ControlConstants().beerFastFilter);
    assert(tempControl.cs.mode == Modes::off);
}

static void test_filters_are_kept() {
    Fermentrack server;
    boot(server);
    server.cc.replace(server.cc.find("\"beerFastFilt\":3"), 16, "\"beerFastFilt\":5");
    server.cc.replace(server.cc.find("\"fridgeSlopeFilt\":3"), 19, "\"fridgeSlopeFilt\":2");
    server.flags["updated_cc"] = true;
    run_for(60);
    assert(tempControl.cc.beerFastFilter == 5 && tempControl.cc.fridgeSlopeFilter == 2);
    assert(tempControl.beerSensor->fast == 5 && tempControl.fridgeSensor->slope == 2);
    tempControl.cc.setDefaults();
    tempControl.cc.loadFromFilesystem();
    assert(tempControl.cc.beerFastFilter == 5 && tempControl.cc.fridgeSlopeFilter == 2);
}

// What one server asked for is not carried out for the next one.
static void test_messages_end_with_the_registration() {
    for (const char* flag : {"reset_eeprom", "restart_device", "refresh_config"}) {
        Fermentrack old_server, new_server;
        boot(old_server);
        old_server.flags[flag] = true;
        old_server.patch_status = 500;
        run_for(60);
        assert(count("PATCH", "/messages/") >= 1);
        // As the settings page does it
        upstreamSettings.deviceID[0] = upstreamSettings.apiKey[0] = '\0';
        strcpy(upstreamSettings.username, "brewer");
        rest_handler.force_register_attempt = true;
        respond = [&](const Request& request) { return new_server(request); };
        requests.clear();
        run_for(120);
        assert(count("PUT", "/register/") == 1 && upstreamSettings.isRegistered());
        assert(count("PATCH", "/messages/") == 0 && factory_resets == 0);
    }
}

// --- Registration ---------------------------------------------------------------

static UpstreamSettings::upstreamRegErrorT register_with(const std::function<void(Reply&)>& answer) {
    Fermentrack server;
    boot(server);
    server.register_reply = answer;
    upstreamSettings.deviceID[0] = upstreamSettings.apiKey[0] = '\0';
    strcpy(upstreamSettings.username, "brewer");
    upstreamSettings.upstreamRegistrationError = UpstreamSettings::upstreamRegErrorT::NOT_ATTEMPTED_REGISTRATION;
    run_for(10);
    assert(count("PUT", "/register/") == 1);
    return upstreamSettings.upstreamRegistrationError;
}

static void test_registration_reports_why_it_failed() {
    using Error = UpstreamSettings::upstreamRegErrorT;
    assert(register_with(nullptr) == Error::NO_ERROR);
    assert(upstreamSettings.isRegistered());
    assert(!strcmp(upstreamSettings.deviceID, DEVICE_ID) && !strcmp(upstreamSettings.apiKey, API_KEY));
    for (int code = 1; code <= 7; code++) {
        const Error error = register_with([code](Reply& reply) {
            reply.status = 400;
            reply.body = R"({"success":false,"message":"Refused","msg_code":)" + std::to_string(code) + "}";
        });
        assert(int(error) == code);
        assert(!upstreamSettings.isRegistered());
        assert(!strcmp(upstreamSettings.username, "brewer")); // Kept for the next attempt
    }
}

static void test_unusable_registration_reply_is_an_endpoint_error() {
    const std::string id = std::string("\"") + DEVICE_ID + "\"", long_id = "\"" + std::string(40, 'a') + "\"";
    std::vector<std::string> bodies = {
        "", "<html>", "[]", R"({"success":true})", R"({"success":false})",
        R"({"success":false,"msg_code":0})", R"({"success":false,"msg_code":8})", R"({"success":false,"msg_code":257})",
        R"({"success":false,"msg_code":"3"})", R"({"success":true,"deviceID":null,"apiKey":null})",
        R"({"success":true,"deviceID":)" + id + R"(,"apiKey":""})",
        R"({"success":true,"deviceID":)" + long_id + R"(,"apiKey":)" + id + "}",
        R"({"success":true,"deviceID":)" + id + R"(,"apiKey":)" + long_id + "}",
    };
    for (int status : {200, 400})
        for (const std::string& body : bodies) {
            const auto error = register_with([&](Reply& reply) { reply.status = status; reply.body = body; });
            assert(error == UpstreamSettings::upstreamRegErrorT::REGISTRATION_ENDPOINT_ERR);
            assert(!upstreamSettings.isRegistered());
        }
    assert(register_with([](Reply& reply) { reply.answered = false; }) ==
           UpstreamSettings::upstreamRegErrorT::REGISTRATION_ENDPOINT_ERR);
}

// --- Values of the wrong kind ---------------------------------------------------

static std::string constants_with(const std::string& key, const std::string& value) {
    JsonDocument doc;
    assert(!deserializeJson(doc, CONSTANTS));
    assert(!doc[key].isUnbound());
    doc[key] = serialized(value);
    std::string text;
    serializeJson(doc, text);
    return text;
}

static std::string constants_in_use() {
    const ControlConstants& cc = tempControl.cc;
    std::string text;
    for (int value : {int(cc.tempFormat), int(cc.tempSettingMin), int(cc.tempSettingMax), int(cc.pidMax), int(cc.Kp), int(cc.Ki),
                      int(cc.Kd), int(cc.iMaxError), int(cc.idleRangeHigh), int(cc.idleRangeLow), int(cc.heatingTargetUpper),
                      int(cc.heatingTargetLower), int(cc.coolingTargetUpper), int(cc.coolingTargetLower),
                      int(cc.maxHeatTimeForEstimate), int(cc.maxCoolTimeForEstimate), int(cc.fridgeFastFilter),
                      int(cc.fridgeSlowFilter), int(cc.fridgeSlopeFilter), int(cc.beerFastFilter), int(cc.beerSlowFilter),
                      int(cc.beerSlopeFilter), int(cc.lightAsHeater), int(cc.rotaryHalfSteps),
                      int(beer_sensor.fast), int(beer_sensor.slow), int(beer_sensor.slope),
                      int(fridge_sensor.fast), int(fridge_sensor.slow), int(fridge_sensor.slope)})
        text += std::to_string(value) + " ";
    return text;
}

static void apply_constants(const std::string& cc, bool from_defaults) {
    Fermentrack server;
    if (from_defaults) boot(server);
    respond = [&server](const Request& request) { return server(request); };
    server.cc = cc;
    server.flags["updated_cc"] = true;
    run_for(60);
    assert(!server.flags["updated_cc"]); // Asking again would only bring the same value
}

// A bad field keeps the value in use. The good ones next to it still apply.
static void test_bad_constants_are_left_alone() {
    JsonDocument doc;
    assert(!deserializeJson(doc, CONSTANTS));
    int checked = 0;
    for (JsonPair pair : doc.as<JsonObject>()) {
        const std::string key = pair.key().c_str();
        std::vector<std::string> bad = {"null", "[]", "{}", "\"\"", "\"None\"", "[1]"};
        if (pair.value().is<bool>()) bad.push_back("\"false\"");
        else if (pair.value().is<const char*>()) bad.insert(bad.end(), {"1", "true"});
        else bad.insert(bad.end(), {"true", "1e999", "\"nan\"", "\"1e3\"", "\"12abc\"", "\"-\"", "\".\""});
        for (const std::string& value : bad) {
            apply_constants(CONSTANTS, true);
            apply_constants(CONSTANTS, false); // The unit comes last, so it counts from the second time on
            const std::string good = constants_in_use();
            apply_constants(constants_with(key, value), false);
            if (constants_in_use() != good) std::cout << "  " << key << " = " << value << std::endl;
            assert(constants_in_use() == good);
            checked++;
        }
    }
    assert(checked > 200);
}

static void test_numbers_may_be_text() {
    apply_constants(constants_with("Kp", "\"-7.25\""), true);
    assert(tempControl.cc.Kp == stringToFixedPoint("-7.25"));
    apply_constants(constants_with("tempSetMax", "\"30.0 C\""), true);
    assert(tempControl.cc.tempSettingMax == tempFrom("30.0 C"));
}

static void test_bad_setpoint_is_left_alone() {
    for (const char* setpoint : {"None", "null", "nan F", "F", "", "-", "68.00 K", "68,5", "1e2"})
        for (char mode : {char(Modes::beerProfile), char(Modes::beerConstant), char(Modes::fridgeConstant)}) {
            Fermentrack server;
            boot(server);
            tempControl.cs.mode = mode;
            tempControl.cs.beerSetting = tempControl.cs.fridgeSetting = tempFrom("65.00 F");
            respond = [&](const Request& request) {
                Reply reply = server(request);
                if (request.url.find("/status/") != std::string::npos)
                    reply.body = std::string(R"({"success":true,"has_messages":false,"updated_setpoint":")") + setpoint + "\"}";
                return reply;
            };
            Log.warnings = 0;
            run_for(60);
            assert(tempControl.cs.beerSetting == tempFrom("65.00 F"));
            assert(tempControl.cs.fridgeSetting == tempFrom("65.00 F"));
            assert(Log.warnings == 0); // "None" is normal, and comes with every reply
        }
}

// The mode that came with it still applies.
static void test_setpoint_outside_the_limits_is_logged_and_left_alone() {
    for (const char* setpoint : {"22.90 F", "113.10 F", "-5.10 C", "45.10 C", "20", "99999.00 F"}) // Fahrenheit without a unit
        for (char mode : {char(Modes::beerProfile), char(Modes::beerConstant), char(Modes::fridgeConstant)}) {
            Fermentrack server;
            boot(server);
            tempControl.cc.tempFormat = 'F';
            tempControl.cs.mode = Modes::off;
            tempControl.cs.beerSetting = tempControl.cs.fridgeSetting = tempFrom("65.00 F");
            server.mode = std::string(1, mode);
            server.setpoint = setpoint;
            Log.warnings = 0;
            run_for(60);
            assert(tempControl.cs.mode == mode);
            assert(tempControl.cs.beerSetting == tempFrom("65.00 F"));
            assert(tempControl.cs.fridgeSetting == tempFrom("65.00 F"));
            assert(Log.warnings > 0 && Log.warnings == count("PUT", "/status/")); // One for each reply
        }
}

static void test_good_setpoints_are_applied() {
    for (const char* setpoint : {"68.00 F", "20.00 C", "-1.5 C", "20.5", "23.00 F", "113.00 F", "-5.00 C", "45.00 C"}) {
        Fermentrack server;
        boot(server);
        tempControl.cs.mode = Modes::beerConstant;
        server.setpoint = setpoint;
        run_for(60);
        assert(tempControl.cs.beerSetting == tempFrom(setpoint));
    }
}

// Extra spaces and zeros do not change what was meant
static void test_padded_setpoints_are_applied() {
    for (const char* setpoint : {" 68.00 F", "68.00 F ", "00000000000000000068.00 F"}) {
        Fermentrack server;
        boot(server);
        tempControl.cs.mode = Modes::beerConstant;
        server.setpoint = setpoint;
        run_for(60);
        assert(tempControl.cs.beerSetting == tempFrom("68.00 F"));
    }
}

static void test_bad_devices_are_skipped() {
    const std::string good = R"({"i":3,"c":1,"b":1,"f":9,"h":2,"j":" 0.500","a":"28FF641F0016034F"})";
    const std::string good_pin = R"({"i":4,"c":1,"b":0,"f":3,"h":1,"x":1,"p":25})";
    const std::string good_plug = R"({"i":5,"c":1,"b":0,"f":2,"h":7,"a":"0C:80:63:11:22:33","n":""})";
    const std::string removed = R"({"i":6,"c":0,"b":0,"f":0,"h":1,"x":1,"p":26})";
    auto with = [](std::string device, const std::string& from, const std::string& to) {
        assert(device.find(from) != std::string::npos);
        return device.replace(device.find(from), from.size(), to);
    };
    std::vector<std::string> bad = {"null", "3", "[]", "\"text\"", "{}", with(good, "\"i\":3", "\"i\":null"),
                                    with(good, "\"i\":3", "\"i\":\"3\""), with(good, "\"i\":3", "\"i\":-1")};
    for (const char* field : {"\"c\":1", "\"b\":1", "\"f\":9", "\"h\":2"})
        for (const char* value : {"null", "\"1\"", "1.5", "-1", "300", "true"})
            bad.push_back(with(good, field, std::string(field, 4) + value));
    for (const char* value : {"null", "28", "\"\"", "\"28FF\"", "\"28FF641F0016034G\""})
        bad.push_back(with(good, "\"28FF641F0016034F\"", value));
    for (const char* value : {"null", "true", "1e999", "\"\"", "\" \"", "\"None\""})
        bad.push_back(with(good, "\" 0.500\"", value));
    for (const char* value : {"null", "\"25\"", "-1", "300"}) bad.push_back(with(good_pin, "25", value));
    for (const char* value : {"null", "[]", "\"\""}) bad.push_back(with(good_pin, "\"x\":1", std::string("\"x\":") + value));
    for (const char* value : {"null", "1"}) {
        bad.push_back(with(good_plug, "\"0C:80:63:11:22:33\"", value));
        bad.push_back(with(good_plug, "\"n\":\"\"", std::string("\"n\":") + value));
    }
    std::string all = "[" + good;
    for (const std::string& device : bad) all += "," + device;
    all += "," + good_pin + "," + good_plug + "," + removed + "]";

    Fermentrack server;
    boot(server);
    server.devices = all;
    server.flags["updated_devices"] = true;
    run_for(60);
    for (const std::string& device : deviceManager.updated)
        if (device != good && device != good_pin && device != good_plug && device != removed) std::cout << "  " << device << std::endl;
    assert((deviceManager.updated == std::vector<std::string>{good, good_pin, good_plug, removed}));
    assert(!server.flags["updated_devices"]);
}

int main(int argc, char** argv) {
    const struct { const char* name; void (*run)(); } tests[] = {
#define TEST(name) {#name, name}
        TEST(test_dead_server_leaves_time_for_control),
        TEST(test_unusable_config_is_not_fetched_in_a_loop),
        TEST(test_failed_message_fetch_waits_and_recovers),
        TEST(test_failed_acknowledgement_waits_and_is_sent_again),
        TEST(test_edit_during_a_failed_acknowledgement_is_applied),
        TEST(test_failed_acknowledgement_does_not_undo_a_reset),
        TEST(test_single_failure_is_retried_within_seconds),
        TEST(test_backoff_across_millisecond_rollover),
        TEST(test_profile_does_not_push_status_continuously),
        TEST(test_long_config_is_applied_whole),
        TEST(test_oversized_reply_is_refused),
        TEST(test_reply_without_memory_is_refused),
        TEST(test_cut_off_reply_is_refused),
        TEST(test_reply_without_a_length_is_used),
        TEST(test_min_times_are_applied_and_kept),
        TEST(test_bad_min_times_change_nothing),
        TEST(test_unchanged_min_times_keep_the_preset),
        TEST(test_glycol_mode_is_applied_and_reported),
        TEST(test_failed_push_is_sent_again),
        TEST(test_failed_regular_push_waits_for_the_next),
        TEST(test_change_during_a_push_is_pushed_too),
        TEST(test_edit_during_a_failed_push_is_applied),
        TEST(test_display_type_is_reported),
        TEST(test_other_extended_settings_are_kept),
        TEST(test_bad_extended_settings_change_nothing),
        TEST(test_min_times_are_applied_after_a_change_of_glycol_mode),
        TEST(test_unchanged_glycol_mode_keeps_min_times_and_mode),
        TEST(test_extended_settings_are_applied_after_a_reset),
        TEST(test_fridge_constant_does_not_reach_the_beer),
        TEST(test_mode_is_applied_after_a_change_of_glycol_mode),
        TEST(test_mode_is_applied_after_minimum_times),
        TEST(test_mode_is_applied_whatever_the_messages_are),
        TEST(test_off_does_not_wait),
        TEST(test_end_of_a_profile_does_not_undo_a_change_of_glycol_mode),
        TEST(test_waiting_mode_is_applied_before_a_restart_or_reset),
        TEST(test_restart_waits_for_its_acknowledgement),
        TEST(test_restart_pending_through_an_outage),
        TEST(test_restart_with_a_lost_reply_still_happens_once),
        TEST(test_wifi_reset_waits_for_its_acknowledgement),
        TEST(test_factory_reset_runs_once),
        TEST(test_default_resets_run_once),
        TEST(test_default_resets_are_saved),
        TEST(test_filters_are_kept),
        TEST(test_messages_end_with_the_registration),
        TEST(test_registration_reports_why_it_failed),
        TEST(test_unusable_registration_reply_is_an_endpoint_error),
        TEST(test_bad_constants_are_left_alone),
        TEST(test_numbers_may_be_text),
        TEST(test_bad_setpoint_is_left_alone),
        TEST(test_setpoint_outside_the_limits_is_logged_and_left_alone),
        TEST(test_good_setpoints_are_applied),
        TEST(test_padded_setpoints_are_applied),
        TEST(test_bad_devices_are_skipped),
    };
    for (const auto& test : tests) {
        if (argc > 1 && !strstr(test.name, argv[1])) continue; // Run one test by part of its name
        std::cout << "  " << test.name << std::endl;
        test.run();
    }
}
