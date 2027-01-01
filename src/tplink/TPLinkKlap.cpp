#include "TPLinkKlap.h"

#include <esp_http_client.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <lwip/ip4_addr.h>
#include <mbedtls/md.h>
#include <mbedtls/aes.h>

// mbedTLS must be seen here with the same configuration that ESP-IDF built it with, as that decides both the layout of
// its context structs and which functions exist. That comes from this component requiring mbedtls (see CMakeLists.txt).
#if defined(CONFIG_MBEDTLS_HARDWARE_AES) && !defined(MBEDTLS_AES_ALT)
#error "mbedTLS is not using ESP-IDF's configuration. Is mbedtls listed in the component's PRIV_REQUIRES?"
#endif

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <initializer_list>
#include <vector>

#define KLAP_HTTP_TIMEOUT_MS        2500
#define KLAP_MAX_RESPONSE_BYTES     (12 * 1024)
#define KLAP_DEFAULT_SESSION_SECS   86400      // Devices advertise a 24 hour session by default
#define KLAP_SESSION_MARGIN_SECS    (20 * 60)  // Device clocks drift, so renew well before the session expires

// Credentials every Kasa device accepts until it has been bound to a cloud account
#define KASA_SETUP_USERNAME "kasa@tp-link.net"
#define KASA_SETUP_PASSWORD "kasaSetup"

namespace {

struct Part {
    const void *data;
    size_t len;
};

bool digest(mbedtls_md_type_t type, std::initializer_list<Part> parts, uint8_t *out) {
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(type);
    if (!info) return false;

    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    bool ok = mbedtls_md_setup(&ctx, info, 0) == 0 && mbedtls_md_starts(&ctx) == 0;
    for (const Part &part : parts) {
        ok = ok && mbedtls_md_update(&ctx, (const unsigned char *) part.data, part.len) == 0;
    }
    ok = ok && mbedtls_md_finish(&ctx, out) == 0;
    mbedtls_md_free(&ctx);
    return ok;
}

inline bool sha256(std::initializer_list<Part> parts, uint8_t out[32]) {
    return digest(MBEDTLS_MD_SHA256, parts, out);
}

uint64_t now_ms() {
    return (uint64_t) (esp_timer_get_time() / 1000LL);
}

void auth_hash(bool v2, const char *username, const char *password, uint8_t *out) {
    if (v2) KlapCrypto::auth_hash_v2(username, password, out);
    else KlapCrypto::auth_hash_v1(username, password, out);
}

struct AuthCandidate {
    uint8_t bytes[KlapCrypto::AUTH_HASH_V2_LEN];
};

/**
 * The auth hashes a device might be using, most likely first. Devices that have
 * been bound to a cloud account are known to flip between the owner's
 * credentials and the setup defaults, so we have to be ready to accept any.
 */
size_t build_auth_candidates(const KlapCredentials &creds, bool v2, AuthCandidate *out, size_t max) {
    size_t count = 0;

    if (creds.has_password && count < max) {
        memcpy(out[count++].bytes, v2 ? creds.hash_v2 : creds.hash_v1,
               v2 ? KlapCrypto::AUTH_HASH_V2_LEN : KlapCrypto::AUTH_HASH_V1_LEN);
    }

    if (creds.username[0] != '\0') {
        // The Kasa app pairs the account e-mail with the setup password on some firmware
        if (count < max) auth_hash(v2, creds.username, KASA_SETUP_PASSWORD, out[count++].bytes);

        char normalized[TPLINK_USERNAME_LEN];
        const char *start = creds.username;
        while (*start && isspace((unsigned char) *start)) start++;
        size_t len = strlen(start);
        while (len > 0 && isspace((unsigned char) start[len - 1])) len--;
        for (size_t i = 0; i < len; i++) normalized[i] = (char) tolower((unsigned char) start[i]);
        normalized[len] = '\0';
        if (strcmp(normalized, creds.username) != 0 && count < max)
            auth_hash(v2, normalized, KASA_SETUP_PASSWORD, out[count++].bytes);
    }

    if (count < max) auth_hash(v2, KASA_SETUP_USERNAME, KASA_SETUP_PASSWORD, out[count++].bytes);
    if (count < max) auth_hash(v2, "", "", out[count++].bytes);  // Never bound to an account

    return count;
}

struct HttpExchange {
    std::string *body;
    char *session_id;
    size_t session_id_len;
    uint32_t *timeout_s;
};

// Cookies arrive as "TP_SESSIONID=<id>;TIMEOUT=<seconds>", in one header or two
void parse_cookies(const char *value, HttpExchange *exchange) {
    const char *cursor = value;
    while (cursor && *cursor) {
        while (*cursor == ' ' || *cursor == ';') cursor++;
        const char *end = strchr(cursor, ';');
        const size_t len = end ? (size_t) (end - cursor) : strlen(cursor);

        if (len > 13 && strncmp(cursor, "TP_SESSIONID=", 13) == 0 && exchange->session_id) {
            const size_t copy = (len - 13 < exchange->session_id_len - 1) ? len - 13 : exchange->session_id_len - 1;
            memcpy(exchange->session_id, cursor + 13, copy);
            exchange->session_id[copy] = '\0';
        } else if (len > 8 && strncmp(cursor, "TIMEOUT=", 8) == 0 && exchange->timeout_s) {
            *exchange->timeout_s = (uint32_t) strtoul(cursor + 8, nullptr, 10);
        }
        cursor = end;
    }
}

esp_err_t http_event(esp_http_client_event_t *evt) {
    HttpExchange *exchange = (HttpExchange *) evt->user_data;
    if (!exchange) return ESP_OK;

    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (evt->header_key && evt->header_value && strcasecmp(evt->header_key, "Set-Cookie") == 0)
            parse_cookies(evt->header_value, exchange);
    } else if (evt->event_id == HTTP_EVENT_ON_DATA) {
        if (exchange->body && evt->data_len > 0 &&
            exchange->body->size() + (size_t) evt->data_len <= KLAP_MAX_RESPONSE_BYTES)
            exchange->body->append((const char *) evt->data, (size_t) evt->data_len);
    }
    return ESP_OK;
}

/** \return the HTTP status code, or -1 if the exchange could not be completed */
int http_post(uint32_t ip, uint16_t port, const char *path, const uint8_t *data, size_t len,
              const char *session_id, HttpExchange *exchange) {
    ip4_addr_t addr;
    addr.addr = ip;
    char ip_str[IP4ADDR_STRLEN_MAX];
    ip4addr_ntoa_r(&addr, ip_str, sizeof(ip_str));

    char url[96];
    snprintf(url, sizeof(url), "http://%s:%u%s", ip_str, (unsigned) port, path);

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.event_handler = http_event;
    config.user_data = exchange;
    config.timeout_ms = KLAP_HTTP_TIMEOUT_MS;
    config.disable_auto_redirect = true;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;

    esp_http_client_set_header(client, "Content-Type", "application/octet-stream");
    if (session_id && session_id[0] != '\0') {
        char cookie[96];
        snprintf(cookie, sizeof(cookie), "TP_SESSIONID=%s", session_id);
        esp_http_client_set_header(client, "Cookie", cookie);
    }
    esp_http_client_set_post_field(client, (const char *) data, (int) len);

    const esp_err_t err = esp_http_client_perform(client);
    const int status = (err == ESP_OK) ? esp_http_client_get_status_code(client) : -1;
    esp_http_client_cleanup(client);
    return status;
}

} // namespace


void KlapCrypto::auth_hash_v1(const char *username, const char *password, uint8_t out[AUTH_HASH_V1_LEN]) {
    uint8_t parts[32];
    digest(MBEDTLS_MD_MD5, {{username, strlen(username)}}, parts);
    digest(MBEDTLS_MD_MD5, {{password, strlen(password)}}, parts + 16);
    digest(MBEDTLS_MD_MD5, {{parts, sizeof(parts)}}, out);
}

void KlapCrypto::auth_hash_v2(const char *username, const char *password, uint8_t out[AUTH_HASH_V2_LEN]) {
    uint8_t parts[40];
    digest(MBEDTLS_MD_SHA1, {{username, strlen(username)}}, parts);
    digest(MBEDTLS_MD_SHA1, {{password, strlen(password)}}, parts + 20);
    sha256({{parts, sizeof(parts)}}, out);
}


void KlapCredentials::set(const char *new_username, const char *password) {
    clear();
    if (!new_username) new_username = "";
    if (!password) password = "";
    if (new_username[0] == '\0' && password[0] == '\0') return;

    // Hash the full, untruncated username - that is what the device compares against
    KlapCrypto::auth_hash_v1(new_username, password, hash_v1);
    KlapCrypto::auth_hash_v2(new_username, password, hash_v2);
    strlcpy(username, new_username, sizeof(username));
    has_password = true;
}

void KlapCredentials::clear() {
    memset(username, 0, sizeof(username));
    memset(hash_v1, 0, sizeof(hash_v1));
    memset(hash_v2, 0, sizeof(hash_v2));
    has_password = false;
}


void KlapSession::configure(uint32_t ip_network_order, uint16_t port, bool login_v2) {
    if (ip_network_order != _ip || port != _port || login_v2 != _v2) reset();
    _ip = ip_network_order;
    _port = port;
    _v2 = login_v2;
}

void KlapSession::reset() {
    _established = false;
    _session_id[0] = '\0';
}

void KlapSession::derive_session(const uint8_t *local_seed, const uint8_t *remote_seed, const uint8_t *auth, size_t auth_len) {
    uint8_t hash[32];

    sha256({{"lsk", 3}, {local_seed, 16}, {remote_seed, 16}, {auth, auth_len}}, hash);
    memcpy(_key, hash, sizeof(_key));

    // The last four bytes of the IV hash seed the sequence number, which is
    // incremented for (and mixed into the IV of) every request
    sha256({{"iv", 2}, {local_seed, 16}, {remote_seed, 16}, {auth, auth_len}}, hash);
    memcpy(_iv, hash, sizeof(_iv));
    _seq = ((uint32_t) hash[28] << 24) | ((uint32_t) hash[29] << 16) | ((uint32_t) hash[30] << 8) | hash[31];

    sha256({{"ldk", 3}, {local_seed, 16}, {remote_seed, 16}, {auth, auth_len}}, hash);
    memcpy(_sig, hash, sizeof(_sig));
}

KlapSession::Result KlapSession::handshake(const KlapCredentials &creds) {
    reset();

    uint8_t local_seed[16];
    esp_fill_random(local_seed, sizeof(local_seed));

    std::string body;
    char session_id[sizeof(_session_id)] = {0};
    uint32_t timeout_s = 0;
    HttpExchange first = {&body, session_id, sizeof(session_id), &timeout_s};

    int status = http_post(_ip, _port, "/app/handshake1", local_seed, sizeof(local_seed), nullptr, &first);
    if (status < 0) return Result::UNREACHABLE;
    if (status != 200 || body.size() != 48) return Result::PROTOCOL_ERROR;

    uint8_t remote_seed[16];
    uint8_t server_hash[32];
    memcpy(remote_seed, body.data(), sizeof(remote_seed));
    memcpy(server_hash, body.data() + 16, sizeof(server_hash));

    const size_t auth_len = _v2 ? KlapCrypto::AUTH_HASH_V2_LEN : KlapCrypto::AUTH_HASH_V1_LEN;
    AuthCandidate candidates[5];
    const size_t candidate_count = build_auth_candidates(creds, _v2, candidates, 5);

    // The device proves it knows the auth hash; find out which of ours it used
    const uint8_t *auth = nullptr;
    for (size_t i = 0; i < candidate_count && !auth; i++) {
        uint8_t expected[32];
        if (_v2) sha256({{local_seed, 16}, {remote_seed, 16}, {candidates[i].bytes, auth_len}}, expected);
        else sha256({{local_seed, 16}, {candidates[i].bytes, auth_len}}, expected);
        if (memcmp(expected, server_hash, sizeof(expected)) == 0) auth = candidates[i].bytes;
    }
    if (!auth) return Result::AUTH_FAILED;

    // ...and now we prove the same to the device
    uint8_t proof[32];
    if (_v2) sha256({{remote_seed, 16}, {local_seed, 16}, {auth, auth_len}}, proof);
    else sha256({{remote_seed, 16}, {auth, auth_len}}, proof);

    body.clear();
    HttpExchange second = {&body, nullptr, 0, nullptr};
    status = http_post(_ip, _port, "/app/handshake2", proof, sizeof(proof), session_id, &second);
    if (status < 0) return Result::UNREACHABLE;
    if (status != 200) return Result::PROTOCOL_ERROR;

    derive_session(local_seed, remote_seed, auth, auth_len);
    strlcpy(_session_id, session_id, sizeof(_session_id));

    uint32_t lifetime_s = timeout_s ? timeout_s : KLAP_DEFAULT_SESSION_SECS;
    if (lifetime_s > 2 * KLAP_SESSION_MARGIN_SECS) lifetime_s -= KLAP_SESSION_MARGIN_SECS;
    else lifetime_s /= 2;
    _expires_at_ms = now_ms() + (uint64_t) lifetime_s * 1000ULL;
    _established = true;

    return Result::OK;
}

KlapSession::Result KlapSession::send_encrypted(const std::string &payload, std::string &response, int &http_status) {
    _seq += 1;
    const uint8_t seq_be[4] = {(uint8_t) (_seq >> 24), (uint8_t) (_seq >> 16), (uint8_t) (_seq >> 8), (uint8_t) _seq};

    uint8_t iv[16];
    uint8_t iv_work[16];  // mbedtls updates the IV in place
    memcpy(iv, _iv, sizeof(_iv));
    memcpy(iv + sizeof(_iv), seq_be, sizeof(seq_be));

    // PKCS7 pad to a whole number of AES blocks
    const size_t padded_len = (payload.size() / 16 + 1) * 16;
    const uint8_t pad = (uint8_t) (padded_len - payload.size());
    std::vector<uint8_t> plain(padded_len, pad);
    memcpy(plain.data(), payload.data(), payload.size());

    // The message on the wire is a 32 byte signature followed by the ciphertext
    std::vector<uint8_t> message(32 + padded_len);

    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    memcpy(iv_work, iv, sizeof(iv));
    bool ok = mbedtls_aes_setkey_enc(&aes, _key, 128) == 0 &&
              mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, padded_len, iv_work, plain.data(), message.data() + 32) == 0;
    mbedtls_aes_free(&aes);
    if (!ok) return Result::PROTOCOL_ERROR;

    sha256({{_sig, sizeof(_sig)}, {seq_be, sizeof(seq_be)}, {message.data() + 32, padded_len}}, message.data());

    char path[40];
    snprintf(path, sizeof(path), "/app/request?seq=%ld", (long) (int32_t) _seq);

    std::string body;
    HttpExchange exchange = {&body, nullptr, 0, nullptr};
    http_status = http_post(_ip, _port, path, message.data(), message.size(), _session_id, &exchange);
    if (http_status < 0) return Result::UNREACHABLE;
    if (http_status != 200) return Result::PROTOCOL_ERROR;

    // Some devices answer with a plain HTML page rather than a KLAP message
    if (body.size() < 48 || (body.size() - 32) % 16 != 0) return Result::PROTOCOL_ERROR;
    const size_t cipher_len = body.size() - 32;
    const uint8_t *cipher = (const uint8_t *) body.data() + 32;

    uint8_t expected[32];
    sha256({{_sig, sizeof(_sig)}, {seq_be, sizeof(seq_be)}, {cipher, cipher_len}}, expected);
    if (memcmp(expected, body.data(), sizeof(expected)) != 0) return Result::PROTOCOL_ERROR;

    std::vector<uint8_t> decrypted(cipher_len);
    mbedtls_aes_init(&aes);
    memcpy(iv_work, iv, sizeof(iv));
    ok = mbedtls_aes_setkey_dec(&aes, _key, 128) == 0 &&
         mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, cipher_len, iv_work, cipher, decrypted.data()) == 0;
    mbedtls_aes_free(&aes);
    if (!ok) return Result::PROTOCOL_ERROR;

    const uint8_t unpad = decrypted[cipher_len - 1];
    if (unpad < 1 || unpad > 16) return Result::PROTOCOL_ERROR;
    for (size_t i = cipher_len - unpad; i < cipher_len; i++) {
        if (decrypted[i] != unpad) return Result::PROTOCOL_ERROR;
    }

    response.assign((const char *) decrypted.data(), cipher_len - unpad);
    return Result::OK;
}

KlapSession::Result KlapSession::request(const std::string &payload, std::string &response, const KlapCredentials &creds) {
    Result result = Result::PROTOCOL_ERROR;

    // One retry: a device that reboots (or simply forgets us) rejects the old
    // session, at which point a fresh handshake is all that is needed.
    for (uint8_t attempt = 0; attempt < 2; attempt++) {
        if (!_established || now_ms() >= _expires_at_ms) {
            result = handshake(creds);
            if (result != Result::OK) return result;
        }

        int http_status = 0;
        result = send_encrypted(payload, response, http_status);
        if (result == Result::OK) return result;

        // Whether or not the device saw that request, the sequence number can no longer be trusted
        reset();
        if (result == Result::UNREACHABLE) return result;
    }

    return result;
}
