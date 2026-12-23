import { createPinia, setActivePinia } from 'pinia';
import { jest } from '@jest/globals';
import UpstreamSettings from '@/components/UpstreamSettings.vue';
import { i18n } from '@/i18n';
import { byId, click, findAll, mountPoint, renderer, settle, submit, textOf } from '../helpers/nodeRenderer';

jest.mock('@headlessui/vue', () => require('../helpers/plainHeadlessUi'));
jest.mock('vue-loading-overlay', () => ({ useLoading: () => ({ show: () => ({ hide() {} }) }) }));

const reply = (status, body) => ({ status, json: async () => body });
const text = key => i18n.global.t(key);

describe('Fermentrack settings page', () => {
    const originalFetch = global.fetch;
    const originalDocument = global.document;
    let app, root, answers;

    const stored = {
        upstreamHost: 'fermentrack.example', upstreamPort: 8080, deviceID: '', username: 'brewer', apiKey: '',
        guid: '1234', upstreamRegistrationError: 9,
    };
    const offline = () => Promise.reject(new Error('Offline'));

    async function open() {
        root = mountPoint();
        app = renderer.createApp(UpstreamSettings);
        app.use(i18n);
        app.mount(root);
        await settle();
    }

    const button = label => findAll(root, 'button').find(element => textOf(element).trim() === label);
    const form = () => findAll(root, 'form')[0];
    const sent = () => global.fetch.mock.calls.filter(([, options]) => options.method === 'PUT')
        .map(([, options]) => JSON.parse(options.body));

    beforeEach(() => {
        global.document = { activeElement: null };
        setActivePinia(createPinia());
        answers = {
            'GET /api/upstream/': async () => reply(200, stored),
            'PUT /api/upstream/': async () => reply(200, { status: 'ok' }),
        };
        global.fetch = jest.fn((url, options) => answers[`${options.method} ${url}`]());
    });

    afterEach(() => {
        app?.unmount(); app = null;
        global.fetch = originalFetch;
        global.document = originalDocument;
    });

    it('saves the connection that was loaded', async () => {
        await open();
        expect(byId(root, 'hostname').value).toBe('fermentrack.example');
        expect(textOf(root)).not.toContain(text('extended_settings.load_failed'));
        await submit(form());
        expect(sent()).toEqual([{ upstreamHost: 'fermentrack.example', upstreamPort: 8080, username: 'brewer' }]);
    });

    it.each([
        ['cannot be reached', offline],
        ['reports an error', async () => reply(500, null)],
    ])('offers no form to save when the controller %s, until a retry succeeds', async (_, answer) => {
        const working = answers['GET /api/upstream/'];
        answers['GET /api/upstream/'] = answer;
        await open();
        expect(form()).toBeUndefined();
        expect(button(text('sitewide.save'))).toBeUndefined();
        expect(textOf(root)).toContain(text('extended_settings.load_failed'));

        answers['GET /api/upstream/'] = working;
        await click(button(text('extended_settings.retry_load')));
        expect(textOf(root)).not.toContain(text('extended_settings.load_failed'));
        await submit(form());
        expect(sent()).toEqual([{ upstreamHost: 'fermentrack.example', upstreamPort: 8080, username: 'brewer' }]);
    });

    it('offers no form while the settings are still loading', async () => {
        let arrive;
        answers['GET /api/upstream/'] = () => new Promise(resolve => { arrive = resolve; });
        await open();
        expect(form()).toBeUndefined();
        arrive(reply(200, stored));
        await settle();
        expect(byId(root, 'hostname').value).toBe('fermentrack.example');
    });

    it('does not offer blank settings after a save and the reload both fail', async () => {
        await open();
        answers['PUT /api/upstream/'] = offline;
        answers['GET /api/upstream/'] = offline;
        await submit(form());
        expect(form()).toBeUndefined();
        expect(textOf(root)).toContain(text('extended_settings.load_failed'));
    });
});
