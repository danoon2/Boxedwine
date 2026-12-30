// This runs between boxedwine-shell.js and boxedwine.js in the engine frame.
// Opening the runner directly leaves the original Emscripten UI intact.
const config = window.frameElement?.boxedwineConfig;
if (!config) return;
Module.boxedwineBeforeStart = window.frameElement.boxedwineBeforeStart;

const notify = (type, text = '') =>
  parent.postMessage({source: 'boxedwine-player', type, text}, location.origin);
let pendingLog = '', flushTimer, started = false;

function log(text) {
  pendingLog = (pendingLog + text + '\n').slice(-100000);
  if (!flushTimer) flushTimer = setTimeout(() => {
    notify('log', pendingLog);
    pendingLog = '';
    flushTimer = null;
  }, 150);
}

function fail(error) {
  log(String(error));
  notify('error', String(error));
}

function markStarted() {
  if (!started) notify('started');
  started = true;
}

installDemoCache(config, (entry, status, bytes) => {
  if (status === 'Failed' || status.startsWith('HTTP ')) {
    fail(entry.name + ' — ' + status);
    return;
  }
  notify('download', {
    kind: entry.kind === 'filesystem' ? 'system' : 'demo',
    loaded: bytes, total: entry.bytes,
    done: status === 'Ready' || status === 'Cached', cached: status === 'Cached'
  });
});

// Retain the optional CD, JIT and file controls. Only the two checkboxes and
// the console have replacements in the surrounding page.
const style = document.createElement('style');
style.textContent = `
  html,body {background:#171c32}
  #loading,#console,#controls input[type=checkbox] {display:none}
  #controls {font-size:0;padding:0}
  #controls button,#controls select {font-size:14px}
  #dropzone {padding:0}
  div.emscripten_border {border:0}
  .modalDialog:not(:target) {visibility:hidden}
  #canvas:focus-visible {outline-offset:-2px}
`;
document.head.append(style);
const canvas = document.getElementById('canvas');
canvas.tabIndex = 0;
canvas.setAttribute('aria-label', 'Demo screen');
document.getElementById('showConsole').checked = false;
toggleConsole();

for (const name of ['print', 'printErr']) {
  const original = Module[name];
  Module[name] = function(...args) {
    original.apply(this, args);
    const output = document.getElementById('output');
    if (output.value.length > 100000) output.value = output.value.slice(-100000);
    log(args.join(' '));
  };
}
const setStatus = Module.setStatus;
Module.setStatus = function(text) {
  setStatus.call(this, text);
  if (text) notify('status', text);
  if (/Exception thrown|Unable to prepare demo/i.test(text)) fail(text);
  // Manual launches can ask the user for a file before the first window.
  if (!text && typeof awaitingStart !== 'undefined' && awaitingStart) notify('manual');
};
window.addEventListener('hashchange', () => {
  if (location.hash === '#openModalExe') notify('manual');
});
const present = Module.boxedwinePresentFrame;
if (present) Module.boxedwinePresentFrame = function(...args) {
  const result = present.apply(this, args);
  markStarted();
  return result;
};
Module.postRun.push(markStarted);
Module.onAbort = fail;
Module.onExit = code => {
  log('Demo exited (' + code + ').');
  notify('ended');
};
window.addEventListener('error', event => fail(event.message || 'Unable to load the emulator.'), true);
window.addEventListener('unhandledrejection', event => fail(event.reason));
