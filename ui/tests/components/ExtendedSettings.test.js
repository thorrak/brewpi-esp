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
        expect(byId(root, 'min-heat-off').value).toBe(300);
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

    const allTimes = ['min-cool-off', 'min-heat-off', 'min-cool-on', 'min-heat-on', 'min-cool-off-fridge-constant',
        'min-switch-time', 'cool-peak-detect-time', 'heat-peak-detect-time'];
    const shownTimes = () => allTimes.filter(id => byId(root, id));
    const shows = key => textOf(root).includes(text(`extended_settings.${key}`));
    const answerWith = (glycol, choice) => {
        answers['GET /api/extended/'] = async () => reply(200, {
            extendedSettings: { ...stored.extendedSettings, glycol }, minTimes: { ...stored.minTimes, SETTINGS_CHOICE: choice },
        });
    };

    it('only shows the minimum times that the cooling type uses', async () => {
        await open();
        expect(shownTimes()).toEqual(['min-heat-off', 'min-heat-on', 'min-switch-time']);
        expect(shows('custom_times_warning')).toBe(false);
        app.unmount();
        answerWith(false, 2);
        await open();
        expect(shownTimes()).toEqual(allTimes);
        expect(shows('custom_times_warning')).toBe(true);
    });

    it.each([[true, ['glycol', 'custom_times']], [false, ['defaults', 'low_delay', 'custom_times']]])(
        'offers the sets of minimum times for glycol mode %s', async (on, sets) => {
            answerWith(on, on ? 3 : 0);
            await open();
            expect(['defaults', 'low_delay', 'glycol', 'custom_times'].filter(set => shows(`set_${set}_desc`))).toEqual(sets);
            expect(shows(on ? 'set_glycol_title' : 'set_defaults_title')).toBe(true);
            expect(shownTimes()).toEqual([]);
            await submit(findAll(root, 'form')[0]);
            expect(sent()[0][1].SETTINGS_CHOICE).toBe(on ? 3 : 0);
        });

    it.each([[true, 3], [false, 0]])('leaves the minimum times to the device when glycol mode changes to %s', async (on, choice) => {
        answerWith(!on, 2);
        await open();
        await click(findAll(root, 'switch')[0]);
        expect(shownTimes()).toEqual([]);
        expect(shows(on ? 'min_times_reset_glycol_on' : 'min_times_reset_glycol_off')).toBe(true);
        // Changing it back brings back what was there
        await click(findAll(root, 'switch')[0]);
        expect(shownTimes()).not.toEqual([]);
        await click(findAll(root, 'switch')[0]);

        // Without an answer from the device, the next save must still not bring back the old ones
        answers['GET /api/extended/'] = offline;
        await submit(findAll(root, 'form')[0]);
        expect(sent()[0][1].glycol).toBe(on);
        expect(Object.keys(sent()[0][1]).filter(key => /^(MIN_|SETTINGS_|COOL_|HEAT_)/.test(key))).toEqual([]);
        await submit(findAll(root, 'form')[0]);
        expect(sent()[1][1]).toEqual(expect.objectContaining({ glycol: on, SETTINGS_CHOICE: choice }));
    });
});
