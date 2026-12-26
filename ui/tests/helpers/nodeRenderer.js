import { createRenderer, nextTick } from 'vue';

// Renders real templates to plain objects, so forms can be filled in and submitted without a browser.
function node(tag, text = '') {
    const listeners = {};
    return {
        tag, tagName: tag.toUpperCase(), text, children: [], parent: null, props: {}, style: {}, listeners,
        addEventListener(name, listener) { (listeners[name] ||= []).push(listener); },
        removeEventListener() {},
        get options() { return findAll(this, 'option'); },
    };
}

export const renderer = createRenderer({
    createElement: tag => node(tag), createText: text => node('#text', text), createComment: () => node('#comment'),
    setText: (element, text) => { element.text = text; },
    setElementText: (element, text) => { element.text = text; element.children = []; },
    patchProp: (element, key, previous, value) => { element.props[key] = value; element[key] = value; },
    insert(element, parent, anchor) {
        if (element.parent) element.parent.children.splice(element.parent.children.indexOf(element), 1);
        element.parent = parent;
        const index = anchor ? parent.children.indexOf(anchor) : -1;
        if (index < 0) parent.children.push(element);
        else parent.children.splice(index, 0, element);
    },
    remove(element) { if (element.parent) element.parent.children.splice(element.parent.children.indexOf(element), 1); },
    parentNode: element => element.parent,
    nextSibling: element => element.parent?.children[element.parent.children.indexOf(element) + 1],
});

export const mountPoint = () => node('root');
export const textOf = element => element.text + element.children.map(textOf).join('');
export const findAll = (element, tag) =>
    (element.tag === tag ? [element] : []).concat(element.children.flatMap(child => findAll(child, tag)));
export const byId = (element, id) =>
    element.props.id === id ? element : element.children.map(child => byId(child, id)).find(Boolean);

// Real requests take several turns of the event loop to settle, even with a stubbed fetch.
export async function settle() {
    for (let n = 0; n < 50; n++) await Promise.resolve();
    await nextTick();
}

const event = () => ({ preventDefault() {}, stopPropagation() {}, target: {} });

export async function click(element) {
    element.props.onClick(event());
    await settle();
}

export async function submit(form) {
    form.props.onSubmit(event());
    await settle();
}

export async function type(input, value) {
    input.value = value;
    input.listeners.input.forEach(listener => listener({ target: input }));
    await nextTick();
}

export async function choose(select, value) {
    select.options.forEach(option => { option.selected = option.props.value === value; });
    select.listeners.change.forEach(listener => listener({ target: select }));
    await nextTick();
}
