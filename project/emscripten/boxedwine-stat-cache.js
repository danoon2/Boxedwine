// Stat cache for multi-threaded builds (--post-js).
// Workers run every file system call on the page, so each host stat is a
// blocking round trip, and startup makes tens of thousands of them for the
// same few paths. Workers keep the results of stat64, lstat64 and newfstatat
// for absolute paths, failures included. The page counts every change to its
// file system in shared memory (boxedwine_stat_cache_state in mainloop.cpp),
// and a worker reuses a result only while that count is unchanged.
// ?no-stat-cache turns it off.
(function() {
    // _boxedwine_stat_cache_state is looked up when first used: wasm exports do
    // not exist yet when this runs.
    if (typeof proxyToMainThread !== 'function' || typeof proxiedFunctionTable === 'undefined') {
        return;
    }
    var STAT_SIZE = 96; // sizeof(struct stat), as SYSCALLS.writeStat fills it
    var MAX_ENTRIES = 8192;
    var stateView = null;
    function state() {
        if (!stateView) {
            stateView = new Int32Array(HEAP32.buffer, _boxedwine_stat_cache_state() >>> 0, 2);
        }
        return stateView;
    }
    function heap() {
        if (typeof growMemViews === 'function') {
            growMemViews();
        }
        return HEAPU8;
    }

    if (!ENVIRONMENT_IS_PTHREAD) {
        var disabled = typeof location !== 'undefined' && new URLSearchParams(location.search).has('no-stat-cache');
        var ready = false;
        function changed() {
            if (!ready) {
                try {
                    state();
                } catch (e) {
                    return; // not instantiated yet, so no worker has cached anything
                }
                ready = true;
                if (disabled) {
                    Atomics.store(stateView, 1, 0);
                }
            }
            Atomics.add(stateView, 0, 1);
        }
        // Every way the page changes a file, a directory or its metadata. Higher
        // level calls (open with O_CREAT or O_TRUNC, mkdir, writeFile, IDBFS sync)
        // go through these.
        ['mknod', 'symlink', 'rename', 'rmdir', 'unlink', 'truncate', 'ftruncate', 'chmod', 'fchmod', 'lchmod',
                'chown', 'fchown', 'lchown', 'utime', 'write', 'msync', 'munmap', 'allocate', 'mount', 'unmount'].forEach(name => {
            var fn = FS[name];
            if (typeof fn !== 'function') {
                return;
            }
            FS[name] = function(...args) {
                try {
                    return fn.apply(this, args);
                } finally {
                    // Writes to a terminal (stdout, stderr) change no stat result.
                    var stream = args[0];
                    if (name !== 'write' || !(stream && stream.node && FS.isChrdev(stream.node.mode))) {
                        changed();
                    }
                }
            };
        });
        if (disabled) {
            changed();
        }
        return;
    }

    var statIndex = typeof ___syscall_stat64 === 'function' ? proxiedFunctionTable.indexOf(___syscall_stat64) : -2;
    var lstatIndex = typeof ___syscall_lstat64 === 'function' ? proxiedFunctionTable.indexOf(___syscall_lstat64) : -2;
    var statAtIndex = typeof ___syscall_newfstatat === 'function' ? proxiedFunctionTable.indexOf(___syscall_newfstatat) : -2;
    var cache = new Map(); // kind + path -> {generation, result, bytes}
    var original = proxyToMainThread;
    proxyToMainThread = (funcIndex, emAsmAddr, proxyMode, ...callArgs) => {
        if (emAsmAddr || (funcIndex !== statIndex && funcIndex !== lstatIndex && funcIndex !== statAtIndex)) {
            return original(funcIndex, emAsmAddr, proxyMode, ...callArgs);
        }
        var s;
        try {
            s = state();
        } catch (e) {
            return original(funcIndex, emAsmAddr, proxyMode, ...callArgs);
        }
        if (!Atomics.load(s, 1)) {
            return original(funcIndex, emAsmAddr, proxyMode, ...callArgs);
        }
        var pathPtr, buf, key;
        if (funcIndex === statAtIndex) {
            pathPtr = callArgs[1];
            buf = callArgs[2];
            key = 'a' + callArgs[3] + ':';
        } else {
            pathPtr = callArgs[0];
            buf = callArgs[1];
            key = funcIndex === statIndex ? 's:' : 'l:';
        }
        var path = UTF8ToString(pathPtr >>> 0);
        if (path.charCodeAt(0) !== 47) { // relative paths depend on the cwd
            return original(funcIndex, emAsmAddr, proxyMode, ...callArgs);
        }
        key += path;
        buf >>>= 0;
        var generation = Atomics.load(s, 0);
        var entry = cache.get(key);
        if (entry && entry.generation === generation) {
            if (entry.bytes) {
                heap().set(entry.bytes, buf);
            }
            return entry.result;
        }
        var result = original(funcIndex, emAsmAddr, proxyMode, ...callArgs);
        if (cache.size >= MAX_ENTRIES) {
            cache.clear();
        }
        cache.set(key, {generation, result, bytes: result === 0 ? heap().slice(buf, buf + STAT_SIZE) : null});
        return result;
    };
})();
