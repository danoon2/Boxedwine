// Run with node --test tools/jenkins/test_demo_controller.mjs (Node 18+).
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';

const script = readFileSync(new URL('./demo_site/player.js', import.meta.url), 'utf8');

// Exercise the same launch callback as the iframe without downloading Wine.
function player({type = 'Games', app = 'game.zip', supportsController = true, controllerSetup, storage = new Map()} = {}) {
  const elements = new Map(), timers = new Set();
  const config = {apps: {[app]: {title: 'Test', type, supportsController, controllerSetup}}, roots: {}};
  const location = new URL('https://example.org/st/boxedwine.html?overlay=' + app);
  const state = {pads: [], launches: 0, tick: () => [...timers].forEach(fn => fn())};
  function element() {
    return {
      hidden: true, checked: false, disabled: false, firstChild: {},
      dataset: {runtime: 'runner.html'}, classList: {add() {}, remove() {}, toggle() {}},
      querySelector: element, remove() {},
      addEventListener(name, fn) { this[name] = fn; },
      prepend(frame) { state.frame = frame; },
    };
  }
  function find(selector) {
    if (!elements.has(selector)) elements.set(selector, element());
    return elements.get(selector);
  }
  const document = {querySelector: find, createElement() {
    return {...element(), contentWindow: {navigator: {getGamepads: () => state.pads}}};
  }};
  runInNewContext(script.replace('/*@@ARCHIVES@@*/{}', JSON.stringify(config)), {
    document, location, URL, URLSearchParams, window: element(),
    localStorage: {getItem: key => storage.get(key), setItem: (key, value) => storage.set(key, value)},
    setInterval(fn) { timers.add(fn); return fn; }, clearInterval(fn) { timers.delete(fn); },
    setTimeout() {}, clearTimeout() {},
  });
  const wait = find('#wait-controller');
  return Object.assign(state, {
    setup: find('#controller-setup'), link: find('#controller-setup-link'), instructions: find('#controller-instructions'),
    wait, skip: find('#skip-controller'), status: find('#controller-status'), bar: find('#controller-bar'),
    toggle(checked) { wait.checked = checked; wait.change(); wait.onchange(); },
    ready() { state.frame.boxedwineBeforeStart(() => state.launches++); },
    restart() { find('#restart-demo').click(); },
  });
}

function joystick() {
  return {connected: true, index: 1, id: 'Test stick', buttons: [{pressed: false}], axes: [0, 0, -1]};
}

test('launch normally by default and keep the opt-in per game', () => {
  const storage = new Map();
  const p = player({storage});
  p.ready();
  assert.equal(p.launches, 1);
  p.toggle(true);
  assert.equal(player({storage}).wait.checked, true);
  assert.equal(player({storage, app: 'other.zip'}).wait.checked, false);
  assert.equal(p.bar.hidden, false);
  for (const other of [player({type: 'Apps'}), player({storage, supportsController: false})]) {
    assert.equal(other.bar.hidden, true);
    assert.equal(other.frame.boxedwineBeforeStart, undefined);
  }
});

test('show setup instructions only for supported games with setup steps', () => {
  const controllerSetup = 'Add the gamepad to your profile.';
  const game = player({controllerSetup});
  assert.equal(game.setup.hidden, false);
  assert.equal(game.link.hidden, false);
  assert.equal(game.instructions.textContent, controllerSetup);
  for (const other of [player(), player({controllerSetup, supportsController: false}), player({controllerSetup, type: 'Apps'})]) {
    assert.equal(other.setup.hidden, true);
    assert.equal(other.link.hidden, true);
  }
});

test('wait through connection, idle throttle and drift, then start once on movement', () => {
  const p = player();
  p.toggle(true);
  p.ready();
  assert.equal(p.skip.hidden, false);
  const pad = joystick();
  p.pads = [null, pad];
  p.tick();
  assert.equal(p.status.textContent, 'Controller detected');
  pad.axes[0] = 0.02;
  p.tick();
  assert.equal(p.launches, 0);
  pad.axes[0] = 0.8;
  p.tick();
  p.tick();
  assert.equal(p.launches, 1);
  assert.equal(p.skip.hidden, true);
});

test('remember a press during downloads only while that controller stays connected', () => {
  for (const disconnect of [false, true]) {
    const p = player(), pad = joystick();
    p.toggle(true);
    p.pads = [pad];
    pad.buttons[0].pressed = true;
    p.tick();
    pad.buttons[0].pressed = false;
    if (disconnect) p.pads = [];
    p.ready();
    assert.equal(p.launches, disconnect ? 0 : 1);
  }
});

test('restart discards the pending launch, skip once or turn waiting off', () => {
  const p = player();
  p.toggle(true);
  p.ready();
  p.restart();
  p.ready();
  p.skip.onclick();
  assert.equal(p.wait.checked, true);
  assert.equal(p.launches, 1);
  p.restart();
  p.ready();
  p.toggle(false);
  assert.equal(p.launches, 2);
  p.pads = [{...joystick(), buttons: [{pressed: true}]}];
  p.tick();
  assert.equal(p.launches, 2);
});

test('blocked Gamepad API cannot strand a player with waiting enabled', () => {
  const p = player();
  p.toggle(true);
  p.frame.contentWindow.navigator.getGamepads = () => { throw new Error('Permission denied'); };
  p.ready();
  assert.equal(p.wait.disabled, true);
  assert.equal(p.launches, 1);
});
