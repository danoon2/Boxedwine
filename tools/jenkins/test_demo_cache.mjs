// Run with node --test tools/jenkins/test_demo_cache.mjs (Node 18+).
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import { createHash, webcrypto } from 'node:crypto';

const script = readFileSync(new URL('./demo_site/cache.js', import.meta.url), 'utf8');
const zip = value => Buffer.from('PK\x03\x04' + value);
const sha = bytes => createHash('sha256').update(bytes).digest('hex');

function browser(ResponseType = Response) {
  const data = new Map(), calls = [], events = [], locks = new Map();
  const cache = {
    match: async key => data.get(key)?.clone(),
    put: async (key, response) => data.set(key, response),
    delete: async key => data.delete(key),
  };
  const navigator = {locks: {request(key, fn) {
    const result = (locks.get(key) || Promise.resolve()).then(fn);
    locks.set(key, result.catch(() => {}));
    return result;
  }}};
  function launch({path = 'master/42/st-jit', version = '67', root = zip('a'),
                   app = zip('x'), revision = '1', type = 'app', shared = false,
                   fetch, storage = true, onReport} = {}) {
    const location = new URL('https://example.org/builds/demos/build/' + path +
      '/boxedwine.html?root=system.zip&' + type + '=game.zip');
    const appBase = shared ? '/builds/demos/apps/' : '';
    const rootBase = shared ? '/v2/' + version + '/' : '';
    const window = {
      crypto: webcrypto,
      caches: storage ? {open: async () => cache} : undefined,
      fetch: async (input, options) => {
        calls.push(input);
        if (fetch) return fetch(input, options);
        return new Response(input.endsWith('system.zip') ? root : app);
      },
    };
    const install = runInNewContext(script + '\ninstallDemoCache', {
      window, location, navigator, crypto: webcrypto, performance, URL, URLSearchParams,
      Response: ResponseType, Request, Headers, TransformStream,
    });
    install({
      roots: {'system.zip': {version, base: rootBase, sha256: sha(root), bytes: root.length}},
      apps: {'game.zip': {revision, base: appBase, bytes: app.length}},
    }, (entry, status) => {
      events.push([entry.kind, status]);
      onReport?.();
    });
    return {game: () => window.fetch(appBase + 'game.zip'), system: () => window.fetch(rootBase + 'system.zip'),
      fetch: window.fetch};
  }
  return {launch, cache, data, calls, events, navigator};
}

test('branch, build, target and app/overlay URLs share the same archives, including simultaneous tabs', async () => {
  const {launch, calls, data, events} = browser();
  const a = launch({shared: true});
  const b = launch({path: 'PR-9/7/mt', type: 'overlay'});
  const result = await Promise.all([a.game(), b.game(), a.system(), b.system()]);
  assert.deepEqual(await Promise.all(result.map(r => r.text())), ['x','x','a','a'].map(x => zip(x).toString()));
  assert.equal(calls.length, 2);
  assert.equal(data.size, 2);
  assert.equal(events.filter(([, status]) => status === 'Cached').length, 2);
});

test('keep filesystem pins side by side and invalidate same-size replacements independently', async () => {
  const {launch, calls, data} = browser();
  const first = launch();
  await first.system();
  await first.game();
  const second = launch({version:'69'});
  await second.system();
  await second.game();
  assert.equal(calls.length, 3);
  const third = launch({version:'69', root:zip('b'), revision:'2', app:zip('y')});
  assert.equal(await (await third.system()).text(), zip('b').toString());
  assert.equal(await (await third.game()).text(), zip('y').toString());
  assert.equal(await (await first.system()).text(), zip('a').toString());
  assert.equal(await (await first.game()).text(), zip('x').toString());
  assert.equal(calls.length, 5);
  assert.equal(data.size, 5);
});

test('bypass unrelated requests and nonstandard URLs', async () => {
  const {launch, calls, data} = browser();
  const {fetch} = launch();
  await fetch('game.zip', {method:'HEAD'});
  await fetch('game.zip', {headers:{Range:'bytes=0-100'}});
  await fetch('game-jit-modules.zip');
  await fetch('/different/system.zip');
  await fetch('https://other.example/game.zip');
  assert.equal(calls.length, 5);
  assert.equal(data.size, 0);
});

test('network failures do not retry and invalid downloads never populate the cache', async () => {
  const {launch, calls, data} = browser();
  await assert.rejects(launch({fetch: async () => { throw Error('offline'); }}).game(), /offline/);
  assert.equal((await launch({fetch: () => new Response(null, {status:404})}).system()).status, 404);
  await launch({fetch: () => new Response('<bad>')}).game();
  await launch({fetch: () => new Response(zip(''))}).game();
  await assert.rejects(launch({fetch: () => new Response(zip('b'))}).system(), /revision/);
  assert.equal(calls.length, 5);
  assert.equal(data.size, 0);
});

test('disabled storage, locks and quota failures leave downloads usable', async () => {
  const {launch, calls, data, cache, navigator} = browser();
  assert.equal(await (await launch({storage:false}).game()).text(), zip('x').toString());
  navigator.locks.request = async () => { throw Error('blocked'); };
  cache.put = async () => { throw Error('full'); };
  assert.equal(await (await launch().system()).text(), zip('a').toString());
  assert.equal(calls.length, 2);
  assert.equal(data.size, 0);
});

test('large ZIPs load and replay when Chrome cannot spool a Blob to disk', async () => {
  class NoBlobResponse extends Response {
    async blob() { throw new TypeError('Failed to fetch'); }
  }
  const {launch, calls, cache, data} = browser(NoBlobResponse);
  cache.match = async key => {
    const hit = data.get(key);
    if (hit) return new NoBlobResponse(hit.clone().body);
  };
  const app = Buffer.alloc(11 * 1024 * 1024);
  zip('halo').copy(app);
  app[app.length - 1] = 42;
  for (let i = 0; i < 2; i++) {
    const player = launch({app});
    assert.deepEqual(Buffer.from(await (await player.game()).arrayBuffer()), app);
    assert.deepEqual(Buffer.from(await (await player.system()).arrayBuffer()), zip('a'));
  }
  assert.deepEqual(calls, ['game.zip', 'system.zip']);
});

test('replace a damaged cache entry on the next launch', async () => {
  const {launch, calls, data} = browser();
  await launch().game();
  data.set(data.keys().next().value, new Response('oops'));
  assert.equal(await (await launch().game()).text(), zip('x').toString());
  await launch().game();
  assert.equal(calls.length, 2);
});

test('report a cached filesystem early and consume the prefetched response once', {timeout: 3000}, async () => {
  const {launch, events, calls} = browser();
  await launch().system();
  events.length = 0;
  let next;
  await new Promise(resolve => {
    next = launch({path: 'other/12/mt-jit', shared: true, onReport: resolve});
  });
  assert.deepEqual(events, [['filesystem', 'Cached']]);
  const reads = await Promise.all([next.system(), next.system()]);
  for (const result of reads) assert.equal(await result.text(), zip('a').toString());
  assert.equal(calls.length, 1);
});
