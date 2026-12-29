import { createPinia, setActivePinia } from 'pinia';
import { jest } from '@jest/globals';
import ExtendedSettings from '@/components/ExtendedSettings.vue';
import { useExtendedSettingsStore } from '@/stores/ExtendedSettingsStore';
import { i18n } from '@/i18n';
import { byId, click, findAll, mountPoint, renderer, settle, submit, textOf } from '../helpers/nodeRenderer';
import fixture from '../stores/fixtures/api.extended.json';

jest.mock('@headlessui/vue', () => require('../helpers/plainHeadlessUi'));
jest.mock('vue-loading-overlay', () => ({ useLoading: () => ({ show: () => ({ hide() {} }) }) }));

const reply = (status, body) => ({ status, json: async () => body });
const text = key => i18n.global.t(key);

describe('controller settings page', () => {
    const originalFetch = global.fetch;
    const originalDocument = global.document;
    let app, root, answers;

    const stored = {
        extendedSettings: { ...fixture.extendedSettings, glycol: true, invertTFT: true, resetScreenOnPin: true, glycolCoolingAlgorithm: 'pulse_dose' },
        minTimes: { ...fixture.minTimes, SETTINGS_CHOICE: 2, MIN_COOL_OFF_TIME: 123 },
    };
    const offline = () => Promise.reject(new Error('Offline'));

    async function open() {
        root = mountPoint();
        app = renderer.createApp(ExtendedSettings);
        app.use(i18n);
        app.mount(root);
        await settle();
    }

    const button = label => findAll(root, 'button').find(element => textOf(element).trim() === label);
    const save = () => button(text('sitewide.save'));
    const units = () => findAll(root, 'a')[0];
    const sent = () => global.fetch.mock.calls.filter(([, options]) => options.method === 'PUT')
        .map(([url, options]) => [url, JSON.parse(options.body)]);

    beforeEach(() => {
        global.document = { activeElement: null };
        setActivePinia(createPinia());
        answers = {
            'GET /api/extended/': async () => reply(200, stored),
            'GET /api/cc/': async () => reply(200, { tempFormat: 'F' }),
            'PUT /api/extended/': async () => reply(200, { status: 'ok' }),
        };
        global.fetch = jest.fn((url, options) => answers[`${options.method} ${url}`]());
    });

    afterEach(() => {
        app?.unmount(); app = null;
        global.fetch = originalFetch;
        global.document = originalDocument;
    });

    it('saves the settings that were loaded', async () => {
        await open();
        expect(save().props.disabled).toBe(false);
        expect(textOf(root)).not.toContain(text('extended_settings.load_failed'));
        await submit(findAll(root, 'form')[0]);
        expect(sent()).toEqual([['/api/extended/', expect.objectContaining({
            glycol: true, invertTFT: true, resetScreenOnPin: true, glycolCoolingAlgorithm: 'pulse_dose',
            SETTINGS_CHOICE: 2, MIN_COOL_OFF_TIME: 123,
        })]]);
    });

    it('does not save before the settings arrive, even when another page already loaded them', async () => {
        await useExtendedSettingsStore().getExtendedSettings();
        let arrive;
        answers['GET /api/extended/'] = () => new Promise(resolve => { arrive = resolve; });
        await open();
        expect(save().props.disabled).toBe(true);
        expect(findAll(root, 'switch')).toHaveLength(0);
        await submit(findAll(root, 'form')[0]);
        expect(sent()).toEqual([]);

        arrive(reply(200, stored));
        await settle();
        expect(save().props.disabled).toBe(false);
        expect(findAll(root, 'switch')[0].props.checked).toBe(true);
    });

    it.each([
        ['cannot be reached', offline],
        ['reports an error', async () => reply(500, null)],
        ['leaves part of the settings out', async () => reply(200, { extendedSettings: stored.extendedSettings })],
    ])('shows a failed load and does not save when the controller %s, until a retry succeeds', async (_, answer) => {
        const working = answers['GET /api/extended/'];
        answers['GET /api/extended/'] = answer;
        await open();
        await submit(findAll(root, 'form')[0]);
        expect(sent()).toEqual([]);
        expect(textOf(root)).toContain(text('extended_settings.load_failed'));
        expect(save().props.disabled).toBe(true);
        expect(findAll(root, 'switch')).toHaveLength(0);
        expect(byId(root, 'min-cool-off')).toBeUndefined();
        expect(textOf(root)).not.toContain(text('extended_settings.min_times_header'));

        await click(button(text('extended_settings.retry_load')));
        expect(textOf(root)).toContain(text('extended_settings.load_failed'));
        expect(save().props.disabled).toBe(true);

        answers['GET /api/extended/'] = working;
        await click(button(text('extended_settings.retry_load')));
        expect(textOf(root)).not.toContain(text('extended_settings.load_failed'));
        expect(findAll(root, 'switch')[0].props.checked).toBe(true);
        expect(byId(root, 'min-cool-off').value).toBe(123);
        await submit(findAll(root, 'form')[0]);
        expect(sent()).toEqual([['/api/extended/', expect.objectContaining({ glycol: true, MIN_COOL_OFF_TIME: 123 })]]);
    });

    it('does not offer to change the temperature units before knowing which are in use', async () => {
        const working = answers['GET /api/cc/'];
        answers['GET /api/cc/'] = offline;
        await open();
        expect(units()).toBeUndefined();
        expect(textOf(root)).toContain(text('extended_settings.load_failed'));
        expect(save().props.disabled).toBe(false);
        await click(findAll(root, 'switch')[1]);

        answers['GET /api/cc/'] = working;
        await click(button(text('extended_settings.retry_load')));
        expect(findAll(root, 'switch')[1].props.checked).toBe(false);  // The edit survives the retry
        expect(textOf(units())).toContain(text('dashboard.temp_units_change.fahrenheit'));
        expect(textOf(root)).not.toContain(text('extended_settings.load_failed'));
    });

    it('keeps the saved settings on the page when reading them back fails', async () => {
        await open();
        await click(findAll(root, 'switch')[1]);
        answers['GET /api/extended/'] = offline;
        await submit(findAll(root, 'form')[0]);
        expect(textOf(root)).toContain(text('extended_settings.saved'));
        expect(findAll(root, 'switch').map(element => element.props.checked)).toEqual([true, false, true]);
        expect(useExtendedSettingsStore().glycol).toBe(true);
        await submit(findAll(root, 'form')[0]);
        expect(sent()[1]).toEqual(sent()[0]);
        expect(sent()[1][1]).toEqual(expect.objectContaining({ glycol: true, invertTFT: false, MIN_COOL_OFF_TIME: 123 }));
    });
});
