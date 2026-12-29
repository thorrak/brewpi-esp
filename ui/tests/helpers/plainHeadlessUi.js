// Stand-in for @headlessui/vue: same content, without its focus and transition machinery, which needs a browser.
const { h } = require('vue');

const plain = tag => ({ setup: (_, { slots }) => () => h(tag, slots.default?.({})) });
const toggle = {
    props: ['modelValue'],
    emits: ['update:modelValue'],
    setup: (props, { slots, emit }) => () => h('switch', {
        checked: props.modelValue,
        onClick: () => emit('update:modelValue', !props.modelValue),
    }, slots.default?.()),
};
const transition = {
    props: ['show'],
    setup: (props, { slots }) => () => props.show === false ? null : h('div', slots.default?.()),
};

module.exports = Object.fromEntries([
    'Dialog', 'DialogPanel', 'DialogOverlay', 'DialogTitle', 'TransitionChild', 'SwitchGroup', 'SwitchLabel',
    'Listbox', 'ListboxButton', 'ListboxLabel', 'ListboxOption', 'ListboxOptions',
].map(name => [name, plain('div')]).concat([['Switch', toggle], ['TransitionRoot', transition]]));
