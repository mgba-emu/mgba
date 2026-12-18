import { dashboard, gamepadMask, joystickInput, readList } from './console.js';
import { createMobilePlayback } from './mobile-playback.js';

const byId = id => document.getElementById(id);
const pickerStatus = byId('picker-status');
const library = byId('library');
const search = byId('search');
const featured = byId('featured');
const featuredCover = byId('featured-cover');
const featuredPlay = byId('featured-play');
const resume = byId('continue');
const refresh = byId('refresh');
const status = byId('status');
const hint = byId('hint');
const screen = byId('frame');
const painter = screen.getContext('2d', { alpha: false, desynchronized: true });
const back = byId('back');
const pauseGame = byId('pause-game');
const autoPlay = byId('autoplay');
const autoPlayModel = byId('autoplay-model');
const settingsPage = byId('settings-page');
const layoutMode = byId('layout-mode');
const speedSelect = byId('speed');
const librarySpeed = byId('library-speed');
const playerSpeed = byId('player-speed');
for (const option of speedSelect.options) {
  librarySpeed.add(option.cloneNode(true));
  playerSpeed.add(option.cloneNode(true));
}
const videoMode = byId('video-mode');
const screenFilter = byId('screen-filter');
const controlSize = byId('control-size');
const keepAwake = byId('keep-awake');
const gamepad = document.querySelector('.gamepad');
const deckShelf = byId('deck-shelf');
const deckGames = byId('deck-games');
const deckShelfStatus = byId('deck-shelf-status');
const directions = gamepad.querySelector('.directions');
const buttons = [...gamepad.querySelectorAll('button')];
const pointers = new Map();
const keyboard = new Map();
const keyMap = new Map([
  ['ArrowUp', 64], ['ArrowDown', 128], ['ArrowLeft', 32], ['ArrowRight', 16],
  ['KeyX', 1], ['KeyZ', 2], ['Enter', 8], ['NumpadEnter', 8], ['ShiftLeft', 4], ['ShiftRight', 4],
  ['KeyA', 512], ['KeyS', 256],
]);

// The pairing persists on the phone until it is forgotten or the PC's pairing is reset.
function storedToken() {
  try { return localStorage.getItem('willow-pair'); } catch { return null; }
}
function storeToken(value) {
  try {
    if (value) localStorage.setItem('willow-pair', value);
    else localStorage.removeItem('willow-pair');
  } catch {}
}

const fragment = new URLSearchParams(location.hash.slice(1));
let token = fragment.get('pair') || storedToken();
if (fragment.has('pair')) {
  history.replaceState(null, '', '/');
  if (token) storeToken(token);
}

let socket;
let paired = false;
let attached = false;
let attaching = false;
let paused = false;
let autoPlayState;
let autoPlayPending;
// True after the PC sends autoplay_models for this attached game.
let autoPlayModelsLive = false;
let gameSpeed;
let gba = false;
const playback = createMobilePlayback({ send, paint, update: renderPlayerStatus });
let retry = 500;
let reconnectTimer;
let busySince = 0;
let lastKeys = 0;
// Library state from the PC; `wanted` is the game the phone is opening.
let sessionId;
let games = [];
let running = null;
let currentId = '';
let libraryKey = '';
let wanted = null;
let artBusy = false;
const art = new Map();
const artRequested = new Set();

let wakeLock;
let wakeRequest;
let settingsScroll = 0;
let settingsOpener = null;
let selectedGameId;
let initialLibrary = true;
let pauseTimeout;
let physical = 0;
let shelf = 'all';
const favourites = new Set(readList(readStored('willow-stars')));
let recent = readList(readStored('willow-recent'));
const hub = dashboard({ send, readStored, store, release, title: () => byId('game-title').textContent,
  attached: () => attached, start: () => autoPlay.click() });
for (const id of ['home', 'all', 'stars']) byId(id).onclick = () => {
  shelf = id;
  for (const key of ['home', 'all', 'stars']) byId(key).setAttribute('aria-pressed', String(key === id));
  filterLibrary();
};

// Phone-only preferences; storage can be unavailable in private browsing.
function readStored(key) {
  try { return localStorage.getItem(key); } catch { return null; }
}
function store(key, value) {
  try { localStorage.setItem(key, value); } catch {}
}
function loadSetting(control, key) {
  const saved = readStored(key);
  if (control.type === 'checkbox') control.checked = saved === 'on';
  else if ([...control.options].some(option => option.value === saved)) control.value = saved;
}
function saveSetting(control, key) {
  store(key, control.type === 'checkbox' ? (control.checked ? 'on' : 'off') : control.value);
}
function applyLook() {
  document.body.dataset.screen = screenFilter.value;
  document.body.dataset.controls = controlSize.value;
}
const layoutNotes = {
  library: 'Cover grid with a featured game when nothing is playing.',
  deck: 'Compact list. While playing, other games sit on a shelf under the controls.',
  shelf: 'List with a detail pane. Tap a game to inspect it, then Play.',
};
function applyLayout() {
  document.body.dataset.layout = layoutMode.value;
  if (layoutMode.value !== 'deck') deckShelf.open = false;
  const note = byId('layout-note');
  if (note) note.textContent = layoutNotes[layoutMode.value] || '';
}
loadSetting(librarySpeed, 'willow-speed');
setSpeed(undefined);
loadSetting(layoutMode, 'willow-layout');
loadSetting(videoMode, 'willow-video-mode');
loadSetting(screenFilter, 'willow-screen-filter');
loadSetting(controlSize, 'willow-control-size');
loadSetting(keepAwake, 'willow-keep-awake');
applyLook();
applyLayout();
// Auto Play models come from the PC when a game opens; remember them so Settings can show the choice any time.
let knownModels = [];
try { knownModels = JSON.parse(readStored('willow-autoplay-models')) || []; } catch {}
if (!Array.isArray(knownModels)) knownModels = [];
let pcDefaultModel = readStored('willow-autoplay-default') || '';
let chosenModel = readStored('willow-autoplay-model') || '';
if (!('wakeLock' in navigator)) {
  keepAwake.checked = false;
  keepAwake.disabled = true;
  byId('keep-awake-note').textContent = 'This browser cannot keep the screen awake.';
}

function send(message) {
  if (socket?.readyState === WebSocket.OPEN) socket.send(JSON.stringify(message));
}

function showPage(page) {
  document.body.dataset.page = page;
  if (page === 'picker') {
    release();
    requestLibrary();
    byId('picker-title').focus({ preventScroll: true });
  }
}

function setPickerStatus(text, canRefresh = false) {
  pickerStatus.textContent = text;
  refresh.hidden = !canRefresh;
}

// ---- Game picker -------------------------------------------------------

function requestLibrary() {
  if (paired && document.body.dataset.page === 'picker') send({ type: 'library' });
}

function initials(title) {
  return title.replace(/\(.*?\)|\[.*?\]/g, '').split(/[\s\-_:]+/).filter(Boolean).slice(0, 2)
    .map(word => word[0].toUpperCase()).join('') || '?';
}

function fillCover(cover, game) {
  const url = art.get(game.id);
  if (!url) {
    cover.textContent = initials(game.title);
    return;
  }
  const image = new Image();
  image.alt = '';
  image.decoding = 'async';
  image.src = url;
  cover.replaceChildren(image);
}

function gameCard(game) {
  const item = document.createElement('li');
  const button = document.createElement('button');
  button.type = 'button';
  button.className = 'game';
  button.dataset.id = game.id;
  button.dataset.platform = game.platform;
  const cover = document.createElement('span');
  cover.className = 'cover';
  fillCover(cover, game);
  const name = document.createElement('span');
  name.className = 'name';
  name.textContent = game.title;
  const meta = document.createElement('span');
  meta.className = 'meta';
  meta.textContent = game.id === currentId && running ? `${game.platform} · Playing` : game.platform;
  button.append(cover, name, meta);
  if (game.id === currentId && running) button.classList.add('playing');
  button.onclick = () => {
    if (layoutMode.value === 'shelf') {
      selectedGameId = game.id;
      updateFeatured();
    } else {
      chooseGame(game);
    }
  };
  const star = document.createElement('button');
  star.className = 'star';
  star.setAttribute('aria-label', 'Favourite ' + game.title);
  function refreshStar() {
    star.textContent = favourites.has(game.id) ? '★' : '☆';
    star.setAttribute('aria-pressed', String(favourites.has(game.id)));
  }
  star.onclick = () => {
    if (favourites.has(game.id)) favourites.delete(game.id);
    else favourites.add(game.id);
    store('willow-stars', JSON.stringify([...favourites]));
    refreshStar();
    filterLibrary();
  };
  refreshStar();
  item.append(button, star);
  item.dataset.title = game.title.toLowerCase();
  item.dataset.platform = game.platform.toLowerCase();
  return item;
}

function updateFeatured() {
  const shelf = layoutMode.value === 'shelf';
  const visible = Array.from(library.children).filter(item => !item.hidden);
  if (shelf === 'home') visible.sort((a, b) => Number(a.style.order) - Number(b.style.order));
  const selected = visible.find(item => item.firstElementChild.dataset.id === selectedGameId) || visible[0];
  const game = games.find(item => item.id === selected?.firstElementChild.dataset.id);
  featured.hidden = !paired || !game || layoutMode.value === 'deck' || (!shelf && Boolean(running));
  for (const item of library.children) {
    const button = item.firstElementChild;
    if (shelf) button.setAttribute('aria-pressed', item === selected);
    else button.removeAttribute('aria-pressed');
  }
  if (featured.hidden) return;
  const canContinue = Boolean(running) && game.id === currentId;
  byId('featured-title').textContent = game.title;
  byId('featured-platform').textContent = game.platform;
  if (featuredCover.dataset.id !== game.id) {
    featuredCover.dataset.id = game.id;
    fillCover(featuredCover, game);
  }
  featuredPlay.textContent = canContinue ? 'Continue' : 'Play game';
  featuredPlay.onclick = canContinue ? resume.onclick : () => chooseGame(game);
}

function matchesLibrarySearch(item, query) {
  if (!query) return true;
  // Platform matches are exact tokens so "gb" does not also hit GBA/GBC.
  return query.split(/\s+/).filter(Boolean).every(word =>
    item.dataset.platform === word || item.dataset.title.includes(word));
}

function filterLibrary() {
  const query = search.value.trim().toLowerCase();
  let shown = 0;
  for (const item of library.children) {
    const id = item.firstElementChild.dataset.id;
    item.hidden = !matchesLibrarySearch(item, query) || (shelf === 'stars' && !favourites.has(id)) ||
      (shelf === 'home' && !recent.includes(id));
    item.style.order = shelf === 'home' ? String(recent.indexOf(id)) : '';
    if (!item.hidden) shown++;
  }
  if (games.length && !shown) setPickerStatus(query ? 'No games match.' :
    shelf === 'stars' ? 'Tap ☆ in Library to add a favourite.' : 'Games you play will appear here.');
  else if (games.length && running) {
    setPickerStatus('Continue playing or select another title to switch games.');
  } else if (games.length) setPickerStatus(shelf === 'home' ? 'Recently played' : 'Choose a game to play.');
  updateFeatured();
}

function clearArtwork() {
  for (const url of art.values()) URL.revokeObjectURL(url);
  art.clear();
  artRequested.clear();
  artBusy = false;
}

function renderLibrary(message) {
  sessionId = message.session_id;
  games = message.games;
  running = message.running;
  currentId = message.current_id;
  resume.hidden = !running;
  byId('continue-title').textContent = running?.title || '';
  search.hidden = !games.length;

  if (!message.folder) setPickerStatus('In Willow on the PC, choose your ROM folder. Games appear here.', true);
  else if (!games.length && message.scanning) setPickerStatus('Scanning your ROM folder on the PC…');
  else if (!games.length) setPickerStatus('No games found in your ROM folder on the PC.', true);

  // Rebuild only when the list changes, so polling keeps the scroll position.
  const key = JSON.stringify([games, currentId, Boolean(running)]);
  if (key !== libraryKey) {
    libraryKey = key;
    library.replaceChildren(...games.map(gameCard));
  }
  if (deckShelf.open && attached) renderDeckShelf();
  filterLibrary();
  if (document.body.dataset.page === 'picker') requestArtwork();
  if (initialLibrary) {
    initialLibrary = false;
    if (layoutMode.value === 'deck' && running && settingsPage.hidden && !document.hidden) resume.click();
  }
}

function renderDeckShelf() {
  const others = games.filter(game => game.id !== currentId);
  deckShelfStatus.textContent = others.length ? '' : 'No other games in the PC library.';
  deckGames.replaceChildren(...others.map(game => {
    const item = document.createElement('li');
    const button = document.createElement('button');
    button.type = 'button';
    button.textContent = game.title;
    button.onclick = () => {
      chooseGame(game);
    };
    item.append(button);
    return item;
  }));
}

deckShelf.ontoggle = () => {
  if (!deckShelf.open) return;
  deckShelfStatus.textContent = attached ? 'Loading games…' : 'Waiting for Willow…';
  deckGames.replaceChildren();
  if (attached) send({ type: 'library' });
};

function requestArtwork() {
  if (artBusy || !sessionId) return;
  const ids = games.filter(game => game.art && !artRequested.has(game.id)).slice(0, 12).map(game => game.id);
  if (!ids.length) return;
  for (const id of ids) artRequested.add(id);
  artBusy = true;
  send({ type: 'artwork', session: sessionId, ids });
}

function showArtwork(message) {
  artBusy = false;
  for (const [id, data] of Object.entries(message.art)) {
    const bytes = Uint8Array.from(atob(data), character => character.charCodeAt(0));
    const url = URL.createObjectURL(new Blob([bytes], { type: 'image/jpeg' }));
    const previous = art.get(id);
    if (previous) URL.revokeObjectURL(previous);
    art.set(id, url);
    const game = games.find(item => item.id === id);
    if (!game) continue;
    const cover = library.querySelector(`.game[data-id="${id}"] .cover`);
    if (cover) fillCover(cover, game);
    if (featuredCover.dataset.id === id) fillCover(featuredCover, game);
  }
  requestArtwork();
}

function chooseGame(game) {
  if (running && game.id === currentId) return resume.click();
  const replace = running?.game_id;
  if (replace && !confirm(`Save in-game first. Create a recovery checkpoint and close ${running.title} to open ${game.title}?`)) return;
  if (attached) send({ type: 'disconnect' });
  wanted = { id: game.id, title: game.title, replace, launch: true };
  openPlayer(running ? `Opening ${game.title}…` : `Starting ${game.title} on the PC…`);
  send({ type: 'launch', session: sessionId, id: game.id, replace });
}

function openPlayer(text) {
  clearGame();
  hint.textContent = text;
  status.textContent = text;
  byId('game-title').textContent = wanted?.title || running?.title || '';
  byId('game-title').hidden = !byId('game-title').textContent;
  showPage('play');
  if (!wanted?.replace) send({ type: 'sessions' });
}

resume.onclick = () => {
  wanted = { id: currentId, title: running?.title };
  openPlayer(`Opening ${running?.title || 'the game'}…`);
};
search.oninput = filterLibrary;
refresh.onclick = () => {
  if (socket?.readyState === WebSocket.OPEN && paired) {
    setPickerStatus('Checking…');
    requestLibrary();
    return;
  }
  // Force a fresh attempt even if a prior reconnect is mid-handshake.
  busySince = 0;
  clearTimeout(reconnectTimer);
  reconnectTimer = undefined;
  try { socket?.close(); } catch {}
  setPickerStatus('Connecting to Willow…');
  connect();
};

// ---- Player ------------------------------------------------------------

const stick = directions.querySelector('.stick');
let stickPointer;

function moveStick(event) {
  const box = directions.getBoundingClientRect();
  const { keys, x, y } = joystickInput(2 * (event.clientX - box.left) / box.width - 1,
    2 * (event.clientY - box.top) / box.height - 1, document.body.dataset.turn);
  // Knob diameter is half the base, leaving half a knob of travel on each side.
  stick.style.transform = `translate(${x * 50}%, ${y * 50}%)`;
  if (pointers.get(event.pointerId) === keys) return;
  pointers.set(event.pointerId, keys);
  updateKeys();
}

function resetStick() {
  if (stickPointer === undefined) return;
  pointers.delete(stickPointer);
  stickPointer = undefined;
  directions.removeAttribute('data-active');
  stick.style.transform = '';
}

function updateKeys(heartbeat = false) {
  let keys = physical;
  for (const bit of [...pointers.values(), ...keyboard.values()]) keys |= bit;
  if ((keys & 48) === 48) keys &= ~48;
  if ((keys & 192) === 192) keys &= ~192;
  if (attached && (keys !== lastKeys || (heartbeat && keys))) send({ type: 'keys', keys });
  if (keys === lastKeys) return;
  for (const button of buttons) button.toggleAttribute('data-held', (keys & Number(button.dataset.key)) !== 0);
  if (keys & ~lastKeys && byId('buzz').checked && pointers.size) navigator.vibrate?.(10);
  lastKeys = keys;
}

function release() {
  physical = 0;
  resetStick();
  pointers.clear();
  keyboard.clear();
  updateKeys();
}

function clearGame() {
  release();
  hub.reset();
  attached = false;
  clearTimeout(pauseTimeout);
  pauseGame.disabled = true;
  pauseGame.textContent = 'Pause';
  deckShelf.open = false;
  attaching = false;
  autoPlayState = undefined;
  autoPlayPending = undefined;
  autoPlayModelsLive = false;
  renderAutoPlay();
  setSpeed(undefined);
  updateWakeLock();
  gamepad.inert = true;
  byId('waiting').hidden = false;
  screen.hidden = true;
  playback.stop();
}

function paint(image, width, height) {
  if (screen.width !== width || screen.height !== height) {
    screen.width = width;
    screen.height = height;
  }
  hub.frame();
  painter.drawImage(image, 0, 0, width, height);
  if (screen.hidden) {
    screen.hidden = false;
    byId('waiting').hidden = true;
  }
}

function renderAutoPlay() {
  const running = Boolean(autoPlayState?.running);
  autoPlay.disabled = !attached || !autoPlayState || autoPlayPending || Boolean(autoPlayState.stopping)
    || (!running && !autoPlayModelsLive);
  autoPlay.toggleAttribute('data-running', running);
  autoPlay.setAttribute('aria-pressed', String(running));
  let label = running ? '■ Stop Auto Play' : '▶ Auto Play';
  if (autoPlayState?.stopping || autoPlayPending === 'stop') label = 'Stopping…';
  else if (autoPlayPending === 'start') label = 'Starting…';
  autoPlay.textContent = label;
  hub.activity(autoPlayState);
}

function renderModels() {
  const pcDefault = knownModels.find(model => model.id === pcDefaultModel)?.label;
  autoPlayModel.replaceChildren(new Option(pcDefault ? `PC default (${pcDefault})` : 'PC default', ''),
    ...knownModels.map(({ id, label }) => new Option(label, id)));
  autoPlayModel.value = knownModels.some(model => model.id === chosenModel) ? chosenModel : '';
  autoPlayModel.disabled = !knownModels.length;
  byId('autoplay-note').textContent = knownModels.length
    ? 'Tap ▶ Auto Play on the game screen to let the selected model play. A new model applies the next time Auto Play starts.'
    : 'Open a game to see the Auto Play models on the PC.';
}

function learnModels(models, defaultModel) {
  if (Array.isArray(models) && models.length) {
    knownModels = models.filter(model => typeof model?.id === 'string' && typeof model?.label === 'string');
    store('willow-autoplay-models', JSON.stringify(knownModels));
  }
  if (typeof defaultModel === 'string' && defaultModel) {
    pcDefaultModel = defaultModel;
    store('willow-autoplay-default', defaultModel);
  }
  renderModels();
}

function displaySpeed(value, pending = false) {
  playerSpeed.value = speedSelect.value = value;
  playerSpeed.disabled = pending || !attached || gameSpeed === undefined;
  speedSelect.disabled = pending || (attached && gameSpeed === undefined);
  const label = playerSpeed.selectedOptions[0]?.textContent;
  byId('speed-value').textContent = ({ '0': 'PC', '-1': 'Max' })[value] ?? label ?? '—';
}

function setSpeed(speed) {
  gameSpeed = speed;
  displaySpeed(speed ?? librarySpeed.value);
  byId('speed-note').hidden = attached;
}

function requestSpeed(value) {
  displaySpeed(value, true);
  send({ type: 'speed', multiplier: Number(value) });
}

function rememberSpeed(value) {
  librarySpeed.value = speedSelect.value = value;
  saveSetting(librarySpeed, 'willow-speed');
}

function renderPlayerStatus() {
  const { label, detail, error } = playback.describe();
  const connection = paused ? 'Paused on PC. Tap Resume to play.' : label;
  const message = autoPlayState?.message;
  const gameStatus = message ? (paused ? `${connection} ${message}` : message) : connection;
  showPlayerStatus(error || gameStatus, Boolean(error || message || paused));
  const waiting = error || 'Waiting for the picture…';
  if (attached && screen.hidden && hint.textContent !== waiting) hint.textContent = waiting;
  const streamText = detail ? `${label}. ${detail}` : label;
  const streamStatus = byId('stream-status');
  if (streamStatus.textContent !== streamText) streamStatus.textContent = streamText;
}

function showPlayerStatus(text, showInSettings = true) {
  if (status.textContent !== text) status.textContent = text;
  const details = byId('settings-status');
  const detail = showInSettings ? text : '';
  if (details.textContent !== detail) details.textContent = detail;
}

function showPause(value) {
  paused = value;
  if (paused) release();
  gamepad.inert = paused;
  clearTimeout(pauseTimeout);
  pauseGame.disabled = !attached;
  pauseGame.textContent = paused ? 'Resume' : 'Pause';
  renderPlayerStatus();
}

pauseGame.onclick = () => {
  if (!attached) return;
  pauseGame.disabled = true;
  pauseTimeout = setTimeout(() => {
    showPause(paused);
    showPlayerStatus('The PC did not confirm the pause change.');
  }, 3500);
  send({ type: 'pause', paused: !paused });
};

function returnToPicker(text) {
  const wasAttached = attached;
  clearGame();
  wanted = null;
  if (wasAttached) send({ type: 'disconnect' });
  showPage('picker');
  if (text) setPickerStatus(text);
}

back.onclick = () => returnToPicker();

// ---- Settings page -----------------------------------------------------

const settingsOpen = () => !settingsPage.hidden;

function renderConnection() {
  const text = paired ? `Connected to Willow at ${location.host}.` :
    !token ? 'Not paired. In Willow on the PC, choose Pair iPhone, then scan the QR code.' :
    'Connecting to Willow on the PC…';
  const connection = byId('connection-status');
  if (connection.textContent !== text) connection.textContent = text;
  byId('forget').disabled = !token;
}

function openSettings(event) {
  if (settingsOpen()) return;
  settingsOpener = event?.currentTarget instanceof HTMLElement ? event.currentTarget : null;
  release();
  settingsScroll = scrollY;
  renderConnection();
  settingsPage.hidden = false;
  document.body.toggleAttribute('data-settings', true);
  // A history entry lets the iOS back swipe close Settings.
  history.pushState({ willowSettings: true }, '');
  scrollTo(0, 0);
  byId('settings-title').focus({ preventScroll: true });
}

function closeSettings(fromHistory = false) {
  if (!settingsOpen()) return;
  if (!fromHistory && history.state?.willowSettings) {
    history.back();
    return;
  }
  settingsPage.hidden = true;
  document.body.toggleAttribute('data-settings', false);
  scrollTo(0, settingsScroll);
  const opener = settingsOpener;
  settingsOpener = null;
  if (opener?.isConnected) opener.focus({ preventScroll: true });
}

// Only while a game is attached and visible; the browser drops the lock when the tab hides.
async function updateWakeLock() {
  if (!keepAwake.checked || !attached || document.hidden) {
    wakeRequest = undefined;
    const lock = wakeLock;
    wakeLock = undefined;
    lock?.release().catch(() => {});
    return;
  }
  if (wakeLock || wakeRequest || !('wakeLock' in navigator)) return;
  const request = wakeRequest = navigator.wakeLock.request('screen').catch(() => null);
  const lock = await request;
  if (request !== wakeRequest) {
    lock?.release().catch(() => {});
    return;
  }
  wakeRequest = undefined;
  if (!lock) return;
  wakeLock = lock;
  lock.addEventListener('release', () => { if (wakeLock === lock) wakeLock = undefined; });
}

if (history.state?.willowSettings) history.replaceState(null, '');
for (const button of document.querySelectorAll('.open-settings')) button.onclick = openSettings;
byId('adjust-pad').onclick = event => {
  openSettings(event);
  byId('pad-x').focus();
};
byId('settings-done').onclick = () => closeSettings();
window.addEventListener('popstate', () => { if (!history.state?.willowSettings) closeSettings(true); });
layoutMode.onchange = () => {
  saveSetting(layoutMode, 'willow-layout');
  applyLayout();
  updateFeatured();
};
screenFilter.onchange = () => {
  saveSetting(screenFilter, 'willow-screen-filter');
  applyLook();
};
controlSize.onchange = () => {
  saveSetting(controlSize, 'willow-control-size');
  applyLook();
};
keepAwake.onchange = () => {
  saveSetting(keepAwake, 'willow-keep-awake');
  updateWakeLock();
};
const unpairDialog = byId('unpair-dialog');
byId('forget').onclick = () => {
  if (!token) return;
  unpairDialog.showModal();
};
byId('unpair-cancel').onclick = () => unpairDialog.close();
byId('unpair-confirm').onclick = () => {
  if (!token) return;
  unpairDialog.close();
  if (attached) send({ type: 'disconnect' });
  wanted = null;
  token = null;
  storeToken(null);
  clearArtwork();
  socket?.close();
  closeSettings();
};
unpairDialog.addEventListener('cancel', () => unpairDialog.close());
autoPlay.onclick = () => {
  if (autoPlay.disabled) return;
  if (autoPlayState.running) {
    setAutoPlay(false);
    return;
  }
  // Settings → Auto Play picks the model; without a choice the PC's default runs.
  const model = autoPlayModelsLive && knownModels.some(({ id }) => id === chosenModel) ? chosenModel : undefined;
  setAutoPlay(true, model);
};
autoPlayModel.onchange = () => {
  chosenModel = autoPlayModel.value;
  store('willow-autoplay-model', chosenModel);
};
function setAutoPlay(enabled, model) {
  autoPlayPending = enabled ? 'start' : 'stop';
  renderAutoPlay();
  send({ type: 'autoplay', enabled, model, goal: byId('goal').value, style: byId('style').value,
    minutes: Number(byId('minutes').value) });
}
librarySpeed.onchange = () => rememberSpeed(librarySpeed.value);
playerSpeed.onpointerdown = release;
playerSpeed.onchange = speedSelect.onchange = event => {
  const value = event.target.value;
  if (attached) requestSpeed(value);
  else rememberSpeed(value);
};
videoMode.onchange = () => {
  saveSetting(videoMode, 'willow-video-mode');
  if (attached) playback.select(videoMode.value);
};

function handle(message) {
  switch (message.type) {
    case 'audio': case 'timeline': case 'companion': case 'pong': case 'console-error':
      if (attached) hub.handle(message);
      break;
    case 'paired':
      retry = 500;
      busySince = 0;
      clearTimeout(reconnectTimer);
      reconnectTimer = undefined;
      paired = true;
      renderConnection();
      if (document.body.dataset.page === 'play' && wanted) send({ type: 'sessions' });
      else {
        setPickerStatus('Loading your games…');
        requestLibrary();
      }
      break;
    case 'library':
      renderLibrary(message);
      break;
    case 'library-error':
      if (document.body.dataset.page === 'picker') setPickerStatus(message.message, true);
      else if (deckShelf.open) deckShelfStatus.textContent = message.message;
      break;
    case 'artwork':
      showArtwork(message);
      break;
    case 'launching':
      send({ type: 'sessions' });
      break;
    case 'sessions': {
      if (document.body.dataset.page !== 'play' || attached || attaching) break;
      // Prefer the library window; the game appears once it has finished starting.
      const game = message.games.find(item => item.session_id === sessionId && item.game_id !== wanted?.replace);
      if (!game && wanted?.replace && !wanted.retry) {
        wanted.retry = true;
        setTimeout(() => { if (wanted?.replace && !attached) send({ type: 'sessions' }); }, 350);
      }
      if (game) {
        attaching = true;
        status.textContent = `Opening ${game.title || 'game'}…`;
        send({ type: 'connect', session: game.session_id, game: game.game_id });
      }
      break;
    }
    case 'attached':
      if (document.body.dataset.page !== 'play') {
        attaching = false;
        send({ type: 'disconnect' });
        break;
      }
      attached = true;
      hub.attach(wanted?.launch);
      if (wanted) wanted.launch = false;
      if (wanted?.id) {
        recent = [wanted.id, ...recent.filter(id => id !== wanted.id)].slice(0, 12);
        store('willow-recent', JSON.stringify(recent));
      }
      if (deckShelf.open) send({ type: 'library' });
      attaching = false;
      autoPlayState = message.autoplay;
      const models = message.autoplay_models ?? [];
      autoPlayModelsLive = Array.isArray(models) && models.length > 0;
      learnModels(models, autoPlayState?.default_model);
      renderAutoPlay();
      setSpeed(message.speed);
      if (gameSpeed !== undefined && gameSpeed !== Number(librarySpeed.value)) requestSpeed(librarySpeed.value);
      gba = message.platform === 'GBA';
      for (const button of buttons) {
        if (Number(button.dataset.key) <= 255) continue;
        button.disabled = !gba;
        button.title = gba ? '' : 'L and R are only on Game Boy Advance games.';
      }
      byId('game-title').textContent = message.title || 'Untitled game';
      byId('game-title').hidden = false;
      hint.textContent = 'Waiting for the picture…';
      showPause(message.paused);
      playback.select(videoMode.value);
      updateWakeLock();
      break;
    case 'pause':
      if (attached) showPause(message.paused);
      break;
    case 'pause-error':
      if (attached) {
        showPause(paused);
        showPlayerStatus(message.message);
      }
      break;
    case 'autoplay':
      if (!attached) break;
      autoPlayState = message.autoplay;
      if (message.acknowledged) autoPlayPending = undefined;
      // The PC's default can change from its menu or Settings while the phone is attached.
      if (typeof autoPlayState?.default_model === 'string' && autoPlayState.default_model !== pcDefaultModel) {
        learnModels(undefined, autoPlayState.default_model);
      }
      renderAutoPlay();
      renderPlayerStatus();
      break;
    case 'autoplay-error':
      if (!attached) break;
      autoPlayPending = undefined;
      renderAutoPlay();
      showPlayerStatus(message.message);
      break;
    case 'speed':
      if (attached) {
        setSpeed(message.speed);
        rememberSpeed(message.speed);
        renderPlayerStatus();
      }
      break;
    case 'speed-error':
      if (attached) {
        setSpeed(gameSpeed);
        showPlayerStatus(message.message);
      }
      break;
    case 'video':
    case 'video-error':
    case 'video-started':
      if (attached) playback.control(message);
      break;
    case 'detached':
      if (wanted?.replace && !attached && !message.message) break;
      if (document.body.dataset.page === 'play') {
        returnToPicker(message.message ? 'The game closed on the PC. Choose a game to continue.' : undefined);
      }
      break;
    case 'error':
      attaching = false;
      if (document.body.dataset.page === 'play' && !attached) returnToPicker(message.message);
      else if (document.body.dataset.page === 'picker') setPickerStatus(message.message, true);
      else status.textContent = message.message;
      break;
  }
}

function connect() {
  socket = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/control`);
  socket.binaryType = 'arraybuffer';
  socket.onopen = () => send({ type: 'pair', token: token || '' });
  socket.onmessage = ({ data }) => {
    if (typeof data === 'string') return handle(JSON.parse(data));
    if (attached) playback.receive(data);
  };
  socket.onclose = ({ code }) => {
    paired = false;
    featured.hidden = true;
    artBusy = false;
    clearGame();
    renderConnection();
    if (!token && code === 4001) {
      document.body.dataset.page = 'picker';
      clearArtwork();
      library.replaceChildren();
      resume.hidden = search.hidden = true;
      setPickerStatus('This phone is unpaired. In Willow on the PC, choose Pair iPhone, then scan the QR code with Camera.');
    } else if (code === 4001) {
      token = null;
      renderConnection();
      storeToken(null);
      document.body.dataset.page = 'picker';
      clearArtwork();
      library.replaceChildren();
      resume.hidden = search.hidden = true;
      setPickerStatus('This phone is no longer paired with Willow on this PC. In Willow, choose Pair iPhone and scan the QR code again.');
    } else if (code === 4002) {
      // A tab Safari just backgrounded can hold the slot for a few seconds.
      busySince ||= Date.now();
      if (Date.now() - busySince < 15000) {
        setPickerStatus('Waiting for the previous connection to close…', true);
        clearTimeout(reconnectTimer);
        reconnectTimer = setTimeout(connect, 1500);
      } else {
        busySince = 0;
        setPickerStatus('Another Willow Mobile tab is connected. Close it, then tap Check again.', true);
      }
    } else {
      document.body.dataset.page = 'picker';
      setPickerStatus('Lost the connection to the PC. Reconnecting…', true);
      clearTimeout(reconnectTimer);
      reconnectTimer = setTimeout(connect, retry);
      retry = Math.min(retry * 2, 5000);
    }
  };
}

// Keep the first thumb in control while other fingers press action buttons.
directions.onpointerdown = event => {
  if (!attached || paused || event.button !== 0 || stickPointer !== undefined) return;
  event.preventDefault();
  directions.setPointerCapture(event.pointerId);
  stickPointer = event.pointerId;
  directions.setAttribute('data-active', '');
  moveStick(event);
};
directions.onpointermove = event => {
  if (event.pointerId === stickPointer) moveStick(event);
};
directions.onpointerup = directions.onpointercancel = directions.onlostpointercapture = event => {
  if (event.pointerId !== stickPointer) return;
  resetStick();
  updateKeys();
};

for (const button of buttons) {
  button.onclick = event => {
    if (event.detail || !attached || paused || button.disabled || lastKeys) return;
    // VoiceOver and keyboard activation produce a click without a pointer event.
    send({ type: 'keys', keys: Number(button.dataset.key) });
    send({ type: 'keys', keys: 0 });
  };
  if (directions.contains(button)) continue;
  button.onpointerdown = event => {
    if (!attached || paused || button.disabled || event.button !== 0) return;
    event.preventDefault();
    button.setPointerCapture(event.pointerId);
    pointers.set(event.pointerId, Number(button.dataset.key));
    updateKeys();
  };
  button.onpointerup = button.onpointercancel = button.onlostpointercapture = event => {
    if (pointers.delete(event.pointerId)) updateKeys();
  };
}
// Block iOS long-press selection and callouts without disabling zoom or
// text editing in the library and settings. Gameplay uses Pointer Events.
gamepad.addEventListener('touchstart', event => event.preventDefault(), { passive: false });
for (const name of ['selectstart', 'contextmenu']) {
  byId('play-viewport').addEventListener(name, event => {
    if (document.body.dataset.page === 'play' && !settingsOpen()) event.preventDefault();
  });
}
window.addEventListener('keydown', event => {
  const bit = keyMap.get(event.code);
  if (event.code === 'Escape' && settingsOpen()) {
    if (unpairDialog.open) return;
    return closeSettings();
  }
  if (!attached || paused || settingsOpen() || document.querySelector('dialog[open]') || !bit || (bit > 255 && !gba) ||
      event.target.closest('button, input, select')) return;
  event.preventDefault();
  keyboard.set(event.code, bit);
  updateKeys();
});
window.addEventListener('keyup', event => {
  if (keyboard.delete(event.code)) updateKeys();
});
window.addEventListener('blur', release);
window.addEventListener('pagehide', () => socket?.close());
window.addEventListener('pageshow', event => { if (event.persisted) location.reload(); });
// Opening a new pairing link in this tab only changes the fragment, so reload to read it.
window.addEventListener('hashchange', () => {
  if (new URLSearchParams(location.hash.slice(1)).has('pair')) location.reload();
});
document.addEventListener('visibilitychange', () => {
  if (document.hidden) release();
  updateWakeLock();
});
setInterval(() => { if (attached && !paused && !document.hidden) updateKeys(true); }, 150);
function pollPad() {
  let next = 0;
  if (attached && !paused && !settingsOpen() && !document.querySelector('dialog[open]') && !document.hidden && document.hasFocus()) {
    try {
      const pad = Array.from(navigator.getGamepads?.() || []).find(p => p?.mapping === 'standard');
      next = gamepadMask(pad, gba);
    } catch {} // Browser permissions may block the Gamepad API.
  }
  if (physical !== next) {
    physical = next;
    updateKeys();
  }
  requestAnimationFrame(pollPad);
}
requestAnimationFrame(pollPad);
// Keep the picker current (running game, finished scans) and wait for a starting game.
setInterval(() => {
  if (!paired || document.hidden) return;
  if (document.body.dataset.page === 'picker') requestLibrary();
  else if (document.body.dataset.page === 'play' && !attached && !attaching) send({ type: 'sessions' });
}, 2500);

renderConnection();
renderModels();
connect();
