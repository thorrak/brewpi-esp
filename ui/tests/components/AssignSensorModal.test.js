import { createPinia, setActivePinia } from 'pinia';
import { createRenderer, nextTick } from 'vue';
import { jest } from '@jest/globals';
import AssignSensorModal from '@/components/sensors/AssignSensorModal.vue';
import { BrewPiSensor } from '@/mixins/BrewPiSensor';
import { useBrewPiSensorStore } from '@/stores/BrewPiSensorStore';
import { useTempControlStore } from '@/stores/TempControlStore';
import { i18n } from '@/i18n';

// Render the real template, replacing only the Headless UI focus and transition machinery.
jest.mock('@headlessui/vue', () => {
    const { h } = require('vue');
    const plain = { setup: (_, { slots }) => () => h('div', slots.default?.()) };
    const transition = {
        props: ['show'],
        setup: (props, { slots }) => () => props.show === false ? null : h('div', slots.default?.()),
    };
    return Object.fromEntries([
        'Dialog', 'DialogOverlay', 'DialogTitle', 'Listbox', 'ListboxButton', 'ListboxLabel', 'ListboxOption',
        'ListboxOptions', 'TransitionChild', 'Switch', 'SwitchGroup', 'SwitchLabel',
    ].map(name => [name, plain]).concat([['TransitionRoot', transition]]));
});

function node(tag, text = '') {
    return {
        tag, text, children: [], parent: null,
        addEventListener() {}, removeEventListener() {},
        get options() { return this.children.filter(child => child.tag === 'option'); },
    };
}
const renderer = createRenderer({
    createElement: tag => node(tag), createText: text => node('#text', text), createComment: () => node('#comment'),
    setText: (element, text) => { element.text = text; },
    setElementText: (element, text) => { element.text = text; element.children = []; },
    patchProp: (element, key, previous, value) => { element[key] = value; },
    insert(element, parent, anchor) {
        element.parent = parent;
        const index = anchor ? parent.children.indexOf(anchor) : -1;
        if (index < 0) parent.children.push(element);
        else parent.children.splice(index, 0, element);
    },
    remove(element) { if (element.parent) element.parent.children.splice(element.parent.children.indexOf(element), 1); },
    parentNode: element => element.parent,
    nextSibling: element => element.parent?.children[element.parent.children.indexOf(element) + 1],
});
const text = element => element.text + element.children.map(text).join('');

describe('calibration offset', () => {
    const originalDocument = global.document;
    let app, root, vm, sensors, tempControl;

    beforeEach(() => {
        global.document = { activeElement: null };
        setActivePinia(createPinia());
        sensors = useBrewPiSensorStore();
        tempControl = useTempControlStore();
        jest.spyOn(sensors, 'sendDeviceDefinition').mockReturnValue(new Promise(() => {}));
    });
    afterEach(() => {
        app?.unmount();
        app = null;
        global.document = originalDocument;
    });

    async function open(unit, spec = {}) {
        tempControl.tempFormat = unit;
        const sensor = new BrewPiSensor();
        sensor.convertFromBrewPi({ c: 1, b: 0, f: 5, h: 2, p: 13, i: 0, a: '28123456789ABCDE', j: '0.900', ...spec });
        root = node('root');
        app = renderer.createApp(AssignSensorModal, { sensor });
        app.use(i18n);
        app.config.globalProperties.$loading = { show: () => ({ hide() {} }) };
        vm = app.mount(root);
        vm.popModal();
        await nextTick();
    }
    function submit(value) {
        sensors.sendDeviceDefinition.mockClear();
        vm.new_calibration = value;
        vm.isOpen = true;
        vm.submitForm();
        return sensors.sendDeviceDefinition.mock.calls[0]?.[0];
    }

    it.each(['C', 'F'])('is labelled with the unit in use: %s', async (unit) => {
        await open(unit);
        expect(text(root)).toContain(`\u00b0 ${unit}`);
        tempControl.tempFormat = unit === 'C' ? 'F' : 'C';
        await nextTick();
        expect(text(root)).toContain(`\u00b0 ${tempControl.tempFormat}`);
    });

    it.each([
        ['C', ['-8', '-8.03', '0', '-0.5', ' 1.25 ', '7.938', 7.9375], ['-8.04', '7.97', '8', '9', '-9', '100']],
        ['F', ['-14.4', '0', '10.5', '14.288', '14.2', -12], ['-14.46', '14.35', '15', '-20', '1e9']],
    ])('accepts only what the controller can store in %s', async (unit, good, bad) => {
        await open(unit);
        for (const value of good) {
            expect(submit(value)).toEqual(expect.objectContaining({ f: 5, i: 0, j: Number(value) }));
            expect(vm.form_error_message).toBe('');
        }
        for (const value of bad) {
            expect(submit(value)).toBeUndefined();
            expect(vm.isOpen).toBe(true);
            expect(vm.form_error_message).toContain(`degrees ${unit}`);
        }
    });

    it('refuses anything that is not a number', async () => {
        await open('C');
        for (const value of ['', '   ', 'abc', '0,5', '1.5C', '1.2.3', '--1', 'NaN', 'Infinity', null, undefined]) {
            expect(submit(value)).toBeUndefined();
            expect(vm.form_error_message).toContain('must be a number');
        }
    });

    it('does not guess the unit while it is unknown', async () => {
        await open('X');
        expect(text(root)).not.toContain('\u00b0 X');
        expect(submit('1')).toBeUndefined();
        expect(vm.form_error_message).toContain('unit is not known');
        tempControl.tempFormat = 'F';
        expect(submit('1').j).toBe(1);
    });

    it('is ignored for devices that have none', async () => {
        await open('X', { f: 3, h: 1, p: 26, x: true, a: undefined, j: undefined });
        expect(submit('')).toEqual(expect.objectContaining({ f: 3, h: 1, p: 26, x: true }));
        expect(submit('')).not.toHaveProperty('j');
    });

    it('does not stop a sensor from being unassigned', async () => {
        await open('X');
        vm.new_function = 0;
        expect(submit('abc').f).toBe(0);
    });
});
