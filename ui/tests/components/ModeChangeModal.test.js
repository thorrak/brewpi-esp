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
const message = key => i18n.global.t(`dashboard.mode_change.${key}`);

describe('changing the control mode from the dashboard', () => {
    const originalFetch = global.fetch;
    const originalDocument = global.document;
    let app, root, store, controller, putReply;

    // What the controller reports. The set points are only listed under "temp" while their probe is connected.
    function controllerIn(mode, { beerSet = 0, fridgeSet = 0, connected = true } = {}) {
        controller = JSON.parse(JSON.stringify(fixture));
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
});
