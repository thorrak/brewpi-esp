import { setActivePinia, createPinia } from 'pinia';
import { useBrewPiSensorStore } from '@/stores/BrewPiSensorStore.js';
import { BrewPiSensor } from '@/mixins/BrewPiSensor';
import { mande } from 'mande';
import { jest } from '@jest/globals';
import fs from 'fs';
import path from 'path';

jest.mock('mande');

describe('BrewPiSensorStore', () => {
    beforeEach(() => {
        setActivePinia(createPinia());
    });

    it('has correct initial state', () => {
        const store = useBrewPiSensorStore();
        expect(store.loaded).toBe(false);
        expect(store.devicesError).toBe(false);
    });

    it('clears the devices correctly', async () => {
        const store = useBrewPiSensorStore();
        store.devices = [{}, {}]; // Mock devices
        store.loaded = true;

        await store.clearDevices();

        expect(store.devices).toEqual([]);
        expect(store.loaded).toBe(false);
    });

    it('gets devices correctly', async () => {
        const fixtureData = JSON.parse(fs.readFileSync(path.resolve(__dirname, 'fixtures/api.devices.json'), 'utf-8'));

        const mockGet = jest.fn().mockResolvedValue(fixtureData);
        mande.mockImplementation(() => {
            return {
                get: mockGet,
            };
        });

        const store = useBrewPiSensorStore();

        await store.getDevices();

        expect(store.devices.length).toBe(fixtureData.length);
        expect(store.devices[0]).toHaveProperty('chamber');
        expect(store.loaded).toBe(true);
    });

    it('does not offer the slot of an installed device that was not found', async () => {
        const probe = { c: 1, b: 0, h: 2, p: 13, x: false, d: false, j: '0.000' };
        mande.mockImplementation(() => ({ get: async () => [
            { ...probe, f: 0, a: '2811111111111101', i: -1 },
            { ...probe, f: 5, a: '2822222222222202', i: 0, m: true },
        ] }));
        const store = useBrewPiSensorStore();

        await store.getDevices();

        expect(store.devices.map(device => device.missing)).toEqual([false, true]);
        expect(store.findNextDeviceIndex()).toBe(1);
        expect(store.findDeviceByFunction(5).index).toBe(0);
    });

    it('finds device by function correctly', () => {
        const store = useBrewPiSensorStore();
        const mockFunction = 2;

        const mockDevice = new BrewPiSensor();
        mockDevice.device_function_int = mockFunction;

        const mockDevice2 = new BrewPiSensor();
        mockDevice2.device_function_int = mockFunction+1;

        store.devices = [mockDevice, mockDevice2];

        const foundDevice = store.findDeviceByFunction(mockFunction);

        expect(foundDevice).toStrictEqual(mockDevice);
    });

    it('checks for device by function correctly', () => {
        const store = useBrewPiSensorStore();
        const mockFunction = 1;
        const mockDevice = { device_function_int: mockFunction };
        store.devices = [mockDevice];

        const hasDevice = store.hasDeviceWithFunction(mockFunction);

        expect(hasDevice).toBe(true);
    });
});
