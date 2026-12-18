// Browser-side controls. Only preset identifiers and opaque timeline names cross the socket.
export function gamepadMask(pad, gba) {
  if (pad?.mapping !== 'standard') return 0;
  const bits = [1, 2, 0, 0, 512, 256, 0, 0, 4, 8, 0, 0, 64, 128, 32, 16];
  let keys = bits.reduce((mask, bit, i) => pad.buttons[i]?.pressed ? mask | bit : mask, 0);
  const [x, y] = pad.axes;
  if (Math.abs(x) > .55) keys |= x > 0 ? 16 : 32;
  if (Math.abs(y) > .55) keys |= y > 0 ? 128 : 64;
  return keys & (gba ? 1023 : 255);
}

export function readList(value) {
  try {
    const items = JSON.parse(value);
    if (Array.isArray(items)) return items.filter(item => typeof item === 'string');
  } catch {}
  return [];
}

// Town ids follow the outdoor map group. Indoor groups 1–16 start with Littleroot.
const towns = ['Petalburg', 'Slateport', 'Mauville', 'Rustboro', 'Fortree', 'Lilycove', 'Mossdeep', 'Sootopolis',
  'Ever Grande', 'Littleroot', 'Oldale', 'Dewford', 'Lavaridge', 'Fallarbor', 'Verdanturf', 'Pacifidlog'];
const locations = [[1,9],[8,10],[8,6],[0,5],[12,0],[18,3],[24,5],[21,7],[27,8],[4,11],[4,9],[2,14],[5,3],[3,0],
  [4,6],[17,10],[4,10],[2,9],[4,8],[0,7],[0,10],[0,13],[3,14],[6,14],[8,12],[8,7],[8,0],[6,3],[4,0],[1,0],
  [0,2],[1,5],[5,6],[10,6],[11,0],[13,0],[14,3],[16,4],[12,6],[20,3],[24,3],[20,6],[23,6],[23,9],[24,10],
  [21,10],[18,10],[15,10],[12,10],[9,10]];
const gyms = [3, 11, 2, 12, 0, 4, 6, 7];
const badges = ['Stone', 'Knuckle', 'Dynamo', 'Heat', 'Balance', 'Feather', 'Mind', 'Rain'];

export function areaIndex(map) {
  if (!map) return -1;
  if (map.group === 0 && map.number < locations.length) return map.number;
  return map.group > 0 && map.group <= 16 ? (map.group + 8) % 16 : -1;
}

// Undo the player rotation before calculating joystick angles in game coordinates.
export function padAxes(x, y, turn) {
  if (turn === 'right') return [y, -x];
  if (turn === 'left') return [-y, x];
  return [x, y];
}

// Coordinates are in radii from the centre. Give cardinal directions 60° each
// for grid movement and diagonals 30°. The knob stops at the rim during long drags.
export function joystickInput(dx, dy, turn) {
  const [x, y] = padAxes(dx, dy, turn);
  const distance = Math.hypot(x, y);
  let keys = 0;
  if (distance >= .2) {
    if (Math.abs(x) > distance / 2) keys |= x > 0 ? 16 : 32;
    if (Math.abs(y) > distance / 2) keys |= y > 0 ? 128 : 64;
  }
  const scale = 1 / Math.max(1, distance);
  return { keys, x: x * scale, y: y * scale };
}

export function playerTurn(lock, landscape) {
  if (lock === 'landscape' && !landscape) return 'right';
  if (lock === 'portrait' && landscape) return 'left';
  return 'none';
}

export async function toggleBrowserFullscreen(doc) {
  const root = doc.documentElement;
  if ((doc.fullscreenElement || doc.webkitFullscreenElement) === root) {
    const exit = doc.exitFullscreen || doc.webkitExitFullscreen;
    await exit.call(doc);
  } else if (root.requestFullscreen) {
    await root.requestFullscreen({ navigationUI: 'hide' });
  } else if (root.webkitRequestFullscreen) {
    await root.webkitRequestFullscreen();
  } else {
    return false;
  }
  return true;
}

export function dashboard({ send, readStored, store, release, title, attached, start }) {
  const el = id => document.getElementById(id);
  const dialog = el('dashboard');
  let audio, nextTime = 0, frames = 0, ping, previous, lastBattle, lastMap;
  let resumeSwitch = false;
  let lastPing = performance.now();
  const resume = el('resume-switch');
  resume.checked = readStored('willow-resume-switch') === 'yes';
  resume.onchange = () => store('willow-resume-switch', resume.checked ? 'yes' : '');
  const events = readList(readStored('willow-journal'));
  function renderEvents() {
    el('events').replaceChildren(...events.map(text => {
      const item = document.createElement('article');
      item.textContent = text;
      const image = readStored('willow-shot-' + text);
      if (image?.startsWith('data:image/jpeg;base64,')) {
        const preview = document.createElement('img');
        preview.src = image;
        preview.alt = 'Gameplay at this point';
        item.prepend(preview);
      }
      return item;
    }));
  }
  function record(text, alert = false) {
    if (!text) return;
    events.unshift(new Date().toLocaleString() + ' · ' + title() + ' · ' + text);
    if (events.length > 50) {
      const expired = events.pop();
      try { localStorage.removeItem('willow-shot-' + expired); } catch {}
    }
    if (!el('frame').hidden && previous?.running && !text.startsWith('Using ')) {
      const thumb = document.createElement('canvas');
      thumb.width = 120;
      thumb.height = 80;
      thumb.getContext('2d').drawImage(el('frame'), 0, 0, 120, 80);
      store('willow-shot-' + events[0], thumb.toDataURL('image/jpeg', .65));
    }
    store('willow-journal', JSON.stringify(events));
    if (dialog.open) renderEvents();
    if (alert && readStored('willow-alerts') && globalThis.Notification?.permission === 'granted') {
      try { new Notification('Willow · ' + title(), { body: text }); } catch {}
    }
  }
  el('notify').hidden = !globalThis.Notification;
  el('notify').onclick = async () => {
    const enabled = !readStored('willow-alerts') && await Notification.requestPermission() === 'granted';
    store('willow-alerts', enabled ? 'yes' : '');
    el('notify').textContent = enabled ? 'Disable alerts' : 'Enable alerts';
  };
  if (readStored('willow-alerts')) el('notify').textContent = 'Disable alerts';
  for (const id of ['opacity', 'face-y', 'pad-x', 'pad-y', 'goal', 'minutes', 'style', 'buzz']) {
    const control = el(id);
    const saved = readStored('willow-' + id);
    if (id === 'buzz') control.checked = saved === 'true';
    // Previous versions persisted 10 even when the slider was untouched.
    else if (id === 'pad-x' && saved === '10' && !readStored('willow-pad-migrated')) control.value = '0';
    else if (saved !== null) control.value = saved;
    control.oninput = () => {
      store('willow-' + id, id === 'buzz' ? String(control.checked) : control.value);
      if (control.type === 'range') document.body.style.setProperty(id === 'opacity' ? '--alpha' : '--' + id,
        id === 'opacity' || id === 'pad-x' ? control.value / 100 : control.value + '%');
    };
    if (control.type === 'range') control.oninput();
  }
  store('willow-pad-migrated', 'yes');
  el('sound').onclick = async () => {
    try {
      if (audio) {
        await audio.close();
        audio = undefined;
      } else {
        audio = new AudioContext();
        await audio.resume();
        nextTime = 0;
      }
      el('sound').textContent = audio ? 'Mute audio' : 'Enable audio';
      send({ type: 'audio', enabled: Boolean(audio) });
    } catch { el('console-error').textContent = 'Audio unavailable. Check browser permissions.'; }
  };
  function play({ pcm, rate }) {
    if (!audio || audio.state !== 'running' || rate < 8000 || rate > 96000) return;
    const samples = new Int16Array(Uint8Array.from(atob(pcm), c => c.charCodeAt(0)).buffer);
    if (nextTime > audio.currentTime + .18 || samples.length < 2) return;
    const buffer = audio.createBuffer(2, samples.length / 2, rate);
    for (let i = 0; i < 2; i++) {
      const channel = buffer.getChannelData(i);
      for (let j = 0; j < channel.length; j++) channel[j] = samples[j * 2 + i] / 32768;
    }
    const source = audio.createBufferSource();
    source.buffer = buffer;
    source.connect(audio.destination);
    if (nextTime < audio.currentTime) nextTime = audio.currentTime + .04;
    source.start(nextTime);
    nextTime += buffer.duration;
  }
  const orientation = matchMedia('(orientation: landscape)');
  const rotation = el('rotation');
  const libraryRotation = el('library-rotation');
  const screen = el('screen');
  const root = document.documentElement;
  const nativeFullscreen = () => document.fullscreenElement || document.webkitFullscreenElement;
  const savedLock = readStored('willow-rotation');
  if (['landscape', 'portrait'].includes(savedLock)) rotation.value = savedLock;
  function rotate() {
    if (attached()) release();
    libraryRotation.value = rotation.value;
    document.body.dataset.turn = playerTurn(rotation.value, orientation.matches);
    el('play-viewport').scrollTop = 0;
  }
  rotation.onchange = () => {
    store('willow-rotation', rotation.value);
    rotate();
  };
  libraryRotation.onchange = () => {
    rotation.value = libraryRotation.value;
    rotation.onchange();
  };
  orientation.addEventListener('change', rotate);
  rotate();

  function setFocus(active) {
    document.body.classList.toggle('focus', active);
    screen.setAttribute('aria-pressed', String(active));
    screen.setAttribute('aria-label', active ? 'Show toolbar' : 'Hide toolbar');
    el('play-viewport').scrollTop = 0;
  }
  const help = el('fullscreen-help');
  const installed = navigator.standalone || matchMedia('(display-mode: standalone)').matches;
  function showHelp() {
    el('fullscreen-instructions').hidden = Boolean(installed);
    el('fullscreen-installed').hidden = !installed;
    if (!help.open) help.showModal();
  }
  function syncFullscreen() {
    const active = nativeFullscreen() === root;
    for (const button of [el('fullscreen'), el('focus-mode')]) {
      button.textContent = active ? 'Exit' : 'Fullscreen';
      button.setAttribute('aria-pressed', String(active));
      button.setAttribute('aria-label', active ? 'Exit browser fullscreen' : 'Browser fullscreen');
    }
  }
  for (const event of ['fullscreenchange', 'webkitfullscreenchange']) {
    document.addEventListener(event, syncFullscreen);
  }
  document.addEventListener('webkitfullscreenerror', showHelp);
  syncFullscreen();
  el('fullscreen').onclick = el('focus-mode').onclick = async () => {
    if (!attached()) return;
    release();
    dialog.close();
    try {
      if (!await toggleBrowserFullscreen(document)) showHelp();
    } catch {
      showHelp();
    }
  };
  screen.onclick = () => {
    if (!attached()) return;
    release();
    setFocus(!document.body.classList.contains('focus'));
  };
  screen.onkeydown = event => {
    if (event.code !== 'Enter' && event.code !== 'Space') return;
    event.preventDefault();
    event.stopPropagation();
    if (!event.repeat) screen.click();
  };
  window.addEventListener('keydown', event => {
    if (event.key === 'Escape' && document.body.classList.contains('focus')) setFocus(false);
  });
  el('start-goal').onclick = () => { dialog.close(); start(); };
  el('dismiss').onclick = () => dialog.close();
  function query() {
    if (attached() && el('companion').open) send({ type: 'companion' });
  }
  el('companion').ontoggle = query;
  const timeline = (operation, name) => {
    el('console-error').textContent = '';
    send({ type: 'timeline', operation, name });
  };
  el('timeline').ontoggle = () => { if (el('timeline').open) timeline('list'); };
  el('checkpoint').onclick = () => timeline('manual');
  el('journal').onclick = el('hub').onclick = () => {
    release();
    el('live-tools').hidden = !attached();
    el('start-goal').disabled = !attached();
    el('console-error').textContent = '';
    renderEvents();
    dialog.showModal();
    query();
    if (attached() && el('timeline').open) timeline('list');
  };
  setInterval(() => {
    if (!attached() || document.hidden) return;
    query();
    ping = performance.now();
    send({ type: 'ping' });
  }, 2000);
  function companion(state) {
    const { player, map, party, story_progress: progress, battle, local } = state;
    const index = areaIndex(map);
    const area = index < 0 ? `Map ${map?.group}·${map?.number}` : towns[index] || 'Route ' + (85 + index);
    const next = badges.findIndex(badge => !progress?.badges?.includes(badge));
    el('suggestion').textContent = !progress ? '' : next < 0 ? 'All badges earned · Visit Ever Grande' :
      `Next badge suggestion · ${towns[gyms[next]]} Gym (${badges[next]})`;
    el('region').hidden = !map;
    if (map && lastMap !== map.id) {
      el('town').textContent = 'Tap a marker to inspect a town.';
      el('region').replaceChildren(...locations.flatMap(([x,y], i) => {
        if (i >= towns.length && i !== index) return [];
        const marker = document.createElement('button');
        const label = towns[i] || area;
        marker.setAttribute('aria-label', label);
        marker.className = i === index ? 'current' : '';
        marker.style.left = (5 + x * 3.3) + '%';
        marker.style.top = (6 + y * 6.2) + '%';
        marker.onclick = () => {
          const badge = badges[gyms.indexOf(i)];
          el('town').textContent = label + (badge ? ' · ' + badge + ' Badge' +
            (progress?.badges?.includes(badge) ? ' ✓' : '') : '') + (i === index ? ' · You are here' : '');
        };
        return [marker];
      }));
    }
    el('location').textContent = !state.supported ? 'No companion for this ROM revision.' : state.party_only ? 'Party · read only' :
      !player ? 'Waiting for an active map…' :
      `${area}  (${player.x}, ${player.y}) · ${progress?.badge_count ?? '–'}/8 badges · ${state.interaction}` +
      (state.pokedex ? ` · ${state.pokedex.owned} caught / ${state.pokedex.seen} seen` : '');
    if (map && map.id !== lastMap) {
      record(`Entered ${area} · ${progress?.badge_count ?? '–'} badges`);
      lastMap = map.id;
    }
    const enemy = battle?.battlers?.find(b => b.side === 'opponent' && !b.absent);
    if (enemy && enemy.species_id !== lastBattle) record((enemy.shiny ? 'Shiny! ' : 'Encounter · ') +
      (enemy.species_name || '#' + enemy.species_id), enemy.shiny);
    lastBattle = enemy?.species_id;
    el('tiles').replaceChildren(...(local?.tiles || []).map(tile => {
      const button = document.createElement('button');
      const here = tile.x === player.x && tile.y === player.y;
      button.className = here ? 'here' : tile.collision || !tile.known ? 'wall' : '';
      button.textContent = here ? '●' : tile.occupied ? '◆' : tile.trainer_risk ? '!' : tile.ladder ? '↗' : '·';
      button.setAttribute('aria-label', 'Tile ' + tile.x + ', ' + tile.y);
      button.onclick = () => {
        el('tile-info').textContent = `(${tile.x}, ${tile.y}) · ${!tile.known ? 'Unknown' : tile.occupied ? 'Occupied' :
          tile.trainer_risk ? 'Trainer nearby' : tile.collision ? 'Obstacle' : 'Open terrain'}`;
      };
      return button;
    }));
    el('party').replaceChildren(...(party?.members || []).map(mon => {
      const card = document.createElement('article');
      card.textContent = mon.available === false ? 'Reading party…' :
        `${mon.species_name || '#' + mon.species_id} · Lv ${mon.level} · HP ${mon.hp}/${mon.max_hp} · ${mon.status ? 'Status ' + mon.status : 'Healthy'}\n` +
        mon.moves.filter(m => m.id).map(m => `${m.name || '#' + m.id} (${m.pp} PP)`).join(' · ');
      return card;
    }));
  }
  return {
    frame() { frames++; },
    reset() {
      previous = lastMap = lastBattle = undefined;
      frames = 0;
      lastPing = performance.now();
      el('entries').replaceChildren();
      for (const id of ['tiles', 'location', 'party', 'region', 'town', 'suggestion', 'activity', 'tile-info', 'metrics', 'signal']) el(id).textContent = '';
      setFocus(false);
      dialog.close();
    },
    attach(launch) {
      if (audio) send({ type: 'audio', enabled: true });
      resumeSwitch = launch && resume.checked;
      if (resumeSwitch) timeline('list');
    },
    activity(state) {
      if (!state) return;
      const text = [state.mission, state.model, state.message, state.activity].filter(Boolean).join(' · ');
      el('activity').textContent = text || 'Ready';
      el('start-goal').textContent = state.running ? 'Take control' : 'Start mission';
      if (previous?.running && !state.running) record(state.message || 'Auto Play ended', true);
      else if (state.running && state.activity && state.activity !== previous?.activity) record(state.activity);
      previous = state;
    },
    handle(message) {
      if (message.type === 'audio') play(message);
      if (message.type === 'console-error') {
        resumeSwitch = false;
        el('console-error').textContent = message.message;
        if (!dialog.open) el('status').textContent = message.message;
      }
      if (message.type === 'companion') companion(message.result);
      if (message.type === 'pong') {
        const latency = Math.round(performance.now() - ping);
        const fps = Math.round(1000 * frames / Math.max(1, performance.now() - lastPing));
        el('signal').textContent = `${latency} ms · ${fps} FPS`;
        el('signal').toggleAttribute('data-slow', latency > 100);
        el('metrics').textContent = `${latency} ms round trip · ${fps} FPS · Tap the game to toggle the toolbar`;
        lastPing = performance.now();
        frames = 0;
      }
      if (message.type === 'timeline') {
        if (resumeSwitch && message.operation === 'list') {
          resumeSwitch = false;
          const latest = message.result.entries[0]?.name;
          if (latest?.endsWith('-switch')) return timeline('restore', latest);
        }
        if (message.operation !== 'list') record(message.operation === 'manual' ? 'Checkpoint saved' : 'Checkpoint restored');
        el('entries').replaceChildren(...message.result.entries.map(({ name, image }) => {
          const button = document.createElement('button');
          const [timestamp, kind] = name.split('-');
          button.textContent = `${new Date(Number(timestamp)).toLocaleString()} · ${kind}`;
          if (image) {
            const preview = document.createElement('img');
            preview.alt = '';
            preview.src = 'data:image/jpeg;base64,' + image;
            button.prepend(preview);
          }
          button.onclick = () => {
            if (confirm('Back up the current game and restore this checkpoint?')) timeline('restore', name);
          };
          return button;
        }));
        if (!message.result.entries.length) el('entries').textContent = 'No checkpoints yet.';
      }
    },
  };
}
