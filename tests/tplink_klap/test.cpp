// Drives the firmware's KLAP session against the simulated device in run.py.
//
// usage: test <port> <1|2> <username> <password> <ok|auth_failed|unreachable> <requests>

#include "TPLinkKlap.h"

#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int fail(const char *what, const std::string &detail = "") {
    fprintf(stderr, "FAILED: %s %s\n", what, detail.c_str());
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 7) return fail("usage");

    const uint16_t port = static_cast<uint16_t>(atoi(argv[1]));
    const bool login_v2 = atoi(argv[2]) == 2;
    const std::string expected = argv[5];
    const int requests = atoi(argv[6]);

    KlapCredentials credentials;
    credentials.set(argv[3], argv[4]);
    if (credentials.has_password != (argv[3][0] != '\0' || argv[4][0] != '\0')) return fail("credentials.set");

    in_addr loopback;
    inet_pton(AF_INET, "127.0.0.1", &loopback);

    KlapSession session;
    session.configure(loopback.s_addr, port, login_v2);
    if (session.established()) return fail("session established before any request");

    for (int i = 0; i < requests; i++) {
        // Vary the length so that payloads land on, and either side of, AES block boundaries
        const std::string payload = "{\"n\":" + std::to_string(i) + ",\"pad\":\"" + std::string(static_cast<size_t>(i) * 5, 'x') + "\"}";
        std::string response;
        const KlapSession::Result result = session.request(payload, response, credentials);

        if (expected == "auth_failed") {
            if (result != KlapSession::Result::AUTH_FAILED || session.established()) return fail("expected AUTH_FAILED");
            continue;
        }
        if (expected == "unreachable") {
            if (result != KlapSession::Result::UNREACHABLE || session.established()) return fail("expected UNREACHABLE");
            continue;
        }

        if (result != KlapSession::Result::OK) return fail("request", std::to_string(static_cast<int>(result)));
        if (response != "{\"echo\":" + payload + "}") return fail("response", response);
        if (!session.established()) return fail("session not established after a request");
    }

    // Pointing the session somewhere else has to drop it - it belongs to the device it was made with
    session.configure(loopback.s_addr, static_cast<uint16_t>(port + 1), login_v2);
    if (session.established()) return fail("session survived being reconfigured");

    return 0;
}
