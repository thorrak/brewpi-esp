import { createPinia, setActivePinia } from 'pinia';
import { jest } from '@jest/globals';
import ConfigSensorsActuators from '@/components/ConfigSensorsActuators.vue';
import { i18n } from '@/i18n';
import { choose, click, findAll, mountPoint, renderer, settle, submit, textOf } from '../helpers/nodeRenderer';
import fixture from '../stores/fixtures/api.extended.json';

jest.mock('@headlessui/vue', () => require('../helpers/plainHeadlessUi'));

const reply = body => ({ status: 200, json: async () => body });
const text = key => i18n.global.t(key);

describe('sensor and actuator list', () => {
    const originalFetch = global.fetch;
    const originalDocument = global.document;
    let app, root;

    const probe = { c: 1, b: 0, f: 5, h: 2, p: 13, x: false, d: false, a: '2811111111111101', j: '0.000', i: 2 };
    const plug = { c: 1, b: 0, f: 3, h: 7, p: 0, x: false, d: false, a: '68:FF:7B:A0:3D:03', n: '01', i: 4, m: true };

    beforeEach(async () => {
        jest.useFakeTimers();  // The form waits a few seconds after sending
        global.document = { activeElement: null };
        setActivePinia(createPinia());
        const answers = { '/api/extended/': fixture, '/api/devices/': [probe, plug] };
        global.fetch = jest.fn(async (url, options) => reply(options.method === 'PUT' ? { status: 'ok' } : answers[url]));
        root = mountPoint();
        app = renderer.createApp(ConfigSensorsActuators);
        app.use(i18n);
        app.config.globalProperties.$loading = { show: () => ({ hide() {} }) };
        app.mount(root);
        await settle();
    });

    afterEach(() => {
        app?.unmount(); app = null;
        jest.useRealTimers();
        global.fetch = originalFetch;
        global.document = originalDocument;
    });

    const row = address => findAll(root, 'tr').find(element => textOf(element).includes(address));

    it('labels only the installed device that was not found, and still shows its function', () => {
        expect(textOf(row(plug.a))).toContain(text('sensors.not_detected'));
        expect(textOf(row(plug.a))).toContain(text('sitewide.brewpi_device_functions.cooling_switch'));
        expect(textOf(row(probe.a))).not.toContain(text('sensors.not_detected'));
    });

    it('can remove the device that was not found', async () => {
        await click(findAll(row(plug.a), 'a')[0]);
        await choose(findAll(row(plug.a), 'select')[0], 0);
        await submit(findAll(row(plug.a), 'form')[0]);
        const { m, ...definition } = plug;
        const sent = global.fetch.mock.calls.filter(([, options]) => options.method === 'PUT');
        expect(sent.map(([url, options]) => [url, JSON.parse(options.body)])).toEqual([['/api/devices/', { ...definition, f: 0 }]]);
    });

    it.each(['en', 'de', 'es', 'nl', 'pt'])('has the label in %s', locale => {
        expect(i18n.global.te('sensors.not_detected', locale)).toBe(true);
    });
});
