// Opt-in launcher updates for clean, tracking checkouts. Never stash or reset user changes.
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

export function updateCheckout(cwd) {
  const git = (...args) => execFileSync('git', args, { cwd, encoding: 'utf8', timeout: 20000,
    env: { ...process.env, GIT_TERMINAL_PROMPT: '0' }, stdio: ['ignore', 'pipe', 'pipe'] }).trim();
  if (git('status', '--porcelain')) return 'Skipped update because the checkout has local changes.';
  const branch = git('symbolic-ref', '--short', 'HEAD');
  if (git('config', '--get', 'branch.' + branch + '.remote') !== 'origin' ||
      git('config', '--get', 'branch.' + branch + '.merge') !== 'refs/heads/' + branch) {
    return 'Skipped update because this branch does not track its matching origin branch.';
  }
  git('fetch', '--no-tags', 'origin', 'refs/heads/' + branch);
  const revision = git('rev-parse', 'FETCH_HEAD');
  if (git('status', '--porcelain') || git('symbolic-ref', '--short', 'HEAD') !== branch) return 'Checkout changed during update.';
  return git('merge', '--ff-only', '--no-autostash', '--no-overwrite-ignore', revision);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  try { console.log(updateCheckout(fileURLToPath(new URL('..', import.meta.url)))); }
  catch { console.warn('Update unavailable. Continuing with the local checkout.'); }
}
