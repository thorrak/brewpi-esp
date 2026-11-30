import { setActivePinia, createPinia } from 'pinia'
import { useKasaSettingsStore } from '@/stores/KasaSettingsStore.js';
import { mande } from 'mande';
import { jest } from '@jest/globals';
import fs from 'fs';
import path from 'path';

jest.mock('mande');

describe('KasaSettingsStore', () => {
    beforeEach(() => {
        jest.clearAllMocks();
        setActivePinia(createPinia());
    });

    it('has correct initial state', () => {
        const store = useKasaSettingsStore();
        expect(store.hasKasaSettings).toBe(false);
        expect(store.kasaSettingsError).toBe(false);
        expect(store.kasaSettingsUpdateError).toBe(false);
        expect(store.supported).toBe(false);
        expect(store.username).toBe("");
        expect(store.hasPassword).toBe(false);
        expect(store.devices).toEqual([]);
    });

    it('gets Kasa settings correctly', async () => {
        const fixtureData = JSON.parse(fs.readFileSync(path.resolve(__dirname, './fixtures/api.kasa.json'), 'utf-8'));
        const mockGet = jest.fn().mockResolvedValue(fixtureData);
        mande.mockReturnValue({ get: mockGet });

        const store = useKasaSettingsStore();
        await store.getKasaSettings();

        expect(mande).toHaveBeenCalledWith('/api/kasa/', expect.any(Object));
        expect(store.hasKasaSettings).toBe(true);
        expect(store.kasaSettingsError).toBe(false);
        expect(store.supported).toBe(true);
        expect(store.username).toBe(fixtureData.username);
        expect(store.hasPassword).toBe(true);
        expect(store.devices).toEqual(fixtureData.devices);
    });

    it('clears its state and flags an error when the settings cannot be retrieved', async () => {
        const fixtureData = JSON.parse(fs.readFileSync(path.resolve(__dirname, './fixtures/api.kasa.json'), 'utf-8'));
        const mockGet = jest.fn().mockResolvedValueOnce(fixtureData).mockRejectedValueOnce(new Error('offline'));
        mande.mockReturnValue({ get: mockGet });

        const store = useKasaSettingsStore();
        await store.getKasaSettings();
        await store.getKasaSettings();

        expect(store.hasKasaSettings).toBe(false);
        expect(store.kasaSettingsError).toBe(true);
        expect(store.username).toBe("");
        expect(store.hasPassword).toBe(false);
        expect(store.devices).toEqual([]);
    });

    it('sets the account, without keeping the password', async () => {
        const mockPut = jest.fn().mockResolvedValue({ status: 'ok' });
        mande.mockReturnValue({ put: mockPut });

        const store = useKasaSettingsStore();
        const saved = await store.setKasaSettings("brewer@example.com", "hunter2");

        expect(saved).toBe(true);
        expect(mande).toHaveBeenCalledWith('/api/kasa/', expect.any(Object));
        expect(mockPut).toHaveBeenCalledWith({ username: "brewer@example.com", password: "hunter2" });
        expect(store.username).toBe("brewer@example.com");
        expect(store.hasPassword).toBe(true);
        expect(store.kasaSettingsUpdateError).toBe(false);
        expect(JSON.stringify(store.$state)).not.toContain("hunter2");
    });

    it('forgets the account when sent a blank username and password', async () => {
        const mockPut = jest.fn().mockResolvedValue({ status: 'ok' });
        mande.mockReturnValue({ put: mockPut });

        const store = useKasaSettingsStore();
        store.username = "brewer@example.com";
        store.hasPassword = true;
        const saved = await store.setKasaSettings("", "");

        expect(saved).toBe(true);
        expect(mockPut).toHaveBeenCalledWith({ username: "", password: "" });
        expect(store.username).toBe("");
        expect(store.hasPassword).toBe(false);
    });

    it('rejects an error status and keeps the previous account', async () => {
        const mockPut = jest.fn().mockResolvedValue({ status: 'error' });
        mande.mockReturnValue({ put: mockPut });

        const store = useKasaSettingsStore();
        store.username = "brewer@example.com";
        store.hasPassword = true;
        const saved = await store.setKasaSettings("other@example.com", "wrong");

        expect(saved).toBe(false);
        expect(store.kasaSettingsUpdateError).toBe(true);
        expect(store.username).toBe("brewer@example.com");
        expect(store.hasPassword).toBe(true);
    });
});
