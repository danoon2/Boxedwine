import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

// Run the single-threaded DOM handlers against a recording WASM boundary.
const source = readFileSync(process.argv[2] || new URL('../../platform/sdl/knativeinputSDL.cpp', import.meta.url), 'utf8');
const start = source.indexOf('    var capturingMouse =');
const end = source.indexOf('    })());', start);
assert(start >= 0 && end > start);
const code = source.slice(start, end).replace(/^#.*$/gm, '');

function keyboard() {
    const keys = [];
    const canvas = new EventTarget();
    const window = new EventTarget();
    const document = new EventTarget();
    vm.runInNewContext(code, {canvas, window, document,
        _boxedwineEmscriptenKey: (scan, key, down) => keys.push(down ? scan : -scan)
    });
    function send(type, code, fields = {}) {
        const event = new Event(type, {cancelable: true});
        Object.assign(event, {code}, fields);
        window.dispatchEvent(event);
        return event.defaultPrevented;
    }
    return {keys, send};
}

for (const [first, second, firstScan, secondScan] of [
    ['ArrowLeft', 'ArrowUp', 80, 82],
    ['ArrowUp', 'ArrowLeft', 82, 80]
]) {
    test(`Fire Fight: release ${first} while firing and keep ${second} down`, () => {
        const {keys, send} = keyboard();
        send('keydown', 'ArrowLeft');
        send('keydown', 'ArrowUp');
        send('keydown', 'ControlLeft', {ctrlKey: true});
        assert.equal(send('keyup', first, {ctrlKey: true}), true);
        assert.deepEqual(keys, [80, 82, 224, -firstScan]);
        send('keyup', 'ControlLeft');
        send('keyup', second);
        assert.deepEqual(keys, [80, 82, 224, -firstScan, -224, -secondScan]);
    });
}

test('repeats and both arrow releases stay captured when Ctrl is pressed later', () => {
    const {keys, send} = keyboard();
    send('keydown', 'ArrowLeft');
    send('keydown', 'ArrowUp');
    send('keydown', 'ControlLeft', {ctrlKey: true});
    send('keydown', 'ArrowUp', {ctrlKey: true, repeat: true});
    send('keyup', 'ArrowLeft', {ctrlKey: true});
    send('keyup', 'ArrowUp', {ctrlKey: true});
    send('keyup', 'ControlLeft');
    assert.deepEqual(keys, [80, 82, 224, 82, -80, -82, -224]);
});

test('a shortcut started outside the direct handler stays there after modifier release', () => {
    const {keys, send} = keyboard();
    for (const modifier of ['ctrlKey', 'metaKey']) {
        for (const key of ['ArrowLeft', 'KeyC']) {
            assert.equal(send('keydown', key, {[modifier]: true}), false);
            assert.equal(send('keydown', key, {repeat: true}), false);
            assert.equal(send('keyup', key), false);
        }
    }
    assert.deepEqual(keys, []);
});

test('held keys release once on blur, including repeated presses', () => {
    const {keys, send} = keyboard();
    send('keydown', 'ArrowLeft');
    send('keydown', 'ArrowUp');
    send('keydown', 'ArrowUp', {repeat: true});
    send('blur');
    send('blur');
    send('keyup', 'ArrowUp');
    send('keyup', 'ArrowLeft');
    assert.deepEqual(keys, [80, 82, 82, -80, -82]);
});
