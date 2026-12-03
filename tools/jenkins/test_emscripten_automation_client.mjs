import {readFileSync} from 'node:fs';
import vm from 'node:vm';
import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto, createHash} from 'node:crypto';

const source = readFileSync(new URL('./emscripten-automation-client.js', import.meta.url), 'utf8');

function harness() {
    const requests = [];
    const events = {};
    let sync;
    let progress;
    const context = vm.createContext({
        AUTOMATION_CONFIG: {token: 'test', cwd: '/files', script: '/automation/install/script.txt', archives: {},
            program: 'setup.exe', options: ['-bpp', '16'], args: ['with spaces']},
        Module: {}, ROOT: '/root', Config: {extraZipFiles: ['app.zip'], rootZipFile: 'filesystem.zip'},
        console: {log() {}, warn() {}, error() {}},
        FS: {syncfs(populate, callback) { assert.equal(populate, false); sync = callback; }},
        IDBFS: {quit() { throw new Error('database connection closed before sync'); }},
        fetch: async (path, options) => { requests.push({path, ...options}); return {ok: true, json: async () => ({})}; },
        setInterval(callback) { progress = callback; return 1; }, clearInterval() {}, addEventListener(name, callback) { events[name] = callback; },
        getEmulatorParams: null, emrun_file_dump: null,
        crypto: webcrypto, setTimeout,
    });
    context.failArchiveSetup = () => { context.Config.archiveSetupFailed = true; };
    context.loadFile = () => assert.fail('unexpected unpinned archive');
    vm.runInContext(source, context);
    return {context, requests, events, finishSync: error => sync(error), progress: () => progress()};
}

test('failed progress upload retains output and cannot poison final result delivery', async () => {
    const h = harness();
    const fetch = h.context.fetch;
    let fail = true;
    h.context.fetch = async (path, options) => {
        if (path.endsWith('/log') && fail) {
            fail = false;
            throw new TypeError('interrupted progress upload');
        }
        return fetch(path, options);
    };
    h.context.console.log('before interrupted upload');
    await h.progress();
    h.context.console.log('after interrupted upload');
    h.context.Module.onExit(111);
    await h.finishSync(null);
    const lines = h.requests.filter(r => r.path.endsWith('/log')).flatMap(r => JSON.parse(r.body));
    assert.deepEqual(lines, [
        'before interrupted upload', 'TypeError: interrupted progress upload',
        'after interrupted upload', 'Automation guest exited: 111; flushing filesystem',
    ]);
    const result = JSON.parse(h.requests.find(r => r.path.endsWith('/result')).body);
    assert.equal(result.code, 111);
    assert.deepEqual(result.browserErrors, []);
});

test('overlapping progress flushes preserve output order without concurrent uploads', async () => {
    const h = harness();
    const fetch = h.context.fetch;
    let release;
    let first = true;
    h.context.fetch = async (path, options) => {
        if (path.endsWith('/log') && first) {
            first = false;
            await new Promise(resolve => { release = resolve; });
        }
        return fetch(path, options);
    };
    h.context.console.log('first');
    const progress = h.progress();
    await new Promise(resolve => setImmediate(resolve));
    h.context.console.log('second');
    const queued = h.progress();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(h.requests.length, 0);
    h.context.Module.onExit(111);
    const completion = h.finishSync(null);
    release();
    await Promise.all([progress, queued, completion]);
    const lines = h.requests.filter(r => r.path.endsWith('/log')).flatMap(r => JSON.parse(r.body));
    assert.deepEqual(lines, ['first', 'second', 'Automation guest exited: 111; flushing filesystem']);
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 1);
});

test('completion waits for durable filesystem and screenshot delivery', async () => {
    const h = harness();
    h.context.Module.onRuntimeInitialized();
    h.context.emrun_file_dump('failed.bmp', new Uint8Array([1, 2]));
    h.context.console.log('final output');
    h.context.Module.onExit(111);
    h.context.IDBFS.quit();
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 0);
    await h.finishSync(null);
    assert.equal(JSON.parse(h.requests.at(-1).body).code, 111);
    assert.equal(JSON.parse(h.requests.at(-1).body).syncError, null);
    assert.equal(h.requests[0].path, '/automation/test/file/failed.bmp');
    assert.deepEqual(JSON.parse(h.requests[1].body), ['final output', 'Automation guest exited: 111; flushing filesystem']);
    h.context.Module.onExit(111);
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 1);
});

test('archive downloads retry interrupted and corrupt responses before mounting bytes', async () => {
    const h = harness();
    const bytes = new TextEncoder().encode('original filesystem');
    h.context.AUTOMATION_CONFIG.archives['filesystem.zip'] = {
        size: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex')
    };
    const originalFetch = h.context.fetch;
    let attempts = 0;
    h.context.fetch = async (path, options) => {
        if (path !== '/filesystem.zip') return originalFetch(path, options);
        attempts++;
        if (attempts === 1) throw new TypeError('Failed to fetch');
        const body = attempts === 2 ? new Uint8Array(bytes.length) : bytes;
        return {status: 200, arrayBuffer: async () => body.buffer};
    };
    let mounted;
    await h.context.loadFile('/', 'filesystem.zip', value => { mounted = value; });
    assert.equal(attempts, 3);
    assert.deepEqual(Array.from(mounted), Array.from(bytes));
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 0);
});

test('persistent truncated archive fails after three transfers without mounting or syncing', async () => {
    const h = harness();
    h.context.AUTOMATION_CONFIG.archives['app.zip'] = {size: 10, sha256: 'unused'};
    h.context.FS.syncfs = () => assert.fail('uninitialized guest filesystem');
    const originalFetch = h.context.fetch;
    let attempts = 0;
    h.context.fetch = async (path, options) => {
        if (path !== '/app.zip') return originalFetch(path, options);
        attempts++;
        return {status: 200, arrayBuffer: async () => new ArrayBuffer(3)};
    };
    await h.context.loadFile('/', 'app.zip', () => assert.fail('corrupt archive mounted'));
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(attempts, 3);
    const result = JSON.parse(h.requests.find(r => r.path.endsWith('/result')).body);
    assert.equal(result.reason, 'archive_setup_failed');
    assert.match(result.browserErrors[0], /app.zip after 3 transfers.*size mismatch/);
});

test('an archive callback failure does not download or run the callback again', async () => {
    const h = harness();
    const bytes = new Uint8Array([1, 2, 3]);
    h.context.AUTOMATION_CONFIG.archives['app.zip'] = {
        size: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex')
    };
    const originalFetch = h.context.fetch;
    let attempts = 0, callbacks = 0;
    h.context.fetch = async (path, options) => {
        if (path !== '/app.zip') return originalFetch(path, options);
        attempts++;
        return {status: 200, arrayBuffer: async () => bytes.buffer};
    };
    await h.context.loadFile('/', 'app.zip', async () => { callbacks++; throw new Error('mount failure'); });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(attempts, 1);
    assert.equal(callbacks, 1);
    assert.equal(JSON.parse(h.requests.find(r => r.path.endsWith('/result')).body).reason, 'archive_setup_failed');
});

test('archive setup failure reports promptly without starting or syncing the guest', async () => {
    const h = harness();
    h.context.FS.syncfs = () => assert.fail('guest filesystem does not exist yet');
    h.context.console.error('TypeError: Failed to fetch');
    h.context.failArchiveSetup(new Error('filesystem transfer failed'));
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(h.context.Config.archiveSetupFailed, true);
    const results = h.requests.filter(r => r.path.endsWith('/result'));
    assert.equal(results.length, 1);
    const failure = JSON.parse(results[0].body);
    assert.equal(failure.reason, 'archive_setup_failed');
    assert.match(failure.browserErrors[0], /filesystem transfer failed/);
    assert.equal(failure.code, undefined);
    assert.deepEqual(JSON.parse(h.requests[0].body), ['TypeError: Failed to fetch']);
    h.context.failArchiveSetup(new Error('second failure'));
    h.context.Module.onExit(111);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 1);
});

test('filesystem flush failure cannot be reported as success', async () => {
    const h = harness();
    h.context.Module.onExit(111);
    await h.finishSync(new Error('disk full'));
    assert.match(JSON.parse(h.requests.at(-1).body).syncError, /disk full/);
});

test('uncaught browser errors report promptly without waiting for guest exit or filesystem sync', async () => {
    const h = harness();
    h.context.FS.syncfs = () => assert.fail('failed runtime must not wait for filesystem sync');
    h.events.error({message: 'short message', error: {stack: 'Error: full stack\n    at guest (boxedwine.js:1:42)'}});
    h.events.unhandledrejection({reason: {stack: 'Error: rejected\n    at cleanup (boxedwine.js:1:84)'}});
    h.events.error({message: 'worker without an Error object'});
    h.context.Module.onExit(111);
    await new Promise(resolve => setImmediate(resolve));
    const result = JSON.parse(h.requests.at(-1).body);
    assert.equal(result.reason, 'browser_error');
    assert.equal(result.code, undefined);
    assert.deepEqual(result.browserErrors, [
        'Error: full stack\n    at guest (boxedwine.js:1:42)',
        'Error: rejected\n    at cleanup (boxedwine.js:1:84)',
        'worker without an Error object',
    ]);
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 1);
    const lines = h.requests.filter(r => r.path.endsWith('/log')).flatMap(r => JSON.parse(r.body));
    assert.ok(lines.some(line => line.includes('Error: full stack')));
});

test('an unhandled rejection fails even when onExit is never reached', async () => {
    const h = harness();
    h.context.FS.syncfs = () => assert.fail('unresponsive runtime');
    h.events.unhandledrejection({reason: new Error('worker startup failed')});
    await new Promise(resolve => setImmediate(resolve));
    const result = JSON.parse(h.requests.at(-1).body);
    assert.equal(result.reason, 'browser_rejection');
    assert.match(result.browserErrors[0], /worker startup failed/);
});

test('a browser error during pending filesystem sync wins over a later successful exit report', async () => {
    const h = harness();
    h.context.Module.onExit(111);
    h.events.error({message: 'worker stopped during sync'});
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(JSON.parse(h.requests.at(-1).body).reason, 'browser_error');
    await h.finishSync(null);
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 1);
});

test('late browser errors cannot submit another result after completion', async () => {
    const h = harness();
    h.context.Module.onExit(111);
    await h.finishSync(null);
    h.events.error({message: 'late teardown error'});
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(h.requests.filter(r => r.path.endsWith('/result')).length, 1);
});

test('native options and argv retain boundaries', () => {
    const h = harness();
    assert.deepEqual(Array.from(h.context.getEmulatorParams()), [
        '-root', '/root', '-zip', 'app.zip', '-zip', 'filesystem.zip',
        '-play', '/automation/install/script.txt', '-w', '/files', '-bpp', '16',
        '-env', 'WINE_D3D_CONFIG=webgl=0,webgl_glsl_es=0',
        '-nosound', '-novideo', '/bin/wine', 'setup.exe', 'with spaces',
    ]);
});

test('OpenGL apps enable Wine WebGL and retain the SDL window', () => {
    const h = harness();
    h.context.AUTOMATION_CONFIG.graphics = 'opengl';
    const args = Array.from(h.context.getEmulatorParams());
    assert.ok(args.includes('WINE_D3D_CONFIG=webgl=1,webgl_glsl_es=1'));
    assert.ok(args.includes('-hideWindow'));
    assert.ok(!args.includes('-novideo'));
});
