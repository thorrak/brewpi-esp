#ifndef TPLINK_KASA_TPLINKKLAP_H
#define TPLINK_KASA_TPLINKKLAP_H

#include <string>
#include <stdint.h>
#include <stddef.h>

/**
 * KLAP is the authenticated/encrypted transport used by newer TP-Link Kasa
 * firmware in place of the legacy "XOR autokey" protocol on port 9999.
 *
 * It runs over plain HTTP (normally port 80):
 *   POST /app/handshake1   body: 16 random bytes (local seed)
 *                          reply: 16 byte remote seed + sha256 proof, plus a TP_SESSIONID cookie
 *   POST /app/handshake2   body: sha256 proof of the shared auth hash
 *   POST /app/request?seq= body: sha256 signature + AES-128-CBC ciphertext
 *
 * The auth hash is derived from the TP-Link (Kasa) cloud account the plug was
 * set up with. Two generations exist ("login version" 1 and 2) which differ
 * only in how the hashes are built.
 *
 * This is a port of python-kasa's kasa/transports/klaptransport.py.
 */

#define TPLINK_USERNAME_LEN 96

namespace KlapCrypto {
    constexpr size_t AUTH_HASH_V1_LEN = 16;   // md5(md5(username) + md5(password))
    constexpr size_t AUTH_HASH_V2_LEN = 32;   // sha256(sha1(username) + sha1(password))

    void auth_hash_v1(const char *username, const char *password, uint8_t out[AUTH_HASH_V1_LEN]);
    void auth_hash_v2(const char *username, const char *password, uint8_t out[AUTH_HASH_V2_LEN]);
}

/**
 * The TP-Link account the plugs are bound to. Only the e-mail address and the
 * derived auth hashes are kept - the password itself is never stored.
 */
struct KlapCredentials {
    char username[TPLINK_USERNAME_LEN] = {0};
    uint8_t hash_v1[KlapCrypto::AUTH_HASH_V1_LEN] = {0};
    uint8_t hash_v2[KlapCrypto::AUTH_HASH_V2_LEN] = {0};
    bool has_password = false;

    void set(const char *new_username, const char *password);
    void clear();
};


class KlapSession {
public:
    enum class Result : uint8_t {
        OK,
        UNREACHABLE,     // Could not complete the HTTP exchange (offline, timeout, ...)
        AUTH_FAILED,     // The device did not accept any of the auth hashes we know about
        PROTOCOL_ERROR   // The device answered, but not in a way we understand
    };

    void configure(uint32_t ip_network_order, uint16_t port, bool login_v2);

    /** Forget the current session. The next request() performs a new handshake. */
    void reset();
    bool established() const { return _established; }

    /**
     * Send `payload` (a JSON command) to the device and place the decrypted
     * reply in `response`. Performs the handshake first if needed.
     */
    Result request(const std::string &payload, std::string &response, const KlapCredentials &creds);

private:
    Result handshake(const KlapCredentials &creds);
    Result send_encrypted(const std::string &payload, std::string &response, int &http_status);
    void derive_session(const uint8_t *local_seed, const uint8_t *remote_seed, const uint8_t *auth_hash, size_t auth_len);

    uint32_t _ip = 0;
    uint16_t _port = 80;
    bool _v2 = false;

    bool _established = false;
    uint64_t _expires_at_ms = 0;
    char _session_id[72] = {0};

    uint8_t _key[16] = {0};
    uint8_t _iv[12] = {0};
    uint8_t _sig[28] = {0};
    uint32_t _seq = 0;   // Interpreted as a signed 32 bit value on the wire
};

#endif //TPLINK_KASA_TPLINKKLAP_H
