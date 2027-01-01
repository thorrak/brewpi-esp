#include <ArduinoJson.h>
#include <cstdlib>
#include <cstring>

#include "KasaSettings.h"
#include "JsonKeys.h"
#include "tplink/TPLinkKlapManager.h"

KasaSettings kasaSettings;


// Hashes are stored as hex strings, as JSON has no way to hold raw bytes
static void bytesToHex(const uint8_t *bytes, size_t len, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 0x0f];
    }
    out[len * 2] = '\0';
}

static bool hexToBytes(const char *hex, uint8_t *out, size_t len) {
    if (!hex || strlen(hex) != len * 2) return false;
    for (size_t i = 0; i < len; i++) {
        char byte[3] = {hex[i * 2], hex[i * 2 + 1], '\0'};
        char *end = nullptr;
        out[i] = (uint8_t) strtoul(byte, &end, 16);
        if (end != byte + 2) return false;
    }
    return true;
}

/**
 * \brief Constructor
 *
 * \see setDefaults
 */
KasaSettings::KasaSettings() {
    setDefaults();
}

/**
 * \brief Set default values (no account) for the Kasa settings
 */
void KasaSettings::setDefaults() {
    credentials.clear();
}

/**
 * \brief Serialize Kasa settings to JSON, for storage
 */
void KasaSettings::toJson(JsonDocument &doc) {
    char hashV1[KlapCrypto::AUTH_HASH_V1_LEN * 2 + 1];
    char hashV2[KlapCrypto::AUTH_HASH_V2_LEN * 2 + 1];
    bytesToHex(credentials.hash_v1, KlapCrypto::AUTH_HASH_V1_LEN, hashV1);
    bytesToHex(credentials.hash_v2, KlapCrypto::AUTH_HASH_V2_LEN, hashV2);

    doc[KasaSettingsKeys::username] = credentials.username;
    if (credentials.has_password) {
        doc[KasaSettingsKeys::hashV1] = hashV1;
        doc[KasaSettingsKeys::hashV2] = hashV2;
    }
}

/**
 * \brief Store Kasa settings to the filesystem
 */
void KasaSettings::storeToFilesystem() {
    JsonDocument doc;
    toJson(doc);

    writeJsonToFile(KasaSettings::filename, doc);  // Write the json to the file
}

/**
 * \brief Load Kasa settings from the filesystem
 */
void KasaSettings::loadFromFilesystem() {
    // We start by setting the defaults, as we use them as the alternative to loaded values if the keys don't exist
    setDefaults();

    JsonDocument json_doc;
    json_doc = readJsonFromFile(KasaSettings::filename);

    if (!json_doc[KasaSettingsKeys::username].is<const char *>()) return;

    // The hashes are only of use as a pair, alongside the username they were derived from
    KlapCredentials loaded;
    strlcpy(loaded.username, json_doc[KasaSettingsKeys::username], sizeof(loaded.username));
    if (hexToBytes(json_doc[KasaSettingsKeys::hashV1].as<const char *>(), loaded.hash_v1, KlapCrypto::AUTH_HASH_V1_LEN) &&
        hexToBytes(json_doc[KasaSettingsKeys::hashV2].as<const char *>(), loaded.hash_v2, KlapCrypto::AUTH_HASH_V2_LEN)) {
        loaded.has_password = true;
        credentials = loaded;
    }
}

/**
 * \brief Replace the stored TP-Link account
 *
 * \param username - The account e-mail address
 * \param password - The account password. This is hashed, and then discarded.
 */
void KasaSettings::setCredentials(const char *username, const char *password) {
    credentials.set(username, password);
}

/**
 * \brief Start using the current credentials to talk to Kasa switches
 */
void KasaSettings::apply() {
    tp_link_klap.set_credentials(credentials);
}
