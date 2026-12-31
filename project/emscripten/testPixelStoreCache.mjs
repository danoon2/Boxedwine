// Execute the production EM_JS body against the WebGL pixel-store contract.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const source = readFileSync(new URL('../../source/opengl/glMarshal.cpp', import.meta.url), 'utf8');
const match = source.match(/EM_JS\(int,\s*boxedwine_get_pixel_store,\s*\(int pname\),\s*\{([\s\S]*?)\n\}\);/);
assert.ok(match, 'production pixel-store bridge body');

const UNPACK_ROW_LENGTH = 0x0cf2, UNPACK_ALIGNMENT = 0x0cf5, PACK_ALIGNMENT = 0x0d05;
const PACK_SKIP_IMAGES = 0x806b, UNPACK_FLIP_Y_WEBGL = 0x9240;
const INVALID_ENUM = 0x0500, INVALID_VALUE = 0x0501;
// UNPACK_/PACK_ ROW_LENGTH, SKIP_ROWS, SKIP_PIXELS, ALIGNMENT; UNPACK_ SKIP_IMAGES, IMAGE_HEIGHT.
const webgl2 = [0x0cf2, 0x0cf3, 0x0cf4, 0x0cf5, 0x0d02, 0x0d03, 0x0d04, 0x0d05, 0x806d, 0x806e];
const webgl1 = [UNPACK_ALIGNMENT, PACK_ALIGNMENT];

class Context {
    constructor(names = webgl2) {
        this.state = new Map(names.map(name => [name, name === UNPACK_ALIGNMENT || name === PACK_ALIGNMENT ? 4 : 0]));
        this.queries = 0;
        this.errors = [];
    }
    getParameter(name) {
        this.queries++;
        if (!this.state.has(name)) { this.errors.push(INVALID_ENUM); return null; }
        return this.state.get(name);
    }
    pixelStorei(name, value) {
        if (name === UNPACK_FLIP_Y_WEBGL) return;
        if (!this.state.has(name)) { this.errors.push(INVALID_ENUM); return; }
        const alignment = name === UNPACK_ALIGNMENT || name === PACK_ALIGNMENT;
        if (alignment ? ![1, 2, 4, 8].includes(value) : value < 0) { this.errors.push(INVALID_VALUE); return; }
        this.state.set(name, value);
    }
}
const globals = vm.createContext({GLctx: null});
const query = vm.runInContext(`(function(pname) {${match[1]}\n})`, globals);
const use = context => { globals.GLctx = context; return context; };

test('a repeated query does not ask the browser again', () => {
    const gl = use(new Context());
    for (let i = 0; i < 3; i++) for (const name of webgl2) assert.equal(query(name), gl.state.get(name));
    assert.equal(gl.queries, webgl2.length);
});
test('a value set before the first query is found', () => {
    const gl = use(new Context());
    gl.pixelStorei(UNPACK_ROW_LENGTH, 320);
    assert.equal(query(UNPACK_ROW_LENGTH), 320);
});
test('later changes are followed without asking the browser', () => {
    const gl = use(new Context());
    for (const name of webgl2) query(name);
    const queries = gl.queries;
    for (const [name, value] of [[UNPACK_ROW_LENGTH, 640], [UNPACK_ROW_LENGTH, 0], [UNPACK_ALIGNMENT, 1], [PACK_ALIGNMENT, 8]]) {
        gl.pixelStorei(name, value);
        assert.equal(gl.state.get(name), value, 'the browser still receives the change');
        assert.equal(query(name), value);
    }
    assert.equal(gl.queries, queries);
});
test('rejected values keep the old setting and still raise the error', () => {
    const gl = use(new Context());
    for (const name of webgl2) query(name);
    for (const name of webgl2) {
        for (const value of [-1, 3, 16, 0]) {
            gl.pixelStorei(name, value);
            assert.equal(query(name), gl.state.get(name), `name=${name.toString(16)} value=${value}`);
        }
    }
    assert.ok(gl.errors.every(error => error === INVALID_VALUE));
    assert.equal(gl.errors.length, 8 * 1 + 2 * 4);
});
test('each context has its own values, including after switching back', () => {
    const a = use(new Context());
    query(UNPACK_ROW_LENGTH);
    a.pixelStorei(UNPACK_ROW_LENGTH, 11);
    const b = use(new Context());
    assert.equal(query(UNPACK_ROW_LENGTH), 0);
    b.pixelStorei(UNPACK_ROW_LENGTH, 22);
    a.pixelStorei(UNPACK_ALIGNMENT, 2); // not the current context
    use(a);
    assert.equal(query(UNPACK_ROW_LENGTH), 11);
    assert.equal(query(UNPACK_ALIGNMENT), 2);
    use(b);
    assert.equal(query(UNPACK_ROW_LENGTH), 22);
    assert.equal(query(UNPACK_ALIGNMENT), 4);
});
test('settings the context does not have fall back to glGetIntegerv every time', () => {
    const gl = use(new Context());
    assert.equal(query(PACK_SKIP_IMAGES), -1);
    gl.pixelStorei(PACK_SKIP_IMAGES, 5);
    assert.equal(query(PACK_SKIP_IMAGES), -1);
    const old = use(new Context(webgl1));
    old.pixelStorei(UNPACK_ROW_LENGTH, 5);
    assert.equal(query(UNPACK_ROW_LENGTH), -1);
    assert.equal(query(UNPACK_ALIGNMENT), 4);
});
test('unrelated settings pass through', () => {
    const gl = use(new Context());
    query(UNPACK_ROW_LENGTH);
    gl.pixelStorei(UNPACK_FLIP_Y_WEBGL, 1);
    assert.equal(query(UNPACK_ROW_LENGTH), 0);
    assert.deepEqual(gl.errors, []);
});
test('no context on this thread falls back', () => {
    for (const none of [null, undefined]) { use(none); assert.equal(query(UNPACK_ROW_LENGTH), -1); }
});
