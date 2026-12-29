import { defineStore } from 'pinia';
import { mande } from 'mande';
import { genCSRFOptions } from './CSRF';
import { ref } from 'vue';

export const useControlConstantsStore = defineStore("ControlConstantsStore", () => {
    const hasControlConstants = ref(false);
    const controlConstantsError = ref(false);
    const controlConstantsUpdateError = ref(false);

    const tempFormat = ref("C");

    async function getControlConstants() {
        try {
            const remote_api = mande("/api/cc/", genCSRFOptions());
            const response = await remote_api.get();
            if (response && response.tempFormat !== undefined) {
                hasControlConstants.value = true;
                controlConstantsError.value = false;

                tempFormat.value = response.tempFormat;
            } else {
                await clearControlConstants();
                controlConstantsError.value = true;
            }
        } catch (error) {
            await clearControlConstants();
            controlConstantsError.value = true;
        }
    }

    async function clearControlConstants() {
        hasControlConstants.value = false;
        tempFormat.value = "C";
    }

    async function setTempFormat(newTempFormat) {
        try {
            const remote_api = mande("/api/cc/", genCSRFOptions());
            const response = await remote_api.put({
                tempFormat: newTempFormat,
            });
            if (response && response.status) {
                tempFormat.value = newTempFormat;
                controlConstantsUpdateError.value = false;
            } else {
                controlConstantsUpdateError.value = true;
            }
        } catch (error) {
            controlConstantsUpdateError.value = true;
        }
    }

    return {
        hasControlConstants,
        controlConstantsError,
        controlConstantsUpdateError,
        tempFormat,
        getControlConstants,
        clearControlConstants,
        setTempFormat
    };
});
