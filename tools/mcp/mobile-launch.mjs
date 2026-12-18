import { execFile, spawn } from 'node:child_process';
import { once } from 'node:events';
import https from 'node:https';
import { access, mkdir, readFile, rename, writeFile } from 'node:fs/promises';
import { createInterface } from 'node:readline';
import { randomBytes } from 'node:crypto';
import os from 'node:os';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { promisify } from 'node:util';
import { isIPv4 } from 'node:net';

const [pidArgument, tailscale, connectionOption] = process.argv.slice(2);
const pid = Number(pidArgument);
const requestedPort = process.env.WILLOW_MOBILE_PORT === undefined ? undefined : Number(process.env.WILLOW_MOBILE_PORT);
const requestedAccess = process.env.WILLOW_MOBILE_ACCESS;
// Same data folder as the bridge descriptors. WILLOW_MOBILE_DATA only redirects it for tests.
const stateDirectory = process.env.WILLOW_MOBILE_DATA ||
  path.join(process.env.LOCALAPPDATA || path.join(os.homedir(), '.local', 'share'), 'mgba-willow', 'mobile');
const exec = promisify(execFile);
const isTailscaleIPv4 = ip => isIPv4(ip) && ip.startsWith('100.') && (+ip.split('.')[1] & 0xc0) === 64;
let port;
let serve;
let mobile;
let monitor;
let stopping = false;
const setup = new AbortController();

function report(type, fields) {
  process.stdout.write(JSON.stringify({ type, ...fields }) + '\n');
}

function stop() {
  stopping = true;
  process.stdin.destroy();
  setup.abort();
  clearInterval(monitor);
  mobile?.close();
  serve?.kill();
}

function emulatorRunning() {
  try { process.kill(pid, 0); return true; }
  catch { return false; }
}

async function listen(server) {
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  return server.address().port;
}

async function tailscaleCommand(...args) {
  const { stdout } = await exec(tailscale, args, { windowsHide: true, timeout: 4000, signal: setup.signal });
  return stdout.trim();
}

async function installDependencies() {
  const directory = fileURLToPath(new URL('.', import.meta.url));
  const modules = ['qrcode', 'ws', '@modelcontextprotocol/sdk', 'zod']
    .map(name => path.join(directory, 'node_modules', name, 'package.json'));
  try {
    await Promise.all(modules.map(file => access(file)));
  } catch {
    report('progress', { message: 'Installing Willow Mobile dependencies…' });
    const npm = path.join(path.dirname(process.execPath), 'node_modules', 'npm', 'bin', 'npm-cli.js');
    try {
      await exec(process.execPath, [npm, 'ci', '--ignore-scripts', '--no-audit', '--no-fund'], {
        cwd: directory, signal: setup.signal, windowsHide: true, timeout: 120000,
      });
    } catch {
      throw new Error('Could not install mobile dependencies. Check your internet connection and Node.js installation, then retry.');
    }
  }
}

async function tailnetStatus() {
  let result;
  try {
    result = await tailscaleCommand('status', '--json');
  } catch (error) {
    if (error.code === 'ENOENT') {
      throw new Error('Willow could not find the Tailscale executable. Install Tailscale or repair its installation, then try pairing again.');
    }
    result = error.stdout;
  }
  try {
    return JSON.parse(result);
  } catch {
    throw new Error('Start Tailscale on this PC, then try pairing again.');
  }
}

async function serveStatus() {
  return JSON.parse((await tailscaleCommand('serve', 'status', '--json')) || '{}') ?? {};
}

function portInUse(config, candidate) {
  // Serve HTTPS lives under Web (`host` or `host:port`); TCP Serve uses TCP.
  const webOccupied = key => candidate === 443 ? !key.includes(':') || key.endsWith(':443') : key.endsWith(`:${candidate}`);
  const occupied = record => record.TCP?.[candidate] || Object.keys(record.Web ?? {}).some(webOccupied);
  return [config, ...Object.values(config.Foreground ?? {})].some(occupied);
}

// Willow Mobile never leaves the tailnet. tailnet: Serve HTTPS on this PC's ts.net name (the phone
// needs Tailscale DNS); http: plain HTTP on this PC's Tailscale IP, used only when certificates are
// unavailable. Funnel and LAN addresses are never offered.
async function chooseRoute(status) {
  const host = status.Self?.DNSName?.replace(/\.$/, '');
  const ip = status.Self?.TailscaleIPs?.find(isTailscaleIPv4);
  if (!ip) throw new Error('Tailscale did not provide an IPv4 address.');
  const certificate = Boolean(host && status.CertDomains?.includes(host));
  const access = requestedAccess ?? (certificate ? 'tailnet' : 'http');
  if (access === 'funnel') {
    throw new Error('Willow Mobile is limited to your Tailscale tailnet. Funnel is not supported; use tailnet or http.');
  }
  if (!['tailnet', 'http'].includes(access)) {
    throw new Error('WILLOW_MOBILE_ACCESS must be tailnet or http.');
  }
  if (access === 'tailnet' && !certificate) {
    throw new Error('Turn on HTTPS certificates in the Tailscale admin console (DNS page), then retry.');
  }
  const config = await serveStatus();
  port = requestedPort ?? 9444;
  if (!Number.isInteger(port) || port < 1024 || port > 65535) {
    throw new Error('WILLOW_MOBILE_PORT must be a port between 1024 and 65535.');
  }
  if (portInUse(config, port)) {
    throw new Error(`Tailscale port ${port} is already in use. Set WILLOW_MOBILE_PORT to a free port.`);
  }
  if (access === 'tailnet' && config.AllowFunnel?.[`${host}:${port}`] === true) {
    throw new Error(`Tailscale Funnel is public on port ${port}. Run "tailscale funnel ${port} off", then retry.`);
  }
  const suffix = port === 443 ? '' : `:${port}`;
  return access === 'http' ?
    { access, origin: `http://${ip}${suffix}`, ip } :
    { access, origin: `https://${host}${suffix}`, ip, host };
}

// The token is permanent: it lives in pairing.json, so a restarted PC and an already-paired phone
// keep working. Delete that file to revoke every paired phone; the next launch makes a new token.
async function pairingToken(rotate = false) {
  const file = path.join(stateDirectory, 'pairing.json');
  if (!rotate) {
    try {
      const { token, requireToken } = JSON.parse(await readFile(file, 'utf8'));
      if (typeof token === 'string' && /^[\w-]{32}$/.test(token)) return { token, requireToken: requireToken === true };
    } catch (error) {
      if (error.code !== 'ENOENT') throw error;
    }
  }
  const token = randomBytes(24).toString('base64url');
  await mkdir(stateDirectory, { recursive: true, mode: 0o700 });
  const temporary = `${file}.${process.pid}.tmp`;
  await writeFile(temporary, JSON.stringify({ token, requireToken: rotate }) + '\n', { mode: 0o600 });
  await rename(temporary, file);
  return { token, requireToken: rotate };
}

async function startForward(localPort, { access, host }) {
  const address = `127.0.0.1:${localPort}`;
  const key = `${host}:${port}`;
  const forwarded = record => access === 'http' ?
    record.TCP?.[port]?.TCPForward === address :
    record.Web?.[key]?.Handlers?.['/']?.Proxy === `http://${address}` && record.AllowFunnel?.[key] !== true;
  // Foreground Serve removes this one forward when the CLI exits.
  const args = access === 'http' ? ['serve', `--tcp=${port}`, `tcp://${address}`] :
    ['serve', `--https=${port}`, `http://${address}`];
  serve = spawn(tailscale, args, { windowsHide: true });
  serve.stdout.resume();
  let problem = '';
  serve.stderr.setEncoding('utf8').on('data', chunk => { problem = (problem + chunk).slice(-2000); });
  serve.on('error', error => { problem = error.message; });
  for (let attempt = 0; attempt < 20 && !stopping; attempt++) {
    if (problem || serve.exitCode !== null || serve.signalCode !== null) break;
    if (Object.values((await serveStatus()).Foreground ?? {}).some(forwarded)) {
      serve.once('exit', () => {
        if (stopping) return;
        report('error', { message: 'Tailscale stopped forwarding Willow Mobile.' });
        process.exitCode = 1;
        stop();
      });
      return;
    }
    await delay(250);
  }
  throw new Error(problem.trim() || `Tailscale could not open port ${port}.`);
}

function probe(origin, address) {
  const { hostname, host } = new URL(origin);
  return new Promise(resolve => {
    // Connect by address: this PC may not resolve its own ts.net name.
    const request = https.get({ host: address, port, path: '/', servername: hostname, headers: { Host: host },
      signal: setup.signal, timeout: 30000 }, reply => {
      reply.resume();
      resolve(reply.statusCode === 200);
    });
    request.once('timeout', () => request.destroy());
    request.once('error', () => resolve(false));
  });
}

// The first HTTPS request makes Tailscale fetch the certificate; do it before the phone scans.
async function warmCertificate(route) {
  if (stopping) return;
  report('progress', { message: 'Preparing the Tailscale HTTPS certificate…' });
  for (let attempt = 0; attempt < 5 && !stopping; attempt++) {
    if (await probe(route.origin, route.ip)) return;
    await delay(2000);
  }
  if (!stopping) throw new Error('Tailscale could not serve HTTPS. Check that HTTPS certificates are enabled for your tailnet.');
}

process.once('SIGINT', stop);
process.once('SIGTERM', stop);
process.once('SIGHUP', stop);
process.stdin.on('end', stop);
process.stdin.resume();
try {
  if (!Number.isSafeInteger(pid) || pid < 1 || !tailscale || !emulatorRunning()) {
    throw new Error('Reopen mGBA Willow using the launcher for your system, then choose Pair iPhone.');
  }
  if (Number(process.versions.node.split('.')[0]) < 20) {
    throw new Error('Install Node.js 20 or newer, then reopen Willow.');
  }
  report('progress', { message: 'Checking Tailscale…' });
  let status = await tailnetStatus();
  if (status.BackendState === 'Stopped' && connectionOption === '--connect-tailscale') {
    report('progress', { message: 'Connecting Tailscale on this PC…' });
    try {
      // Bare "up" reconnects with the client's existing preferences.
      await exec(tailscale, ['up'], { windowsHide: true, timeout: 12000, signal: setup.signal });
    } catch {
      // Inspect the resulting state even if the command timed out or requires sign-in.
    }
    if (stopping) throw new Error('Pairing stopped.');
    status = await tailnetStatus();
  }
  if (status.BackendState !== 'Running') {
    throw new Error('Connect Tailscale on this PC, then try pairing again.');
  }
  const route = await chooseRoute(status);
  await installDependencies();
  if (!stopping) {
    const [{ default: QRCode }, { createMobileServer }] = await Promise.all([
      import('qrcode'), import('./mobile-server.mjs'),
    ]);
    const { origin } = route;
    const { token, requireToken } = await pairingToken();
    const link = `${origin}/#pair=${token}`;
    const qr = await QRCode.toBuffer(link, { scale: 6, margin: 4, errorCorrectionLevel: 'M' });
    mobile = await createMobileServer({ origin, token, pid, requireToken,
      onDevice: message => report('device', { message }) });
    await startForward(await listen(mobile.server), route);
    // Tests set WILLOW_MOBILE_SKIP_CERT_WARM: the fake Tailscale CLI cannot terminate HTTPS.
    if (route.access !== 'http' && !stopping && process.env.WILLOW_MOBILE_SKIP_CERT_WARM !== '1') {
      await warmCertificate(route);
    }
    if (!stopping) {
      report('ready', { origin, link, access: route.access, requireToken, qr: qr.toString('base64') });
      let rotating = false;
      createInterface({ input: process.stdin }).on('line', async command => {
        if (command !== 'revoke' || rotating || stopping) return;
        rotating = true;
        try {
          const next = await pairingToken(true);
          mobile.revoke(next.token);
          const link = `${origin}/#pair=${next.token}`;
          const image = await QRCode.toBuffer(link, { scale: 6, margin: 4, errorCorrectionLevel: 'M' });
          report('ready', { origin, link, requireToken: true, qr: image.toString('base64') });
        } catch (error) {
          report('error', { message: 'Pairing reset failed. ' + error.message });
          stop();
        } finally { rotating = false; }
      });
      monitor = setInterval(() => { if (!emulatorRunning()) stop(); }, 2000);
    }
  }
} catch (error) {
  if (!stopping) {
    report('error', { message: error.message });
    process.exitCode = 1;
  }
  stop();
} finally {
  if (stopping) stop();
}
