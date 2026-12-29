import { defineStore } from 'pinia';
import { mande } from 'mande'
import { genCSRFOptions } from './CSRF';
import { ref } from 'vue';

export const useTempControlStore = defineStore("TempControlStore", () => {
    const hasTempInfo = ref(false);
    const cc = ref(null);
    const cv = ref(null);
    const cs = ref(null);
    const tempInfo = ref(null);
    const tempInfoError = ref(false);
    const fridgeTemp = ref(0);
    const beerTemp = ref(0);
    const roomTemp = ref(0);
    const tempFormat = ref("X");
    const controlMode = ref("o");
    const controlState = ref(0);
    const setModeError = ref(false);
    const setModeErrorReason = ref("");  // The controller's own explanation, when it sends one

    async function getTempInfo({ signal } = {}) {
        try {
            const remote_api = mande("/api/all_temp_control/", genCSRFOptions());
            const response = await remote_api.get({ signal });
            if (response && response.cc && response.cs && response.temp) {
                hasTempInfo.value = true;
                tempInfoError.value = false;
                cc.value = response.cc;
                cv.value = response.cv;
                cs.value = response.cs;
                tempInfo.value = response.temp;
                fridgeTemp.value = response.temp.FridgeTemp;
                beerTemp.value = response.temp.BeerTemp;
                roomTemp.value = response.temp.RoomTemp;
                tempFormat.value = response.cc.tempFormat;
                controlState.value = response.temp.State;
                controlMode.value = response.cs.mode;
            } else {
                await tempInfoFailed();
            }
        } catch (error) {
            await tempInfoFailed();
        }
    }

    async function tempInfoFailed() {
        // Keep the last readings through one lost request. A second in a row means they can no longer be trusted.
        if (tempInfoError.value) await clearTempInfo();
        tempInfoError.value = true;
    }

    async function clearTempInfo() {
        hasTempInfo.value = false;
        cc.value = null;
        cv.value = null;
        cs.value = null;
        tempInfo.value = null;
        fridgeTemp.value = 0;
        beerTemp.value = 0;
        roomTemp.value = 0;
        tempFormat.value = "X";
        controlState.value = 0;
        controlMode.value = "o";
    }

    async function setMode(new_mode, new_setpoint) {
        setModeErrorReason.value = "";
        try {
            const remote_api = mande("/api/mode/", genCSRFOptions());
            const change = { newMode: new_mode };  // Char (String)
            if (new_setpoint !== undefined) change.setPoint = new_setpoint;  // Double
            const response = await remote_api.put(change);
            if (response && response.status === 'ok') {
                setModeError.value = false;
            } else {
                setModeError.value = true;
                setModeErrorReason.value = response?.error || "";
            }
        } catch (error) {
            setModeError.value = true;
            setModeErrorReason.value = error.body?.error || "";
        }
        await getTempInfo();
    }

    return { hasTempInfo, cc, cv, cs, tempInfo, tempInfoError, fridgeTemp, beerTemp, roomTemp, tempFormat, controlMode, controlState, setModeError, setModeErrorReason, getTempInfo, clearTempInfo, setMode };
});
