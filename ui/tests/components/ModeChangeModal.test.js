import { createPinia, setActivePinia } from 'pinia';
import { jest } from '@jest/globals';
import TempControlDashPanel from '@/components/dashboard/TempControlDashPanel.vue';
import { useTempControlStore } from '@/stores/TempControlStore';
import { i18n } from '@/i18n';
import { byId, choose, click, findAll, mountPoint, renderer, settle, submit, textOf, type } from '../helpers/nodeRenderer';
import fixture from '../stores/fixtures/api.all_temp_control.json';

jest.mock('@headlessui/vue', () => require('../helpers/plainHeadlessUi'));
jest.mock('vue-loading-overlay', () => ({ useLoading: () => ({ show: () => ({ hide() {} }) }) }));

const reply = (status, body) => ({ status, json: async () => body });
const message = (key, values = {}) => i18n.global.t(`dashboard.mode_change.${key}`, values);

describe('changing the control mode from the dashboard', () => {
    const originalFetch = global.fetch;
    const originalDocument = global.document;
    let app, root, store, controller, putReply;

    // What the controller reports. The set points are only listed under "temp" while their probe is connected.
    function controllerIn(mode, { beerSet = 0, fridgeSet = 0, connected = true, unit = 'C' } = {}) {
        controller = JSON.parse(JSON.stringify(fixture));
        controller.cc.tempFormat = unit;
        Object.assign(controller.cs, { mode, beerSet, fridgeSet });
        delete controller.temp.FridgeSet;
        if (connected) Object.assign(controller.temp, { BeerSet: beerSet, FridgeSet: fridgeSet, BeerTemp: 19 });
    }

    async function openForm() {
        await store.getTempInfo();
        app = renderer.createApp(TempControlDashPanel);
        app.use(i18n);
        app.mount(root);
        await click(findAll(root, 'a')[0]);
    }

    const form = () => findAll(root, 'form')[0];
    const mode = () => byId(root, 'device_mode');
    const chosenMode = () => mode().options[mode().selectedIndex].props.value;
    const setPoint = () => byId(root, 'set_point_ele');
    const sent = () => global.fetch.mock.calls.filter(([, options]) => options.method === 'PUT')
        .map(([url, options]) => [url, JSON.parse(options.body)]);

    beforeEach(() => {
        global.document = { activeElement: null };
        setActivePinia(createPinia());
        store = useTempControlStore();
        root = mountPoint();
        putReply = async () => reply(200, { status: 'ok' });
        global.fetch = jest.fn((url, options) => options.method === 'PUT' ? putReply() : Promise.resolve(reply(200, controller)));
    });

    afterEach(() => {
        app?.unmount(); app = null;
        global.fetch = originalFetch;
        global.document = originalDocument;
    });

    it('turns control off while the controlling probe is disconnected', async () => {
        controllerIn('b', { beerSet: 20, connected: false });
        await openForm();
        await choose(mode(), 'o');
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', expect.objectContaining({ newMode: 'o' })]]);
        expect(form()).toBeUndefined();
        expect(textOf(root)).toContain(message('update_succeeded'));
    });

    it('turns control off after the temperature has been cleared', async () => {
        controllerIn('b', { beerSet: 20 });
        await openForm();
        await type(setPoint(), '');
        await choose(mode(), 'o');
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', expect.objectContaining({ newMode: 'o' })]]);
    });

    it.each([
        ['the reason sent by the controller', 409, { status: false, error: 'Water test owns control.' }, 'Water test owns control.'],
        ['a general message without a reason', 400, { status: 'error' }, null],
        ['a general message for an unreadable reply', 500, undefined, null],
    ])('keeps a refused change open with %s', async (_, status, body, reason) => {
        controllerIn('b', { beerSet: 20 });
        await openForm();
        await choose(mode(), 'f');
        await type(setPoint(), '18.5');
        putReply = async () => reply(status, body);
        await submit(form());
        expect(chosenMode()).toBe('f');
        expect(setPoint().value).toBe('18.5');
        expect(textOf(form())).toContain(message('update_failed'));
        expect(textOf(form())).toContain(reason ?? message('update_failed_msg'));
        expect(textOf(root)).not.toContain(message('update_succeeded'));
        expect(store.controlMode).toBe('b');
    });

    it('keeps the form and what was typed when the controller cannot be reached, and allows another try', async () => {
        controllerIn('b', { beerSet: 20 });
        await openForm();
        await type(setPoint(), '18.5');
        const online = global.fetch;
        global.fetch = jest.fn().mockRejectedValue(new Error('Offline'));
        await submit(form());
        await store.getTempInfo();
        await store.getTempInfo();
        await settle();
        expect(store.hasTempInfo).toBe(false);
        expect(setPoint().value).toBe('18.5');
        expect(textOf(form())).toContain(message('update_failed'));

        global.fetch = online;
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: 'b', setPoint: 18.5 }]]);
        expect(form()).toBeUndefined();
        expect(textOf(root)).toContain(message('update_succeeded'));
    });

    it('sends one request when Set Mode is pressed twice', async () => {
        controllerIn('b', { beerSet: 20 });
        await openForm();
        let answer;
        putReply = () => new Promise(resolve => { answer = resolve; });
        const opened = form();
        await submit(opened);
        await submit(opened);
        expect(sent()).toHaveLength(1);
        answer(reply(200, { status: 'ok' }));
        await settle();
        expect(form()).toBeUndefined();
    });

    it.each(['b', 'f'])('does not offer or send a leftover temperature when going from Off to mode %s', async (chosen) => {
        controllerIn('o');
        await openForm();
        await choose(mode(), chosen);
        expect(setPoint().value).toBe('');
        await submit(form());
        expect(sent()).toEqual([]);
        expect(textOf(form())).toContain(message('set_point_invalid'));
    });

    it.each(['', '  ', 'abc', '20,5', '20abc', 'NaN', 'Infinity'])('blocks the entry "%s" with a message', async (entry) => {
        controllerIn('b', { beerSet: 20 });
        await openForm();
        await type(setPoint(), entry);
        await submit(form());
        expect(sent()).toEqual([]);
        expect(setPoint().value).toBe(entry);
        expect(textOf(form())).toContain(message('set_point_invalid'));

        await type(setPoint(), '19');
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: 'b', setPoint: 19 }]]);
    });

    it.each([['0', 0], ['-1.5', -1.5], [' 19.5 ', 19.5]])('sends the entry "%s" as a number', async (entry, value) => {
        controllerIn('o');
        await openForm();
        await choose(mode(), 'b');
        await type(setPoint(), entry);
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: 'b', setPoint: value }]]);
    });

    it.each([
        ['C', 'b', '-5'], ['C', 'f', '45'], ['C', 'b', '0.5'],  // A cold crash is well inside
        ['F', 'b', '23'], ['F', 'f', '113'], ['F', 'b', '33'],
    ])('sends a set point within the limits in %s: mode %s, %s', async (unit, chosen, entry) => {
        controllerIn('o', { unit });
        await openForm();
        await choose(mode(), chosen);
        await type(setPoint(), entry);
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: chosen, setPoint: Number(entry) }]]);
    });

    it.each([
        ['C', 'b', '-5.1'], ['C', 'f', '45.1'], ['C', 'b', '68'],  // 68 was meant in Fahrenheit
        ['F', 'b', '22.9'], ['F', 'f', '113.1'], ['F', 'b', '20'],
    ])('names the limits and sends nothing for a set point outside them in %s: mode %s, %s', async (unit, chosen, entry) => {
        controllerIn('o', { unit });
        await openForm();
        await choose(mode(), chosen);
        await type(setPoint(), entry);
        await submit(form());
        expect(sent()).toEqual([]);
        expect(setPoint().value).toBe(entry);
        const limits = unit === 'F' ? { min: 23, max: 113, unit } : { min: -5, max: 45, unit };
        expect(textOf(form())).toContain(message('set_point_out_of_range', limits));
        expect(textOf(form())).toContain(unit === 'F' ? '23 to 113 °F' : '-5 to 45 °C');
    });

    it('has the message about the limits in every language', () => {
        for (const locale of i18n.global.availableLocales) {
            const text = i18n.global.t('dashboard.mode_change.set_point_out_of_range', { min: 23, max: 113, unit: 'F' }, { locale });
            expect(i18n.global.te('dashboard.mode_change.set_point_out_of_range', locale)).toBe(true);
            expect(text).toMatch(/\b23\b.*\b113 °F/);
        }
    });

    it.each([
        ['resubmitting Beer Profile', 'p', 'p'],
        ['turning control off', 'b', 'o'],
        ['resubmitting Off', 'o', 'o'],
    ])('sends no temperature when %s', async (_, from, to) => {
        controllerIn(from, { beerSet: 20 });
        await openForm();
        await choose(mode(), to);
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: to }]]);
    });

    it.each([
        // While holding a beer temperature, the fridge set point is only what the controller last calculated.
        ['b', 'f', { beerSet: 20, fridgeSet: 4.5 }, '20'],
        ['f', 'b', { fridgeSet: 4.5 }, '4.5'],
    ])('keeps the temperatures for modes %s and %s apart', async (from, to, setPoints, current) => {
        controllerIn(from, setPoints);
        await openForm();
        expect(String(setPoint().value)).toBe(current);
        await choose(mode(), to);
        expect(setPoint().value).toBe('');
        await type(setPoint(), '12');
        await choose(mode(), from);
        expect(String(setPoint().value)).toBe(current);
        await choose(mode(), to);
        expect(setPoint().value).toBe('12');
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: to, setPoint: 12 }]]);
    });

    it('offers the profile temperature when leaving Beer Profile for Beer Constant', async () => {
        controllerIn('p', { beerSet: 18.3 });
        await openForm();
        await choose(mode(), 'b');
        expect(setPoint().value).toBe(18.3);
        await submit(form());
        expect(sent()).toEqual([['/api/mode/', { newMode: 'b', setPoint: 18.3 }]]);
    });

    it('still offers the current temperature while its probe is disconnected', async () => {
        controllerIn('b', { beerSet: 20, connected: false });
        await openForm();
        expect(setPoint().value).toBe(20);
    });

    it('starts from the current temperature again after a cancelled edit', async () => {
        controllerIn('b', { beerSet: 20 });
        await openForm();
        await type(setPoint(), '12');
        await click(findAll(form(), 'button').find(button => button.props.type === 'button'));
        await click(findAll(root, 'a')[0]);
        expect(setPoint().value).toBe(20);
    });
});
