import { defineStore } from 'pinia';
import { mande } from 'mande';
import { genCSRFOptions } from './CSRF';
import { ref } from 'vue';

// The TP-Link (Kasa) account that Kasa switches running newer firmware require clients to authenticate with. The
// controller never hands the password back - only whether or not one has been set.
export const useKasaSettingsStore = defineStore("KasaSettingsStore", () => {
    const hasKasaSettings = ref(false);
    const kasaSettingsError = ref(false);
    const kasaSettingsUpdateError = ref(false);

    const supported = ref(false);
    const username = ref("");
    const hasPassword = ref(false);
    const devices = ref([]);  // Switches which need (or needed) authentication, and how the controller is getting on with each

    async function getKasaSettings() {
        try {
            const remote_api = mande("/api/kasa/", genCSRFOptions());
            const response = await remote_api.get();
            if (response && typeof response.username === "string") {
                hasKasaSettings.value = true;
                kasaSettingsError.value = false;
                supported.value = response.supported === true;
                username.value = response.username;
                hasPassword.value = response.hasPassword === true;
                devices.value = Array.isArray(response.devices) ? response.devices : [];
            } else {
                await clearKasaSettings();
                kasaSettingsError.value = true;
            }
        } catch (error) {
            await clearKasaSettings();
            kasaSettingsError.value = true;
        }
    }

    async function clearKasaSettings() {
        hasKasaSettings.value = false;
        supported.value = false;
        username.value = "";
        hasPassword.value = false;
        devices.value = [];
    }

    // Set the account to use. Passing a blank username and password has the controller forget the account.
    async function setKasaSettings(newUsername, newPassword) {
        try {
            const remote_api = mande("/api/kasa/", genCSRFOptions());
            const response = await remote_api.put({
                username: newUsername,
                password: newPassword,
            });
            if (response && response.status === 'ok') {
                username.value = newUsername;
                hasPassword.value = newUsername !== "";
                kasaSettingsUpdateError.value = false;
                return true;
            } else {
                kasaSettingsUpdateError.value = true;
                return false;
            }
        } catch (error) {
            kasaSettingsUpdateError.value = true;
            return false;
        }
    }

    return { hasKasaSettings, kasaSettingsError, kasaSettingsUpdateError, supported, username, hasPassword, devices, getKasaSettings, clearKasaSettings, setKasaSettings };
});
