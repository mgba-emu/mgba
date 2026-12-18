import assert from 'node:assert/strict';
import { EventEmitter, once } from 'node:events';
import test from 'node:test';
import { createMobileFrameRelay } from '../mobile-frame-relay.mjs';

test('the relay waits for a keyframe and discards replies from a replaced stream', { timeout: 3000 }, async t => {
  const pending = new EventEmitter();
  const sent = [];
  const bridge = {
    request(method, args) {
      assert.equal(method, 'mobile_frame');
      return new Promise(resolve => pending.emit('request', { args, resolve }));
    },
  };
  const relay = createMobileFrameRelay({
    canSend: () => true,
    send: message => sent.push(message),
    binary: (type, bytes) => sent.push([type, bytes]),
    updateGame() {},
    lost: error => sent.push(error),
  });
  t.after(relay.detach);
  const request = async () => (await once(pending, 'request'))[0];
  const metadata = { encoder: 'libx264', codec: 'avc1.64001e', width: 480, height: 320 };
  const keyframe = { frame: 2, video: { ...metadata, packets: [{ key: true, data: 'a2V5' }] } };

  relay.selectCodec('h264');
  relay.attach(bridge);
  const buffering = await request();
  buffering.resolve({ frame: 1, video: { ...metadata, packets: [] } });
  const stale = await request();
  assert.deepEqual(sent, []);
  assert.equal(stale.args.after, 1);
  assert.equal(stale.args.keyframe, true);

  relay.requestKeyframe();
  stale.resolve(keyframe);
  const fresh = await request();
  assert.deepEqual(sent, []);
  assert.equal(fresh.args.after, undefined);
  assert.equal(fresh.args.keyframe, true);
  fresh.resolve(keyframe);
  const inFlight = await request();
  assert.deepEqual(sent, [
    { type: 'video', codec: 'h264', encoder: 'libx264', hardware: undefined,
      format: metadata.codec, width: 480, height: 320 },
    [2, 'a2V5'],
  ]);

  relay.selectCodec('png');
  inFlight.resolve({ frame: 3, video_error: 'stale encoder error' });
  const failed = await request();
  assert.equal(sent.length, 2);
  const frameError = 'The PC could not capture the game screen.';
  failed.resolve({ frame: 3, frame_error: frameError });
  const retry = await request();
  assert.equal(retry.args.after, undefined);
  retry.resolve({ frame: 3, png: 'cG5n' });
  await request();
  assert.deepEqual(sent.slice(2), [{ type: 'video-error', codec: 'png', reason: frameError }, [0, 'cG5n']]);
});

test('backpressure drops pending packets and resumes with a fresh keyframe', { timeout: 3000 }, async t => {
  const pending = new EventEmitter();
  const sent = [];
  let writable = true;
  const relay = createMobileFrameRelay({
    canSend: () => writable,
    send() {},
    binary(type) {
      sent.push(type);
      writable = false;
    },
    updateGame() {},
    lost(error) { assert.fail(error); },
  });
  t.after(relay.detach);
  relay.selectCodec('h264');
  relay.attach({
    request(method, args) {
      return new Promise(resolve => pending.emit('request', { args, resolve }));
    },
  });
  const request = async () => (await once(pending, 'request'))[0];
  const result = {
    frame: 1,
    video: { codec: 'avc1.64001e', packets: [{ key: true, data: 'a2V5' }, { key: false, data: 'ZGVsdGE=' }] },
  };
  const outstanding = await request();
  writable = false;
  outstanding.resolve(result);
  await Promise.resolve();
  assert.deepEqual(sent, []);
  writable = true;
  const first = await request();
  first.resolve(result);
  await Promise.resolve();
  assert.deepEqual(sent, [2]);
  writable = true;
  const resumed = await request();
  assert.equal(resumed.args.after, undefined);
  assert.equal(resumed.args.keyframe, true);
});

test('PNG pacing caps outstanding frames and rejects old acknowledgements', async t => {
  let sent = 0;
  const relay = createMobileFrameRelay({
    canSend: () => true, send() {}, updateGame() {}, lost: assert.fail,
    binary() { sent++; },
  });
  t.after(relay.detach);
  relay.attach({ request: async () => ({ frame: sent + 1, png: 'cG5n' }) });
  relay.selectCodec('png', true, 7);
  const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
  for (let i = 0; i < 50 && sent < 3; i++) await wait(10);
  assert.equal(sent, 3);
  relay.received(6);
  await wait(60);
  assert.equal(sent, 3);
  relay.received(7);
  for (let i = 0; i < 50 && sent < 4; i++) await wait(10);
  assert.equal(sent, 4);
});
