// GTA VI Web Menu: the page. A trainer-style menu: a stack of submenus, each a list of rows.
// It polls /api/state and sends row presses to /api/*. The server runs one job at a time, so the page
// only has to show what it reports.
//
// Touch: tap a row. Keyboard: Up/Down move, Enter or Right selects, Backspace/Escape/Left goes back.
'use strict';

const CAT_ORDER = ['Vehicle', 'Player', 'World', 'Money', 'Visual', 'Other'];
const NOTE = 'Story mode only. Use at your own risk and save often.';
const RESULT = {
  ok: (n) => `Spawned ${n} next to you.`,
  unconfirmed: (n) => `The spawn call for ${n} ran, but the game did not report a new vehicle. Look around you.`,
  timeout: (n, s) => `${n} did not load within ${s} s. Nothing was spawned and the request was released. Try again.`,
  unknown_model: (n) => `This game build has no model for ${n}.`,
  not_in_game: () => 'No player found. Load into story mode, then try again.',
  build_mismatch: () => 'Game build check failed. The spawner is blocked.',
  not_picked_up: () => 'The game did not run the call. Unpause or leave the menu, then try again.',
  error: () => 'The spawn failed. Open the log for details.',
  busy: () => 'A spawn is already running.',
};
const PHASE = { preparing: 'Preparing', loading: 'Loading model', spawning: 'Spawning', releasing: 'Releasing the model request' };

const $ = (id) => document.getElementById(id);
const store = {
  get(k, d) { try { return localStorage.getItem(k) ?? d; } catch { return d; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch { /* private mode */ } },
};

let state = null;            // last /api/state
let reachable = true;
let seq = 0;                 // last log line received
let logText = '';
let vehicles = [];
let picked = store.get('vehicle', '');
let note = null;             // {text, kind}: a short message for the footer (validation, busy, not connected)
let stack = ['main'];        // open menus, last = visible
const cursor = new Map();    // menu id -> highlighted row index
const fields = new Map();    // field key -> typed text (survives re-renders)
let drawn = '';              // signature of the rows currently in the DOM
let items = [];

function el(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'class') e.className = v;
    else if (k === 'text') e.textContent = v;
    else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else if (v !== false && v != null) e.setAttribute(k, v === true ? '' : v);
  }
  for (const k of kids) if (k) e.append(k);
  return e;
}

async function api(method, path) {
  const r = await fetch(path, { method, headers: method === 'POST' ? { 'X-Live-Remote': '1' } : {}, cache: 'no-store' });
  let body = null;
  try { body = await r.json(); } catch { /* not JSON */ }
  return { ok: r.ok, status: r.status, body };
}

// One POST at a time from this page; the server also refuses a second job with 409 "busy".
let sending = false;
async function act(path) {
  if (sending) return;
  sending = true;
  note = null;
  try {
    const r = await api('POST', path);
    if (!r.ok) {
      const err = r.body && r.body.error;
      note = { kind: 'warn', text: err === 'busy' ? 'Another action is still running.' : err === 'not_connected' ? 'Connect first.' : 'Request failed.' };
    }
  } catch {
    note = { kind: 'bad', text: 'Menu not reachable.' };
  }
  sending = false;
  await poll();
}

const canAct = () => !!state && reachable && !!state.connected && !state.busy && state.game.verified >= 0;
const vehName = (v) => v.display || v.model;
const optName = (o) => o.name_en || o.name;
const visibleOpts = (c) => (c.opts || []).filter((o) => !o.hidden);

function stateText(c) {
  if (c.status === 'nc') return '';
  if (c.status === 'err') return 'Read error';
  if (c.status === 'partial') return 'Partial';
  if (c.type === 'check') return c.status === 'on' ? 'ON' : 'OFF';
  if (c.type === 'invitem' || c.type === 'value') return c.status === 'on' ? c.text : '';
  if (c.type === 'ncall') {
    if (c.text && c.status === 'on') return c.text;
    if (c.onoff && c.status === 'on') return 'ON';
    if (c.onoff && c.status === 'off') return 'OFF';
  }
  if ((c.type === 'ncall' || c.type === 'list') && c.cur >= 0 && c.opts && c.opts[c.cur]) return optName(c.opts[c.cur]);
  return '';
}
const valClass = (s) => (s === 'ON' ? 'on' : s === 'OFF' ? 'off' : '');

function open(id) { stack.push(id); note = null; render(); }
function back() { if (stack.length > 1) { stack.pop(); note = null; render(); } }
function need() { note = { kind: 'warn', text: state && state.connected ? (state.busy ? 'Another action is still running.' : 'Blocked: unsupported game version.') : 'Connect first.' }; render(); }
function connect() {
  const host = (fields.get('host') ?? '').trim();
  if (state) store.set('host:' + state.app.platform, host);
  act('/api/connect' + (host ? `?host=${encodeURIComponent(host)}` : ''));
}

// ---------- menus: each returns {title, rows, desc?} ----------
// row: {label, val, cls, kind: 'sub'|'action'|'info'|'field'|'veh'|'log', desc, dis, run, ...}
function menuMain() {
  const rows = [];
  const on = state.connected;
  rows.push({ label: 'Connection', val: on ? 'Connected' : 'Not connected', cls: on ? 'on' : 'off', kind: 'sub', run: () => open('conn'),
    desc: on ? 'Connected to ps5debug and the game.' : 'Load ps5debug, start the game, then connect. Connecting only reads.' });
  const sp = state.cards.find((c) => c.type === 'vspawn');
  if (sp) rows.push({ label: 'Vehicle Spawner', val: `${sp.nveh} ›`, kind: 'sub', run: () => open('spawn:' + sp.id), desc: sp.hint_en });
  for (const cat of CAT_ORDER) {
    const n = state.cards.filter((c) => c.cat === cat && c.type !== 'vspawn').length;
    if (n) rows.push({ label: cat, val: `${n} ›`, kind: 'sub', run: () => open('cat:' + cat), desc: `${cat} options.` });
  }
  rows.push({ label: 'Log', val: '›', kind: 'sub', run: () => open('log'), desc: 'What the menu did, step by step.' });
  return { title: 'Main Menu', rows };
}

function menuConn() {
  const on = state.connected, rows = [];
  const fw = state.dbg.fw ? `${Math.floor(state.dbg.fw / 100)}.${String(state.dbg.fw % 100).padStart(2, '0')}` : '';
  if (!on) {
    if (!fields.has('host')) fields.set('host', store.get('host:' + state.app.platform, state.host || ''));
    rows.push({ kind: 'field', key: 'host', placeholder: '127.0.0.1', mode: 'decimal', go: 'Connect', run: connect, dis: !!state.busy,
      label: state.app.platform === 'ps5' ? 'ps5debug address' : 'PS5 IP address',
      desc: state.app.platform === 'ps5' ? 'ps5debug address. Leave 127.0.0.1 when the menu runs on the console.' : 'The IP address of your PS5.' });
  } else {
    rows.push({ label: 'Disconnect', val: state.host, kind: 'action', dis: !!state.busy, run: () => act('/api/disconnect'), desc: 'Closes the ps5debug connection. The game keeps its current changes.' });
  }
  rows.push({ label: 'Game', val: !on ? '—' : state.game.verified < 0 ? 'Unsupported version' : `${state.game.id} ${state.game.version}`, cls: on && state.game.verified < 0 ? 'off' : '', kind: 'info' });
  rows.push({ label: 'Debugger', val: on ? (state.dbg.brand ? state.dbg.brand.replace(/ \[.*$/, '') : `ps5debug ${state.dbg.version}`) : '—', kind: 'info' });
  rows.push({ label: 'Firmware', val: on && fw ? fw : '—', kind: 'info' });
  rows.push({ label: 'Menu', val: `${state.app.version} · ${state.app.platform}`, kind: 'info' });
  return { title: 'Connection', rows, desc: NOTE };
}

function cardRow(c) {
  const st = stateText(c), opts = visibleOpts(c), ok = canAct();
  const id = encodeURIComponent(c.id);
  if (c.type === 'check') {
    return { label: c.name, val: st || 'OFF', cls: valClass(st || 'OFF'), kind: 'action', dis: !ok, desc: c.hint_en,
      run: () => act(c.status === 'on' ? `/api/off?id=${id}` : `/api/apply?id=${id}`) };
  }
  if (!c.input && opts.length === 1) {
    return { label: c.name, val: st || optName(opts[0]), kind: 'action', dis: !ok, desc: c.hint_en, run: () => act(`/api/apply?id=${id}&opt=${opts[0].k}`) };
  }
  return { label: c.name, val: (st ? st + ' ' : '') + '›', cls: valClass(st), kind: 'sub', desc: c.hint_en, run: () => open('card:' + c.id) };
}

function menuCat(cat) {
  return { title: cat, rows: state.cards.filter((c) => c.cat === cat && c.type !== 'vspawn').map(cardRow) };
}

function menuCard(cid) {
  const c = state.cards.find((x) => x.id === cid);
  if (!c) return { title: '?', rows: [] };
  const rows = [], ok = canAct(), id = encodeURIComponent(c.id);
  if (c.input) {
    const isTime = c.input.kind === 'time', key = 'in:' + c.id;
    if (!fields.has(key)) fields.set(key, isTime ? '12:00' : String(c.input.def));
    rows.push({ kind: 'field', key, label: c.name, mode: isTime ? 'numeric' : 'decimal', go: 'Apply', dis: !ok, desc: c.hint_en,
      run: () => {
        const raw = fields.get(key) ?? ''; let v;
        if (isTime) {
          const m = /^\s*(\d{1,2}):(\d{1,2})\s*$/.exec(raw);
          if (!m || +m[1] > 23 || +m[2] > 59) { note = { kind: 'warn', text: 'Time must look like 08:30.' }; return render(); }
          v = +m[1] * 60 + +m[2];
        } else {
          v = Number(raw.replace(/,/g, ''));
          if (!raw.trim() || !Number.isFinite(v)) { note = { kind: 'warn', text: 'Type a number.' }; return render(); }
        }
        act(`/api/apply?id=${id}&opt=${c.inopt ?? 0}&value=${v}`);
      } });
  }
  for (const o of visibleOpts(c)) {
    const sel = state.connected && c.sel === o.k;
    rows.push({ label: optName(o), val: sel ? '●' : '', cls: sel ? 'mark' : '', kind: 'action', dis: !ok, desc: c.hint_en, run: () => act(`/api/apply?id=${id}&opt=${o.k}`) });
  }
  const st = stateText(c);
  return { title: c.name + (st ? ` · ${st}` : ''), rows };
}

function menuSpawn(cid) {
  const c = state.cards.find((x) => x.id === cid);
  const q = (fields.get('veh') ?? '').trim().toLowerCase();
  const rows = [{ kind: 'field', key: 'veh', label: 'Search', placeholder: 'Search vehicles', type: 'search', desc: 'Type to filter the list.' }];
  const mine = vehicles.filter((v) => v.card === cid && (!q || vehName(v).toLowerCase().includes(q) || v.model.includes(q)));
  for (const v of mine) rows.push({ kind: 'veh', label: vehName(v), val: v.display ? v.model : '', hash: v.hash, picked: v.hash === picked, desc: c ? c.hint_en : '',
    run: () => { picked = v.hash; store.set('vehicle', picked); note = null; render(); } });
  if (!mine.length) rows.push({ kind: 'info', label: 'No vehicle matches.', val: '' });
  return { title: 'Vehicle Spawner', rows, spawn: cid };
}

function menuLog() { return { title: 'Log', rows: [{ kind: 'log' }], desc: 'Newest lines are at the bottom.' }; }

function currentMenu() {
  const id = stack[stack.length - 1];
  if (id === 'main') return menuMain();
  if (id === 'conn') return menuConn();
  if (id === 'log') return menuLog();
  if (id.startsWith('cat:')) return menuCat(id.slice(4));
  if (id.startsWith('card:')) return menuCard(id.slice(5));
  if (id.startsWith('spawn:')) return menuSpawn(id.slice(6));
  return menuMain();
}

// ---------- draw ----------
const selectable = (r) => r.kind !== 'info' && r.kind !== 'log';
function clampCursor(id) {
  let i = cursor.get(id) ?? items.findIndex(selectable);
  if (i < 0 || i >= items.length || !selectable(items[i])) i = items.findIndex(selectable);
  cursor.set(id, i);
  return i;
}

function activate(i) {
  const r = items[i];
  if (!r || !selectable(r)) return;
  cursor.set(stack[stack.length - 1], i);
  if (r.kind === 'field') { const inp = $('list').querySelector(`[data-i="${i}"] input`); if (inp) inp.focus(); return render(); }
  if (r.dis) return need();
  r.run();
}

function drawRows(id, cur) {
  const list = $('list'); const keep = list.scrollTop;
  const active = document.activeElement && document.activeElement.tagName === 'INPUT' ? document.activeElement.dataset.key : null;
  const caret = active ? document.activeElement.selectionStart : null;
  list.replaceChildren();
  items.forEach((r, i) => {
    if (r.kind === 'log') { list.append(el('pre', { class: 'logtext', text: logText || 'Nothing yet.' })); return; }
    if (r.kind === 'field') {
      const inp = el('input', { type: r.type || 'text', inputmode: r.mode || 'text', autocomplete: 'off', spellcheck: 'false', placeholder: r.placeholder || '', 'aria-label': r.label, 'data-key': r.key });
      inp.value = fields.get(r.key) ?? '';
      inp.addEventListener('input', () => { fields.set(r.key, inp.value); if (r.key === 'veh') { cursor.set(id, 0); render(); } });
      inp.addEventListener('focus', () => { if (cursor.get(id) !== i) { cursor.set(id, i); render(); } });
      inp.addEventListener('keydown', (e) => { if (e.key === 'Enter' && r.run) { e.preventDefault(); r.dis ? need() : r.run(); } });
      const row = el('div', { class: 'row field', 'data-i': i }, inp);
      if (r.go) row.append(el('button', { class: 'go', type: 'button', text: r.go, disabled: !!r.dis, onclick: () => r.run() }));
      list.append(row);
      return;
    }
    const row = el(r.kind === 'info' ? 'div' : 'button', {
      class: 'row' + (r.kind === 'info' ? ' info' : '') + (i === cur ? ' cur' : '') + (r.dis ? ' dis' : '') + (r.picked ? ' picked' : ''),
      type: r.kind === 'info' ? null : 'button', role: 'option', 'aria-selected': String(i === cur), 'aria-disabled': r.dis ? 'true' : null, tabindex: '-1', 'data-i': i,
    }, el('span', { class: 'label', text: r.label }), el('span', { class: 'val ' + (r.cls || ''), text: r.val || '' }));
    if (r.kind !== 'info') row.addEventListener('click', () => activate(i));
    list.append(row);
  });
  list.scrollTop = keep;
  if (active) { const inp = list.querySelector(`input[data-key="${active}"]`); if (inp) { inp.focus(); try { inp.setSelectionRange(caret, caret); } catch { /* search inputs */ } } }
}

function drawSpawnBar(cid) {
  const box = $('action'); const sp = state.spawn;
  const v = vehicles.find((x) => x.hash === picked && x.card === cid);
  const mine = sp.id === cid, running = mine && sp.phase !== 'idle';
  const btn = el('button', { class: 'spawn-btn', type: 'button', id: 'spawn', disabled: !canAct() || !v || running,
    text: running ? 'Spawning…' : v ? `Spawn ${vehName(v)}` : 'Pick a vehicle' });
  btn.addEventListener('click', () => { if (!v) return; btn.disabled = true; act(`/api/spawn?id=${encodeURIComponent(cid)}&hash=${picked}`); });
  box.replaceChildren(btn);
  if (running) box.append(el('div', { class: 'bar' }, el('i', { style: `width:${Math.min(100, sp.timeout ? (sp.ms / sp.timeout) * 100 : 0)}%` })));
  box.hidden = false;
  if (note) return null;
  if (running) return { kind: '', text: `${PHASE[sp.phase] || ''}: ${sp.display}${sp.phase === 'loading' ? ` · ${(sp.ms / 1000).toFixed(1)} s` : ''}` };
  if (mine && sp.result !== 'none') {
    const kind = sp.result === 'ok' ? 'ok' : ['unconfirmed', 'timeout', 'not_in_game', 'not_picked_up'].includes(sp.result) ? 'warn' : 'bad';
    return { kind, text: (RESULT[sp.result] || RESULT.error)(sp.display, Math.round((sp.timeout || 6000) / 1000)) };
  }
  if (!state.connected) return { kind: 'warn', text: 'Connect first.' };
  return null;
}

function render() {
  const dot = $('dot');
  if (!state) { $('conn-text').textContent = reachable ? 'Loading…' : 'Menu not reachable'; dot.className = 'dot' + (reachable ? '' : ' bad'); return; }
  const on = !!state.connected, busy = !!state.busy, bad = on && state.game.verified < 0;
  dot.className = 'dot' + (!reachable ? ' bad' : busy ? ' busy' : bad ? ' bad' : on ? ' on' : '');
  $('conn-text').textContent = !reachable ? 'Menu not reachable' : busy ? 'Working…' : bad ? 'Unsupported game version · everything is blocked' : on ? 'Connected · game running' : 'Not connected';

  const id = stack[stack.length - 1];
  const menu = currentMenu();
  items = menu.rows;
  const cur = clampCursor(id);
  $('title').textContent = menu.title;
  $('back').hidden = stack.length < 2;
  const total = items.filter(selectable).length, pos = items.slice(0, cur + 1).filter(selectable).length;
  $('count').textContent = total && id !== 'log' ? `${pos} / ${total}` : '';

  const sig = id + '|' + cur + '|' + (id === 'log' ? logText.length : items.map((r) => [r.kind, r.label, r.val, r.cls, r.dis ? 1 : 0, r.picked ? 1 : 0].join('~')).join('|'));
  if (sig !== drawn) {
    const sameMenu = drawn.split('|')[0] === id;
    drawRows(id, cur);
    drawn = sig;
    const list = $('list');
    if (!sameMenu) list.scrollTop = id === 'log' ? list.scrollHeight : 0;
    const row = list.querySelector('.row.cur');
    if (row && sameMenu && lastInput === 'key') row.scrollIntoView({ block: 'nearest' });
  }

  let foot = null;
  if (menu.spawn) foot = drawSpawnBar(menu.spawn); else $('action').hidden = true;
  const r = items[cur];
  const desc = $('desc');
  const show = note || foot || { kind: '', text: (r && r.desc) || menu.desc || NOTE };
  desc.className = 'desc ' + (show.kind || '');
  desc.textContent = show.text;
}

// ---------- keyboard ----------
let lastInput = 'touch';
document.addEventListener('keydown', (e) => {
  const typing = e.target.tagName === 'INPUT';
  const id = stack[stack.length - 1];
  const move = (d) => {
    let i = cursor.get(id) ?? 0;
    for (let n = 0; n < items.length; n++) { i = (i + d + items.length) % items.length; if (selectable(items[i])) break; }
    cursor.set(id, i); lastInput = 'key';
    if (typing) e.target.blur();
    render();
  };
  if (e.key === 'ArrowDown') { e.preventDefault(); move(1); }
  else if (e.key === 'ArrowUp') { e.preventDefault(); move(-1); }
  else if (typing) { if (e.key === 'Escape') e.target.blur(); }
  else if (e.key === 'Enter' || e.key === 'ArrowRight') {
    e.preventDefault(); lastInput = 'key';
    const r = items[cursor.get(id)];
    if (r && r.kind === 'veh') { r.run(); const b = $('spawn'); if (e.key === 'Enter' && b && !b.disabled) b.click(); } else activate(cursor.get(id));
  } else if (e.key === 'Backspace' || e.key === 'Escape' || e.key === 'ArrowLeft') { e.preventDefault(); back(); }
});
document.addEventListener('pointerdown', () => { lastInput = 'touch'; });
$('back').addEventListener('click', back);

// ---------- polling ----------
let timer = null, polling = false;
async function poll() {
  if (polling) return;
  polling = true;
  clearTimeout(timer);
  try {
    const r = await api('GET', `/api/state?since=${seq}`);
    if (!r.ok || !r.body) throw new Error('state');
    if (r.body.seq < seq) { seq = 0; logText = ''; }   // the menu was restarted
    state = r.body; reachable = true;
    if (state.log.length) {
      logText += state.log.map((l) => l.t).join('\n') + '\n';
      if (logText.length > 60000) logText = logText.slice(-40000);
      seq = state.seq;
    }
    if (!vehicles.length && state.cards.some((c) => c.type === 'vspawn')) {
      const v = await api('GET', '/api/vehicles');
      if (v.ok && Array.isArray(v.body)) vehicles = v.body;
    }
  } catch {
    reachable = false;
  }
  polling = false;
  render();
  if (!document.hidden) timer = setTimeout(poll, state && state.busy ? 350 : reachable ? 1500 : 3000);
}
document.addEventListener('visibilitychange', () => { if (!document.hidden) poll(); });

// A service worker only registers on a secure origin (https or localhost). Over plain http on the
// console's IP the page still works; it just cannot be cached for offline start.
if ('serviceWorker' in navigator && window.isSecureContext) navigator.serviceWorker.register('/sw.js').catch(() => {});

render();
poll();
