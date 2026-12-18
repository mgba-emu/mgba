import assert from 'node:assert/strict';
import { setTimeout as delay } from 'node:timers/promises';
import test from 'node:test';
import { createMobilePlayback } from '../mobile/mobile-playback.js';

const png = Uint8Array.of(0, 1);
const keyframe = Uint8Array.of(2, 1);
const image = { naturalWidth: 240, naturalHeight: 160 };
const hevc = { type: 'video', codec: 'hevc', format: 'hvc1.1.6.L90.90', width: 480, height: 320 };
const h264 = { type: 'video', codec: 'h264', format: 'avc1.4d401e', width: 480, height: 320 };

function setup(t, { onSend = () => {}, ...options } = {}) {
  const messages = [];
  const pictures = [];
  const playback = createMobilePlayback({
    send(message) {
      messages.push(message);
      onSend(message);
    },
    paint: (...args) => pictures.push(args),
    update() {},
    ...options,
  });
  t.after(playback.stop);
  const accept = () => playback.control({ type: 'video-started', request: messages.at(-1).request });
  return { playback, messages, pictures, accept };
}

test('PNG startup timeout reports the blank screen and a later picture clears it', async t => {
  const { playback, pictures, accept } = setup(t, { timeout: 15, loadPng: async () => image });
  playback.select('png');
  accept();
  await delay(30);
  assert.equal(playback.describe().error, 'No PNG picture arrived.');
  playback.receive(png);
  await delay(0);
  assert.deepEqual(pictures, [[image, 240, 160]]);
  assert.equal(playback.describe().error, '');
});

test('a failed or stale PNG decode cannot mark the current picture as ready', async t => {
  let completeOldDecode;
  const oldDecode = new Promise(resolve => { completeOldDecode = resolve; });
  let calls = 0;
  const { playback, pictures, accept } = setup(t, {
    async loadPng() {
      calls++;
      if (calls === 1) return oldDecode;
      if (calls === 2) throw new Error('Invalid PNG');
      return image;
    },
  });
  playback.select('png');
  accept();
  playback.receive(png);
  playback.stop();
  playback.select('png');
  accept();
  playback.receive(png);
  completeOldDecode(image);
  await delay(0);
  assert.equal(pictures.length, 0);
  assert.equal(playback.describe().error, 'The PNG picture could not be displayed.');
  playback.receive(png);
  await delay(0);
  assert.equal(pictures.length, 1);
  assert.equal(playback.describe().error, '');
});

test('HEVC falls back to H.264 and then PNG until a picture paints', { timeout: 3000 }, async t => {
  let h264Selected;
  const h264Request = new Promise(resolve => { h264Selected = resolve; });
  const configs = [];
  class Decoder {
    static async isConfigSupported() { return { supported: true }; }
    constructor(callbacks) { this.callbacks = callbacks; }
    configure(config) {
      configs.push(config);
      this.state = 'configured';
      this.codec = config.codec;
    }
    decode() { if (this.codec === h264.format) this.callbacks.error(); }
    close() { this.state = 'closed'; }
  }
  const { playback, messages, pictures, accept } = setup(t, {
    VideoDecoder: Decoder,
    EncodedVideoChunk: class {},
    loadPng: async () => image,
    timeout: 15,
    onSend(message) {
      if (message.codec === 'h264') h264Selected();
    },
  });
  await playback.select('auto');
  accept();
  playback.control(hevc);
  playback.receive(keyframe);
  await h264Request;
  accept();
  playback.control(h264);
  playback.receive(keyframe);
  accept();
  playback.receive(png);
  await Promise.resolve();
  const selections = messages.filter(message => message.type === 'video');
  assert.deepEqual(selections.map(message => message.codec), ['hevc', 'h264', 'png']);
  assert.equal(selections.at(-1).ack, true);
  assert.deepEqual(messages.at(-1), { type: 'png-received', request: selections.at(-1).request });
  assert.deepEqual(configs.map(config => config.codec), [hevc.format, h264.format]);
  assert.deepEqual(pictures, [[image, 240, 160]]);
  assert.equal(playback.describe().label, 'PNG');
});

test('a new stream ignores queued binary frames until its own acknowledgement', async t => {
  const { playback, messages, pictures, accept } = setup(t, { loadPng: async () => image });
  playback.select('png');
  playback.select('png');
  playback.control({ type: 'video-started', request: messages[0].request });
  playback.receive(png);
  await delay(0);
  assert.equal(pictures.length, 0);
  accept();
  playback.receive(png);
  await delay(0);
  assert.equal(pictures.length, 1);
});

test('a backed-up decoder requests one new keyframe after its queue drains', t => {
  let decoder;
  const decoded = [];
  class Decoder {
    constructor() { decoder = this; }
    configure() { this.state = 'configured'; }
    decode(chunk) { decoded.push(chunk.type); }
    close() { this.state = 'closed'; }
  }
  const { playback, messages, accept } = setup(t, {
    VideoDecoder: Decoder,
    EncodedVideoChunk: class { constructor(init) { this.type = init.type; } },
  });
  playback.select('h264');
  accept();
  playback.control(h264);
  decoder.decodeQueueSize = 5;
  playback.receive(keyframe);
  playback.receive(keyframe);
  assert.equal(messages.length, 1);
  decoder.decodeQueueSize = 0;
  decoder.ondequeue();
  decoder.ondequeue();
  assert.deepEqual(messages.slice(1), [{ type: 'keyframe' }]);
  playback.receive(Uint8Array.of(1, 1));
  playback.receive(keyframe);
  assert.deepEqual(decoded, ['key']);
});

test('Auto skips unsupported HEVC and preserves the PC encoder diagnostic', async t => {
  class Decoder {
    static async isConfigSupported(config) {
      assert.match(config.codec, /^hvc1\./);
      return { supported: false };
    }
  }
  const { playback, messages, accept } = setup(t, {
    VideoDecoder: Decoder,
    EncodedVideoChunk: class {},
  });
  await playback.select('auto');
  assert.deepEqual(messages.map(message => message.codec), ['h264']);
  accept();
  playback.control({ type: 'video', codec: 'h264', failed: 'h264', reason: 'No encoder found.' });
  assert.equal(messages.at(-1).codec, 'png');
  assert.match(playback.describe().detail, /No encoder found/);
});
