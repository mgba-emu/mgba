import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { copyFile, mkdir, mkdtemp, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import test from 'node:test';
import { Bridge, descriptors } from '../bridge.mjs';

const executable = process.env.WILLOW_TEST_QT;
const fixture = new URL('../../../cinema/gba/obj/2d-wrap/test.gba', import.meta.url);
const pngSignature = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);

// Example: WILLOW_TEST_QT="$PWD/build-auto-linux/qt/mgba-qt" xvfb-run -a node --test tools/mcp/test/mobile-capture.test.mjs
for (const [name, renderer, scale, width, height, background] of [
  ['serve-only library launch', 'opengl', undefined, 240, 160, true],
  ['software', 'software', undefined, 240, 160],
  ['software with a stored 2× scale', 'software', 2, 240, 160],
  ['default OpenGL scale', 'opengl', undefined, 240, 160],
  ['legacy zero OpenGL scale', 'opengl', 0, 240, 160],
  ['2× OpenGL scale', 'opengl', 2, 480, 320],
]) {
  test(`the desktop bridge delivers PNG and H.264 with ${name}`, {
    skip: (process.platform !== 'linux' || !executable) && 'Set WILLOW_TEST_QT to a Linux Qt build',
    timeout: 15000,
  }, async t => {
    const root = await mkdtemp(path.join(os.tmpdir(), 'willow-capture-'));
    t.after(() => rm(root, { recursive: true, force: true }));
    const rom = path.join(root, 'fixture.gba');
    const config = path.join(root, 'config');
    await mkdir(path.join(config, 'mgba'), { recursive: true });
    await writeFile(path.join(config, 'mgba', 'qt.ini'), `[General]\nromLibraryFolder=${root}\n`);
    await copyFile(fixture, rom);
    const overrides = {
      hwaccelVideo: renderer === 'opengl' ? 1 : 0,
      pauseOnFocusLost: 0,
      pauseOnMinimize: 0,
      savegamePath: root,
      savestatePath: root,
      screenshotPath: root,
      cheatsPath: root,
    };
    if (scale !== undefined) overrides.videoScale = scale;
    const args = Object.entries(overrides).flatMap(([key, value]) => ['-C', `${key}=${value}`]);
    const app = spawn(path.resolve(executable), background ? args : [...args, rom], {
      env: {
        ...process.env,
        WILLOW_SERVE_ONLY: background ? '1' : undefined,
        LOCALAPPDATA: root,
        XDG_CONFIG_HOME: config,
        XDG_DATA_HOME: root,
        WILLOW_MOBILE_SCRIPT: '',
        WILLOW_MOBILE_ENCODER: 'libx264',
        SDL_AUDIODRIVER: 'dummy',
      },
      stdio: ['ignore', 'ignore', 'pipe'],
    });
    let stderr = '';
    app.stderr.setEncoding('utf8');
    app.stderr.on('data', chunk => { stderr = (stderr + chunk).slice(-4000); });
    app.on('error', error => { stderr = error.message; });
    const exited = new Promise(resolve => app.once('close', resolve));
    let bridge;
    let pipe;
    // Stop the disposable emulator before removing its project data.
    try {
      const directory = path.join(root, 'mgba-willow', 'ai', 'sessions');
      let session;
      let launched = false;
      for (let attempt = 0; attempt < 100 && app.pid && app.exitCode === null; attempt++) {
        if (!bridge) {
          const [descriptor] = await descriptors(directory);
          if (descriptor) {
            bridge = await Bridge.open(descriptor);
            pipe = path.join(os.tmpdir(), descriptor.pipe);
            bridge.timeout = 2000;
          }
        }
        if (background && bridge && !launched) {
          const library = await bridge.request('mobile_library');
          const game = library.games.find(item => item.title === 'fixture');
          if (game) {
            await bridge.request('mobile_launch', { id: game.id });
            launched = true;
          }
        }
        session = await bridge?.request('session');
        if (session?.started && session.frame >= 12) break;
        await delay(50);
      }
      assert.ok(session?.started && session.frame >= 12, stderr || 'Disposable game did not start');
      assert.equal(session.renderer, renderer);
      const library = await bridge.request('mobile_library');
      assert.ok(library.current_id);
      assert.equal(library.games.find(game => game.title === 'fixture')?.id, library.current_id);
      await bridge.request('mobile_connect', { game_id: session.game_id });
      // Exercise the transition back to normal speed with the audio thread running.
      if (name === 'software') {
        for (const multiplier of [4, 1, 0]) {
          const result = await bridge.request('mobile_speed', { multiplier });
          assert.equal(result.speed, multiplier);
          const before = await bridge.request('session');
          let current = before;
          for (let i = 0; i < 20 && current.frame === before.frame; ++i) {
            await delay(25);
            current = await bridge.request('session');
          }
          assert.ok(current.frame > before.frame, `Emulation stalled at speed ${multiplier}`);
        }
      }
      const saved = await bridge.request('mobile_timeline', { operation: 'manual' });
      assert.match(saved.entries[0].name, /^\d{13}-manual$/);
      const restored = await bridge.request('mobile_timeline', { operation: 'restore', name: saved.entries[0].name });
      assert.match(restored.entries[0].name, /-backup$/);
      assert.equal((await bridge.request('mobile_companion')).supported, false);
      await bridge.request('mobile_audio', { enabled: true });
      await delay(80);
      const result = await bridge.request('mobile_frame');
      assert.ok(result.pcm, "No audio samples received");
      if (result.pcm) {
        assert.ok(result.rate > 0);
        assert.equal(Buffer.from(result.pcm, 'base64').length % 4, 0);
      }
      assert.ok(result.png, result.frame_error || 'Missing PNG');
      const png = Buffer.from(result.png, 'base64');
      assert.deepEqual(png.subarray(0, 8), pngSignature);
      assert.equal(png.readUInt32BE(16), width);
      assert.equal(png.readUInt32BE(20), height);

      const video = await bridge.request('mobile_frame', { codec: 'h264', keyframe: true, wait: true });
      assert.ok(video.video, video.frame_error || video.video_error || 'Missing H.264 result');
      assert.match(video.video.codec, /^avc1\./);
      assert.equal(video.video.width, 480);
      assert.equal(video.video.height, 320);
      assert.ok(video.video.packets.some(packet => packet.key && Buffer.from(packet.data, 'base64').length > 4));
    } finally {
      bridge?.close();
      app.kill('SIGKILL');
      await exited;
      if (pipe) await rm(pipe, { force: true });
    }
  });
}
