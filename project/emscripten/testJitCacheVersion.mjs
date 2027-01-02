// Run with: node testJitCacheVersion.mjs [path/to/binaryen_js.js]
// Exercise the production ZIP importer and offline pipeline with old/current
// flat and grouped caches. No browser or guest filesystem is required.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';
import { deflateRawSync, inflateRawSync } from 'node:zlib';

const here = dirname(fileURLToPath(import.meta.url));
const shell = fs.readFileSync(join(here, 'boxedwine-shell.js'), 'utf8');
const pipelinePath = join(here, 'boxedwine-wasm-jit-cache-pipeline.mjs');
const pipeline = fs.readFileSync(pipelinePath, 'utf8');
function between(source, begin, end) {
    const start = source.indexOf(begin);
    const stop = source.indexOf(end, start);
    assert(start >= 0 && stop > start, `Missing production code: ${begin}`);
    return source.slice(start, stop);
}
const zipContext = vm.createContext({ Buffer, Uint32Array, deflateRawSync, inflateRawSync });
vm.runInContext(between(pipeline, 'function readU16(', 'function isWasm('), zipContext);
const importer = between(shell, 'var BOXEDWINE_WASM_JIT_CACHE_VERSION', 'function getBase64Data(') +
    between(shell, 'async function importJitModulesFromBuffer(', 'async function saveJitModules(');

// (module (import "env" "memory" (memory 1))
//   (func (export "b0") (result i32) i32.const 0 i32.load))
const wasm = Buffer.from([
    0, 97, 115, 109, 1, 0, 0, 0,
    1, 5, 1, 96, 0, 1, 127,
    2, 15, 1, 3, 101, 110, 118, 6, 109, 101, 109, 111, 114, 121, 2, 0, 1,
    3, 2, 1, 0, 7, 6, 1, 2, 98, 48, 0, 0,
    10, 9, 1, 7, 0, 65, 0, 40, 2, 0, 11
]);
const memory = new WebAssembly.Memory({ initial: 1 });
new Int32Array(memory.buffer)[0] = 42;
function flatEntries(version) {
    const key = `${version}-00001000-00000001`;
    return [
        { name: `${key}.wasm`, data: wasm },
        { name: 'boxedwine-jit-manifest.json', data: Buffer.from(JSON.stringify({
            version: 1, cacheVersion: version,
            runtime: { cpu: { blockInstructionCountOffset: 0, yieldOffset: 4 },
                scheduler: { contextTimeRemainingPtr: 0 } },
            entries: [{ key, eip: 4096, blockHash: 1, opCount: 1, emulatedLen: 1 }]
        })) }
    ];
}

// Keep the EIP and block hash identical across versions. A v6 block can
// have the same guest instructions but different relocation slot indices.
for (const version of ['v5', 'v6', 'v7']) {
    for (const mt of [false, true]) {
        for (const compression of [0, 6]) {
            const Module = {
                wasmJitCache: new Map(), wasmJitCompiledCache: new Map(),
                wasmJitGroupModules: new Map(), wasmJitGroupEntryMap: new Map()
            };
            if (mt) Module._wasm_jit_mt_register = () => {};
            const warnings = [];
            const context = vm.createContext({
                Module, WebAssembly, Uint8Array, DataView, TextDecoder, Map, Set,
                console: { log() {}, warn(...args) { warnings.push(args.join(' ')); } },
                inflateRaw: async (data) => inflateRawSync(data)
            });
            vm.runInContext(importer, context);
            const key = `${version}-00001000-00000001`;
            const entries = flatEntries(version).concat([
                { name: 'groups/group-0000.wasm', data: wasm },
                { name: 'boxedwine-jit-grouped-manifest.json', data: Buffer.from(JSON.stringify({
                    format: 'boxedwine-wasm-jit-grouped-cache', cacheVersion: version, mt,
                    groups: [{ path: 'groups/group-0000.wasm', entries: [{ key, exportName: 'b0' }] }]
                })) }
            ]);
            await context.importJitModulesFromBuffer(zipContext.buildZip(entries, compression));
            assert(!warnings.some((warning) => /import failed|precompile failed/.test(warning)), warnings.join('\n'));
            if (version !== 'v7') {
                assert.equal(Module.wasmJitCache.size, 0, 'old flat cache must be rejected');
                assert.equal(Module.wasmJitCompiledCache.size, 0);
                assert.equal(Module.wasmJitGroupedManifest, null, 'old grouped cache must be rejected');
                assert.equal(Module.wasmJitGroupModules.size, 0, 'discard modules from rejected groups');
                assert.equal(Module.wasmJitGroupEntryMap.size, 0);
                assert.equal(Module.wasmJitMtPendingGroups, undefined);
            } else {
                assert.equal(Module.wasmJitCache.size, 1, 'current flat cache must be accepted');
                assert.equal(Module.wasmJitGroupedManifest.cacheVersion, 'v7');
                if (mt) {
                    assert.equal(Module.wasmJitMtPendingGroups.length, 1);
                } else {
                    assert.equal(new WebAssembly.Instance(Module.wasmJitCompiledCache.get(key), { env: { memory } }).exports.b0(), 42);
                    assert.equal(Module.wasmJitGroupModules.size, 1);
                    assert.equal(Module.wasmJitGroupEntryMap.get(key).exportName, 'b0');
                }
            }
        }
    }
}

// Match the JIT's (cpu, relocBase) ABI and its fetchNextOp helper at index 6.
// A caller stores its successor EIP and dispatches. The last block exposes
// the count it sees on entry, before an adaptive loop would size its budget.
function dispatchBlock(nextEip) {
    const { writeWasmUleb: uleb, writeWasmSleb: sleb, wasmNameBytes: name } = zipContext;
    const section = (id, bytes) => [id, ...uleb(bytes.length), ...bytes];
    const imports = [8, ...name('env'), ...name('memory'), 2, 0, 1];
    for (let i = 0; i < 7; i++) imports.push(...name('helpers'), ...name('fn_' + i), 0, 0);
    const body = nextEip ? [
        0, 0x20, 0, 0x41, ...sleb(nextEip), 0x36, 2, 112, // cpu->eip = nextEip
        0x20, 0, 0x10, 6, 0x0f, 0x0b, // fetchNextOp(cpu); return
    ] : [
        0, 0x20, 0, 0x20, 0, 0x28, 2, 0, 0x36, 2, 8, 0x0b, // observed = cpu->blockInstructionCount
    ];
    return Buffer.from([0, 97, 115, 109, 1, 0, 0, 0,
        ...section(1, [2, 0x60, 1, 0x7f, 0, 0x60, 2, 0x7f, 0x7f, 0]),
        ...section(2, imports), ...section(3, [1, 1]),
        ...section(7, [1, ...name('execute'), 0, 7]),
        ...section(10, [1, ...uleb(body.length), ...body])]);
}

function testGroupedAccounting(runPipeline, input, output) {
    // A two-op prefix calls a one-op caller, which enters a four-op loop.
    // The loop's internal backedge makes only the second edge touch a cycle.
    const entries = [2, 1, 4].map((opCount, i) => ({
        key: `v7-0000${i + 1}000-00000001`, eip: (i + 1) * 4096, blockHash: 1, opCount,
        exits: i < 2 ? { next1: { count: 1, firstTarget: (i + 2) * 4096 } }
            : { jump: { count: 1, firstTarget: 12288 } },
    }));
    const runtime = { cpu: { blockInstructionCountOffset: 0, yieldOffset: 4 },
        scheduler: { contextTimeRemainingPtr: 256 } };
    const files = entries.map(entry => ({
        name: entry.key + '.wasm', data: dispatchBlock(entry.exits.next1?.firstTarget),
    }));
    const heap = new Uint32Array(memory.buffer);
    let dispatches = 0, blocks;
    const helpers = Object.fromEntries(Array.from({ length: 7 }, (_, i) =>
        ['fn_' + i, () => { assert.equal(i, 6); dispatches++; }]));
    function build() {
        const manifest = { version: 1, cacheVersion: 'v7', runtime, entries };
        fs.writeFileSync(input, zipContext.buildZip([...files, {
            name: 'boxedwine-jit-manifest.json', data: Buffer.from(JSON.stringify(manifest)),
        }], 0));
        const result = runPipeline(input, output);
        assert.equal(result.status, 0, result.stderr);
        const group = zipContext.parseZip(fs.readFileSync(output)).find(e => e.name.endsWith('.wasm'));
        blocks = new WebAssembly.Instance(new WebAssembly.Module(group.data), { env: { memory }, helpers }).exports;
    }
    function run(index, budget, yielding = false) {
        heap.fill(0);
        heap[0] = entries[index].opCount; // dispatcher charged the initial block
        heap[1] = Number(yielding);
        heap[256 / 4] = budget;
        dispatches = 0;
        blocks[entries[index].key](0, 0);
        assert.equal(heap[1], Number(yielding), 'grouped dispatch must preserve the yield flag');
        return { charged: heap[0], observed: heap[2], dispatches };
    }
    build();
    assert.deepEqual(run(1, 5), { charged: 5, observed: 5, dispatches: 0 });
    assert.deepEqual(run(0, 7), { charged: 7, observed: 7, dispatches: 0 });
    assert.deepEqual(run(0, 2), { charged: 2, observed: 0, dispatches: 1 });
    assert.equal(heap[112 / 4], entries[1].eip, 'budget exhaustion must stop at the first successor');
    assert.deepEqual(run(0, 3), { charged: 3, observed: 0, dispatches: 1 });
    assert.deepEqual(run(1, 1), { charged: 1, observed: 0, dispatches: 1 });
    assert.deepEqual(run(0, 7, true), { charged: 2, observed: 0, dispatches: 1 });
    assert.equal(heap[112 / 4], entries[1].eip, 'yield must stop at the first successor');

    // A missing count must leave a dispatcher exit instead of guessing a charge.
    delete entries[2].opCount;
    build();
    assert.deepEqual(run(1, 5), { charged: 1, observed: 0, dispatches: 1 });

    // MT keeps its plain prefix tail call and dispatches the cyclic edge.
    entries[2].opCount = 4;
    runtime.scheduler.contextTimeRemainingPtr = 0;
    build();
    assert.deepEqual(run(0, 7), { charged: 2, observed: 0, dispatches: 1 });
    assert.equal(heap[112 / 4], entries[2].eip, 'MT must dispatch at the loop');
}

const temp = fs.mkdtempSync(join(tmpdir(), 'boxedwine-cache-version-'));
try {
    const oldZip = join(temp, 'old.zip');
    const currentZip = join(temp, 'current.zip');
    const flatZip = join(temp, 'flat.zip');
    const groupedZip = join(temp, 'grouped.zip');
    fs.writeFileSync(oldZip, zipContext.buildZip(flatEntries('v6'), 0));
    fs.writeFileSync(currentZip, zipContext.buildZip(flatEntries('v7'), 0));
    function runPipeline(...args) {
        return spawnSync(process.execPath, [pipelinePath, '--binaryen-js',
            process.argv[2] || join(here, 'binaryen_js.js'), ...args], { encoding: 'utf8' });
    }
    const rejected = runPipeline('--flat', oldZip, flatZip);
    assert.equal(rejected.status, 1);
    assert.match(rejected.stderr, /not v7; record a new cache/);
    assert(!fs.existsSync(flatZip), 'old modules must not be relabeled as current');
    const flat = runPipeline('--flat', currentZip, flatZip);
    assert.equal(flat.status, 0, flat.stderr);
    const flatManifest = zipContext.parseZip(fs.readFileSync(flatZip))
        .find((entry) => entry.name === 'boxedwine-jit-manifest.json');
    assert.equal(JSON.parse(flatManifest.data).cacheVersion, 'v7');
    // Flat output must retain its version so it can be fed back into grouping.
    const grouped = runPipeline(flatZip, groupedZip);
    assert.equal(grouped.status, 0, grouped.stderr);
    const groupedManifest = zipContext.parseZip(fs.readFileSync(groupedZip))
        .find((entry) => entry.name === 'boxedwine-jit-grouped-manifest.json');
    assert.equal(JSON.parse(groupedManifest.data).cacheVersion, 'v7');
    testGroupedAccounting(runPipeline, join(temp, 'calls.zip'), join(temp, 'merged-calls.zip'));
} finally {
    assert(fs.realpathSync(temp).startsWith(fs.realpathSync(tmpdir()) + sep));
    fs.rmSync(temp, { recursive: true });
}
console.log('PASS: old WASM caches rejected; v7 caches round-trip and grouped calls charge their targets');
