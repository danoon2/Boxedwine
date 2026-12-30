import assert from 'node:assert/strict';
import {inputHandlers} from './browserInputTestHelpers.mjs';
import test from 'node:test';
import vm from 'node:vm';

function keyboard(threaded = false) {
    const keys = [];
    const canvas = new EventTarget();
    const window = new EventTarget();
    const document = new EventTarget();
    vm.runInNewContext(inputHandlers(threaded), {canvas, window, document,
        _boxedwineEmscriptenKey: (scan, key, down) => keys.push(down ? scan : -scan)
    });
    function send(type, code, fields = {}, target = window) {
        const event = new Event(type, {cancelable: true});
        Object.assign(event, {code}, fields);
        target.dispatchEvent(event);
        return event.defaultPrevented;
    }
    return {keys, send, canvas};
}

test('MT: canvas navigation keys prevent scrolling and still reach SDL listeners', () => {
    const {keys, send, canvas} = keyboard(true);
    const received = [];
    for (const type of ['keydown', 'keyup']) {
        canvas.addEventListener(type, event => received.push([type, event.code]));
    }
    for (const code of ['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', 'Space', 'PageUp', 'PageDown', 'Home', 'End']) {
        assert.equal(send('keydown', code, {}, canvas), true, code);
        assert.equal(send('keydown', code, {repeat: true}, canvas), true, code);
        assert.equal(send('keyup', code, {}, canvas), false, code);
        assert.deepEqual(received.splice(0), [['keydown', code], ['keydown', code], ['keyup', code]]);
    }
    assert.deepEqual(keys, []); // No duplicate delivery via the single-threaded route.
});

test('MT: preserve page scrolling outside the canvas and browser shortcuts', () => {
    const {send, canvas} = keyboard(true);
    assert.equal(send('keydown', 'ArrowDown'), false);
    assert.equal(send('keydown', 'Space'), false);
    assert.equal(send('keydown', 'KeyA', {}, canvas), false);
    for (const modifier of ['altKey', 'ctrlKey', 'metaKey']) {
        assert.equal(send('keydown', 'ArrowLeft', {[modifier]: true}, canvas), false);
    }
});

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
