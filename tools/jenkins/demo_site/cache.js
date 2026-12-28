// Intercept only full ZIP reads from this build's launch URLs. The shell still
// owns saves, JIT modules, CD images, custom URLs and partial requests.
function installDemoCache(config, report) {
  const params = new URLSearchParams(location.search);
  const assets = new Map();
  // .../demos/build/<branch>/<number>/<mode>/runner-<digest>.html
  const scope = new URL('../../../../', location.href);
  const cacheName = 'boxedwine-jenkins-v1:' + scope.pathname;
  const fetch = window.fetch.bind(window);
  for (const param of ['app', 'overlay', 'root']) {
    const system = param === 'root';
    const records = system ? config.roots : config.apps;
    for (const name of (params.get(param) || '').split(';')) {
      const entry = records[name];
      if (!entry?.bytes || !(system ? entry.sha256 : entry.revision)) continue;
      const url = new URL(encodeURIComponent(name), new URL(entry.base || './', location.href));
      // The directory and build ID can change without changing the ZIP.
      const kind = system ? 'filesystem' : 'demo';
      const key = new URL('cache/' + kind + '/' + encodeURIComponent(name), scope);
      if (system) key.searchParams.set('version', entry.version);
      key.searchParams.set('revision', system ? entry.sha256 : entry.revision);
      key.searchParams.set('bytes', entry.bytes);
      assets.set(url.href, {...entry, name, kind, key: key.href});
    }
  }

  function validZip(buffer, entry) {
    if (buffer.byteLength !== entry.bytes || buffer.byteLength < 4) return false;
    const prefix = new Uint8Array(buffer, 0, 4);
    return prefix[0] === 80 && prefix[1] === 75 && prefix[2] === 3 && prefix[3] === 4;
  }

  const storage = (async () => {
    try {
      return await window.caches.open(cacheName);
    } catch {
      // Storage may be unavailable on HTTP, in private mode or under policy.
      return null;
    }
  })();

  async function read(entry) {
    const cache = await storage;
    if (!cache) return null;
    try {
      const hit = await cache.match(entry.key);
      if (hit?.status !== 200) return null;
      const buffer = await hit.arrayBuffer();
      if (validZip(buffer, entry)) {
        report(entry, 'Cached', buffer.byteLength);
        return new Response(buffer);
      }
    } catch {
      // A successful download can replace an unreadable entry.
    }
    return null;
  }

  // Check the filesystem while the engine starts. Otherwise the estimate for
  // a new game would include system files already stored by a previous build.
  for (const entry of assets.values()) {
    if (entry.kind === 'filesystem') entry.initial = read(entry);
  }

  async function load(entry, input, options) {
    const hit = await read(entry);
    if (hit) return hit;
    const cache = await storage;
    report(entry, 'Downloading', 0);
    const response = await fetch(input, {...options, cache: 'no-store'});
    if (response.status !== 200) {
      report(entry, 'HTTP ' + response.status, 0);
      return response;
    }
    let body = response;
    if (response.body && typeof TransformStream === 'function') {
      let bytes = 0, last = 0;
      body = new Response(response.body.pipeThrough(new TransformStream({
        transform(chunk, controller) {
          controller.enqueue(chunk);
          bytes += chunk.byteLength;
          if (performance.now() - last >= 200) {
            last = performance.now();
            report(entry, 'Downloading', bytes);
          }
        }
      })));
    }
    // Chrome can abort a large blob() read when temporary disk space is low,
    // before the optional cache write. Read the bytes the shell needs directly.
    const buffer = await body.arrayBuffer();
    if (validZip(buffer, entry)) {
      if (entry.sha256 && window.crypto?.subtle) {
        const hash = await crypto.subtle.digest('SHA-256', buffer);
        const sha256 = Array.from(new Uint8Array(hash), b => b.toString(16).padStart(2, '0')).join('');
        if (sha256 !== entry.sha256) throw new Error('Wrong filesystem revision for ' + entry.name);
      }
      if (cache) {
        try {
          await cache.put(entry.key, new Response(buffer));
        } catch {
          // Quota exhaustion must not prevent this launch or repeat the download.
        }
      }
    } else if (entry.kind === 'filesystem') {
      throw new Error('Invalid filesystem download for ' + entry.name);
    }
    // An old build may still link to a shared demo that has since been replaced.
    // Let the shell open it, but never store it under the old size.
    report(entry, 'Ready', buffer.byteLength);
    return new Response(buffer);
  }

  window.fetch = async (input, options) => {
    const request = input instanceof Request ? input : null;
    const url = new URL(request ? request.url : input, location.href);
    const entry = assets.get(url.href);
    if (!entry || (options?.method || request?.method || 'GET') !== 'GET' ||
        new Headers(options?.headers || request?.headers).has('Range')) {
      return fetch(input, options);
    }
    try {
      const initial = entry.initial;
      entry.initial = null;
      if (initial) {
        const hit = await initial;
        if (hit) return hit;
      }
      // Serialize the lookup and fill across player tabs for just this archive.
      if (navigator.locks) {
        let started = false;
        try {
          return await navigator.locks.request(entry.key, () => {
            started = true;
            return load(entry, input, options);
          });
        } catch (error) {
          if (started) throw error;
        }
      }
      return await load(entry, input, options);
    } catch (error) {
      report(entry, 'Failed', 0);
      throw error;
    }
  };
}
