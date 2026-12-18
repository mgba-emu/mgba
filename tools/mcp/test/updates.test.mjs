import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, rmSync, readFileSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { updateCheckout } from '../../update-willow.mjs';

test('launcher only fast-forwards a clean matching tracking branch', t => {
  const root = mkdtempSync(path.join(os.tmpdir(), 'willow-update-'));
  t.after(() => rmSync(root, { recursive: true, force: true }));
  const git = (cwd, ...args) => execFileSync('git', ['-c', 'user.name=Test', '-c', 'user.email=test@example.invalid',
    '-c', 'commit.gpgsign=false', ...args], { cwd, stdio: 'pipe' });
  const local = path.join(root, 'local');
  const file = path.join(local, 'version');
  const commit = (cwd, value) => {
    writeFileSync(path.join(cwd, 'version'), value);
    git(cwd, 'add', 'version');
    git(cwd, 'commit', '-m', value);
  };
  git(root, 'init', '-b', 'main');
  commit(root, 'base');
  git(root, 'clone', '.', local);
  commit(root, 'next');
  writeFileSync(file, 'edited');
  assert.match(updateCheckout(local), /local changes/);
  assert.equal(readFileSync(file, 'utf8'), 'edited');
  writeFileSync(file, 'base');
  updateCheckout(local);
  assert.equal(readFileSync(file, 'utf8'), 'next');
  commit(root, 'upstream');
  commit(local, 'mine');
  assert.throws(() => updateCheckout(local));
  assert.equal(readFileSync(file, 'utf8'), 'mine');
});
