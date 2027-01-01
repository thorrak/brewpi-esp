#ifndef BREWPI_ESP_KASASETTINGS_H
#define BREWPI_ESP_KASASETTINGS_H

#include <ArduinoJson.h>

#include "EepromStructs.h"      // For JSONSaveable
#include "tplink/TPLinkKlap.h"  // For KlapCredentials

/**
 * \brief TP-Link (Kasa) account settings
 *
 * Kasa switches running newer firmware only accept commands from clients that
 * can prove they know the TP-Link account the switch was set up with. Only the
 * account e-mail and the hashes derived from the password are kept (which is
 * all that is needed to do so) - the password itself is never stored.
 */
class KasaSettings : public JSONSaveable {
public:
    KasaSettings();

    KlapCredentials credentials;

    void toJson(JsonDocument &doc);  //<! NOTE - Includes the password hashes. This is for storage, not for serving to clients.
    void storeToFilesystem();
    void loadFromFilesystem();
    void setDefaults();

    void setCredentials(const char *username, const char *password);  //<! Replace the account. Blank for both forgets it.
    void apply();  //<! Hand the current credentials to the code that talks to the switches

    /**
     * \brief Filename used when reading/writing data to flash
     */
    static constexpr auto filename = "/kasaSettings.json";
private:
};

extern KasaSettings kasaSettings;

#endif //BREWPI_ESP_KASASETTINGS_H
