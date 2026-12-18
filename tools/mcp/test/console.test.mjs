import test from 'node:test';
import assert from 'node:assert/strict';
import { areaIndex, gamepadMask, joystickInput, padAxes, playerTurn, readList, toggleBrowserFullscreen } from '../mobile/console.js';
import { missionOptions } from '../mobile-server.mjs';

test('standard pads support diagonals and strip GBA shoulders on Game Boy', () => {
  const pad = { mapping: 'standard', axes: [-.8, .9], buttons: [{ pressed: true }, {}, {}, {}, { pressed: true }] };
  assert.equal(gamepadMask(pad, true), 1 | 32 | 128 | 512);
  assert.equal(gamepadMask(pad, false), 1 | 32 | 128);
  assert.equal(gamepadMask(undefined, true), 0);
  assert.equal(gamepadMask({ ...pad, mapping: '' }, true), 0);
});

test('mobile missions accept only known presets and bounded timers', () => {
  assert.deepEqual(missionOptions({ goal: 'gym', style: 'fast', minutes: 15 }),
    { mission: 'Win the next gym badge. Prioritize speed.', minutes: 15 });
  assert.deepEqual(missionOptions({ goal: 'custom instructions', style: '__proto__', minutes: 20000 }), {});
});

test('library and journal tolerate damaged storage', () => {
  assert.deepEqual(readList('{'), []);
  assert.deepEqual(readList('[false,"game",{}]'), ['game']);
});

test('Hoenn places interiors in their town and keeps unknown dungeons off the regional map', () => {
  assert.equal(areaIndex({ group: 12, number: 1 }), areaIndex({ group: 0, number: 4 }));
  assert.equal(areaIndex({ group: 1, number: 2 }), 9);
  assert.equal(areaIndex({ group: 0, number: 35 }), 35);
  assert.equal(areaIndex({ group: 24, number: 0 }), -1);
});

test('rotation locks follow the player while auto follows the browser', () => {
  for (const wide of [true, false]) {
    assert.equal(playerTurn('auto', wide), 'none');
    assert.equal(playerTurn(wide ? 'landscape' : 'portrait', wide), 'none');
  }
  assert.equal(playerTurn('landscape', false), 'right');
  assert.equal(playerTurn('portrait', true), 'left');
});

test('joystick tracks eight directions, ignores centre drift and clamps the thumb to the rim', () => {
  assert.equal(joystickInput(.1, -.1).keys, 0);
  assert.equal(joystickInput(0, 0).keys, 0);
  for (const [x, y, keys] of [[1, 0, 16], [-1, 0, 32], [0, -1, 64], [0, 1, 128],
    [1, 1, 144], [1, -1, 80], [-1, 1, 160], [-1, -1, 96], [.4, 1, 128]]) {
    const position = joystickInput(x, y, 'none');
    assert.equal(position.keys, keys);
    assert.deepEqual(joystickInput(-y, x, 'right'), position);
    assert.deepEqual(joystickInput(y, -x, 'left'), position);
    assert.ok(Math.hypot(position.x, position.y) <= 1.000001);
  }
  assert.deepEqual(joystickInput(3, 4), { x: 3 * .2, y: 4 * .2, keys: 144 });
});

test('Joystick transforms preserve cardinal and diagonal touches under either lock', () => {
  for (const [x, y] of [[.4, 0], [0, -.4], [-.3, .3], [.25, .25]]) {
    assert.deepEqual(padAxes(x, y, 'none'), [x, y]);
    assert.deepEqual(padAxes(-y, x, 'right'), [x, y]);
    assert.deepEqual(padAxes(y, -x, 'left'), [x, y]);
  }
});

test('fullscreen requests the whole page with browser controls hidden and exits via the document', async () => {
  const root = {
    requestFullscreen(options) {
      assert.equal(this, root);
      assert.deepEqual(options, { navigationUI: 'hide' });
      doc.fullscreenElement = this;
    }
  };
  const doc = { documentElement: root, exitFullscreen() { this.fullscreenElement = null; } };
  assert.equal(await toggleBrowserFullscreen(doc), true);
  assert.equal(doc.fullscreenElement, root);
  await toggleBrowserFullscreen(doc);
  assert.equal(doc.fullscreenElement, null);
});

test('fullscreen supports WebKit and reports missing or denied requests for Home Screen guidance', async () => {
  const root = {};
  const doc = { documentElement: root, webkitExitFullscreen() { this.webkitFullscreenElement = null; } };
  assert.equal(await toggleBrowserFullscreen(doc), false);
  root.webkitRequestFullscreen = () => { doc.webkitFullscreenElement = root; };
  await toggleBrowserFullscreen(doc);
  assert.equal(doc.webkitFullscreenElement, root);
  await toggleBrowserFullscreen(doc);
  assert.equal(doc.webkitFullscreenElement, null);
  root.requestFullscreen = async () => { throw new Error('blocked'); };
  await assert.rejects(toggleBrowserFullscreen(doc), /blocked/);
});
