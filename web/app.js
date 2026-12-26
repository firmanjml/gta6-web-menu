// GTA VI Web Menu: the page. A trainer-style menu: a stack of submenus, each a list of rows.
// It sends row presses to /api/* and shows what the server reports. The server runs one job at a time.
// A press is answered with the finished state (the POST waits for the job), so nothing is polled for;
// while a long job runs (a model load) the page long-polls and is told the moment something changes.
//
// Touch: tap a row. Keyboard: Up/Down move, Enter or Right selects, Backspace/Escape/Left goes back.
'use strict';

const CAT_ORDER = ['Vehicle', 'Player', 'Weapons', 'World', 'Money', 'Other'];
const NOTE = 'Story mode only. Use at your own risk and save often.';
const RESULT = {
  ok: (n) => tf('Spawned {n} in front of you.', { n }),
  unconfirmed: (n) => tf('Spawned {n}, but the game did not report a new vehicle. Look around you.', { n }),
  floating: (n) => tf('Spawned {n}, but it could not be moved to the ground. Look above you. The log says why.', { n }),
  timeout: (n, s) => tf('{n} did not load within {s} s. Nothing was spawned and the request was released. Try again.', { n, s }),
  unknown_model: (n) => tf('This game build has no model for {n}.', { n }),
  not_in_game: () => t('No player found. Load into story mode, then try again.'),
  build_mismatch: () => t('Game build check failed. The spawner is blocked.'),
  not_picked_up: () => t('The game did not run the call. Unpause or leave the menu, then try again.'),
  error: () => t('The spawn failed. Open the log for details.'),
  busy: () => t('A spawn is already running.'),
};
const PED_RESULT = {
  ok: (n) => tf('Created {n} and verified it as your current character.', { n }),
  unconfirmed: (n) =>
    tf('Creation or the switch to {n} was not confirmed. A queued ped may appear later. Check the log before trying again.', { n }),
  timeout: (n, s) => tf('{n} did not load within {s} s. Nothing was created and the request was released.', { n, s }),
  unknown_model: (n) => tf('This game build has no model for {n}.', { n }),
  not_picked_up: () => t('The script call did not complete. A queued ped may still appear; check the log.'),
  error: () => t('Ped creation or switching failed. Open the log for details.'),
};
const PED_NOTE = 'Save before changing character. Use on foot.';
const PHASE = {
  preparing: 'Preparing',
  loading: 'Loading model',
  spawning: 'Spawning',
  releasing: 'Releasing the model request',
};

const $ = (id) => document.getElementById(id);
const store = {
  get(k, d) {
    try {
      return localStorage.getItem(k) ?? d;
    } catch {
      return d;
    }
  },
  set(k, v) {
    try {
      localStorage.setItem(k, v);
    } catch {
      /* private mode */
    }
  },
};

// ---------- language (translations live in /i18n.js; without it the page is English) ----------
const I18N = (typeof window !== 'undefined' && window.VI_I18N) || null;
const LANGS = (I18N && I18N.LANGS) || [{ code: 'en', name: 'English' }];
const RTL_LANGS = ['ar', 'fa', 'ur', 'he'];
let lang = store.get('lang', 'en');
if (!LANGS.some((l) => l.code === lang)) lang = 'en';
function t(s) {
  const d = I18N && I18N.DICT && I18N.DICT[lang];
  return d && Object.prototype.hasOwnProperty.call(d, s) && d[s] ? d[s] : s;
}
function tf(s, vars) {
  let r = t(s);
  for (const k of Object.keys(vars || {})) r = r.split('{' + k + '}').join(String(vars[k]));
  return r;
}
function tval(v) {
  const s = String(v == null ? '' : v);
  if (s.endsWith(' ›')) return t(s.slice(0, -2)) + ' ›';
  return t(s);
}
function ttitle(s) {
  return String(s || '')
    .split(' · ')
    .map((p) => t(p))
    .join(' · ');
}
function applyLang() {
  if (document.documentElement && document.documentElement.setAttribute) {
    document.documentElement.setAttribute('lang', lang);
    document.documentElement.setAttribute('dir', RTL_LANGS.includes(lang) ? 'rtl' : 'ltr');
  }
  const dk = $('desc-kicker');
  if (dk) dk.textContent = t('Details');
  const bs = $('banner-sub');
  if (bs) bs.textContent = t('Story mode · PS5');
  const lb = $('lang');
  if (lb) {
    lb.title = t('Language');
    lb.setAttribute('aria-label', t('Language'));
  }
  const tb = $('theme');
  if (tb) tb.title = t('Switch theme');
}
function setLang(code) {
  if (!LANGS.some((l) => l.code === code)) return;
  lang = code;
  store.set('lang', code);
  applyLang();
}

let state = null; // last /api/state
let reachable = true;
let seq = 0; // last log line received
let logText = '';
let vehicles = [];
const pickedBy = new Map(); // card id -> chosen model hash
const getPicked = (cid) => {
  if (!pickedBy.has(cid)) pickedBy.set(cid, store.get('pick:' + cid, ''));
  return pickedBy.get(cid);
};
const setPicked = (cid, h) => {
  pickedBy.set(cid, h);
  store.set('pick:' + cid, h);
};
let note = null; // {text, kind}: a short message for the footer (validation, busy, not connected)
let stack = ['main']; // open menus, last = visible
const cursor = new Map(); // menu id -> highlighted row index
const fields = new Map(); // field key -> typed text (survives re-renders)
let drawn = ''; // signature of the rows currently in the DOM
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
  const r = await fetch(path, {
    method,
    headers: method === 'POST' ? { 'X-Live-Remote': '1' } : {},
    cache: 'no-store',
  });
  let body = null;
  try {
    body = await r.json();
  } catch {
    /* not JSON */
  }
  return { ok: r.ok, status: r.status, body };
}

// Takes a state object from the server. An answer that is older than what is already shown (a poll that
// was on its way when a press was answered) is dropped; "boot" changes when the menu program was restarted.
function applyState(b) {
  if (!b || !Array.isArray(b.cards)) return false;
  if (state && b.boot === state.boot && b.rev < state.rev) return true;
  if (state && (b.boot !== state.boot || b.seq < seq)) {
    seq = 0;
    logText = '';
  } // the menu was restarted
  state = b;
  reachable = true;
  if (b.log.length) {
    logText += b.log.map((l) => l.t).join('\n') + '\n';
    if (logText.length > 60000) logText = logText.slice(-40000);
  }
  seq = b.seq;
  return true;
}

// One POST at a time from this page; the server also refuses a second job with 409 "busy".
// wait: the server answers when the job is done (or after 2 s) and sends the new state along.
let sending = false,
  slow = false; // slow: the answer is taking a while, show "Working…"
async function act(path, wait = true) {
  if (sending) return;
  sending = true;
  note = null;
  let fresh = false;
  const late = setTimeout(() => {
    slow = true;
    render();
  }, 150);
  try {
    const r = await api('POST', wait ? `${path}${path.includes('?') ? '&' : '?'}wait=1&since=${seq}` : path);
    if (!r.ok) {
      const err = r.body && r.body.error;
      note = {
        kind: 'warn',
        text:
          err === 'busy'
            ? 'Another action is still running.'
            : err === 'not_connected'
              ? 'Connect first.'
              : 'Request failed.',
      };
    } else if (r.body && r.body.state) fresh = applyState(r.body.state);
  } catch {
    note = { kind: 'bad', text: 'Menu not reachable.' };
  }
  clearTimeout(late);
  slow = false;
  sending = false;
  if (fresh) {
    render();
    if (state.busy) poll();
    else schedule();
  } else await poll();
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
  if (c.type === 'invitem') return c.status === 'on' ? c.text : '';
  if (c.type === 'ncall') {
    if (c.id === 'gta6_ped_nearby' && c.text === 'Player changed') return 'Changed';
    if (c.id === 'gta6_ped_restore' && c.text === 'Original character restored') return 'Restored';
    if (c.text && c.status === 'on') return c.text;
    if (c.onoff && c.status === 'on') return 'ON';
    if (c.onoff && c.status === 'off') return 'OFF';
  }
  if ((c.type === 'ncall' || c.type === 'list') && c.cur >= 0 && c.opts && c.opts[c.cur]) return optName(c.opts[c.cur]);
  return '';
}
const valClass = (s) => (s === 'ON' ? 'on' : s === 'OFF' ? 'off' : '');

function open(id) {
  stack.push(id);
  note = null;
  render();
}
function back() {
  if (stack.length > 1) {
    stack.pop();
    note = null;
    render();
  }
}
function need() {
  note = {
    kind: 'warn',
    text:
      state && state.connected
        ? state.busy
          ? 'Another action is still running.'
          : 'Blocked: unsupported game version.'
        : 'Connect first.',
  };
  render();
}
function connect() {
  const host = (fields.get('host') ?? '').trim();
  if (state) store.set('host:' + state.app.platform, host);
  act('/api/connect' + (host ? `?host=${encodeURIComponent(host)}` : ''));
}

// ---------- menus: each returns {title, rows, desc?} ----------
// row: {label, val, cls, kind: 'sub'|'action'|'info'|'field'|'veh'|'log', desc, dis, run, ...}
const section = (label) => ({ kind: 'header', label });
// Section headings for the World cards, the way console menus group their rows (only cards listed here get a heading).
const SECTION_OF = {
  gta6_0103_motion_blur: 'Graphics',
  gta6_0103_lod_scale: 'Graphics',
  gta6_0103_frame_time: 'Performance',
  gta6_0103_frame_lock: 'Performance',
  gta6_0103_weather: 'World',
};

function menuMain() {
  const rows = [];
  const on = state.connected;
  rows.push(section('General'));
  rows.push({
    label: 'Connection',
    val: on ? 'Connected' : 'Not connected',
    cls: on ? 'on' : 'off',
    kind: 'sub',
    run: () => open('conn'),
    desc: on
      ? 'Connected to ps5debug and the game.'
      : 'Load ps5debug, start the game, then connect. Connecting only reads.',
  });
  const sp = state.cards.find((c) => c.type === 'vspawn');
  if (sp)
    rows.push({
      label: 'Vehicle Spawner',
      val: `${sp.nveh} ›`,
      kind: 'sub',
      run: () => open('spawn:' + sp.id),
      desc: sp.hint_en,
    });
  let cats = 0;
  for (const cat of CAT_ORDER) {
    const n = state.cards.filter((c) => c.cat === cat && c.type !== 'vspawn').length;
    if (!n) continue;
    if (!cats) rows.push(section('Categories'));
    cats++;
    rows.push({ label: cat, val: `${n} ›`, kind: 'sub', run: () => open('cat:' + cat), desc: `${cat} options.` });
  }
  rows.push(section('System'));
  rows.push({ label: 'Log', val: '›', kind: 'sub', run: () => open('log'), desc: 'What the menu did, step by step.' });
  return { title: 'Main Menu', rows };
}

function menuConn() {
  const on = state.connected,
    rows = [];
  const fw = state.dbg.fw ? `${Math.floor(state.dbg.fw / 100)}.${String(state.dbg.fw % 100).padStart(2, '0')}` : '';
  if (!on) {
    if (!fields.has('host')) fields.set('host', store.get('host:' + state.app.platform, state.host || ''));
    rows.push({
      kind: 'field',
      key: 'host',
      placeholder: '127.0.0.1',
      mode: 'decimal',
      go: 'Connect',
      run: connect,
      dis: !!state.busy,
      label: state.app.platform === 'ps5' ? 'ps5debug address' : 'PS5 IP address',
      desc:
        state.app.platform === 'ps5'
          ? 'ps5debug address. Leave 127.0.0.1 when the menu runs on the console.'
          : 'The IP address of your PS5.',
    });
  } else {
    rows.push({
      label: 'Disconnect',
      val: state.host,
      kind: 'action',
      dis: !!state.busy,
      run: () => act('/api/disconnect'),
      desc: 'Closes the ps5debug connection. The game keeps its current changes.',
    });
  }
  rows.push({
    label: 'Game',
    val: !on ? '—' : state.game.verified < 0 ? 'Unsupported version' : `${state.game.id} ${state.game.version}`,
    cls: on && state.game.verified < 0 ? 'off' : '',
    kind: 'info',
  });
  rows.push({
    label: 'Debugger',
    val: on ? (state.dbg.brand ? state.dbg.brand.replace(/ \[.*$/, '') : `ps5debug ${state.dbg.version}`) : '—',
    kind: 'info',
  });
  rows.push({ label: 'Firmware', val: on && fw ? fw : '—', kind: 'info' });
  rows.push({ label: 'Menu', val: `${state.app.version} · ${state.app.platform}`, kind: 'info' });
  return { title: 'Connection', rows, desc: NOTE };
}

function cardRow(c) {
  const st = stateText(c),
    opts = visibleOpts(c),
    ok = canAct();
  const id = encodeURIComponent(c.id);
  if (c.type === 'check') {
    return {
      label: c.name,
      val: st || 'OFF',
      cls: valClass(st || 'OFF'),
      kind: 'action',
      dis: !ok,
      desc: c.hint_en,
      run: () => act(c.status === 'on' ? `/api/off?id=${id}` : `/api/apply?id=${id}`),
    };
  }
  if (!c.input && opts.length === 1) {
    return {
      label: c.name,
      val: st || optName(opts[0]),
      kind: 'action',
      dis: !ok,
      desc: c.hint_en,
      run: () => act(`/api/apply?id=${id}&opt=${opts[0].k}`),
    };
  }
  return {
    label: c.name,
    val: (st ? st + ' ' : '') + '›',
    cls: valClass(st),
    kind: 'sub',
    desc: c.hint_en,
    run: () => open('card:' + c.id),
  };
}

function menuCat(cat) {
  const rows = [];
  let sec = '';
  for (const c of state.cards.filter((x) => x.cat === cat && x.type !== 'vspawn')) {
    const s = SECTION_OF[c.id] || '';
    if (s && s !== sec) rows.push(section(s));
    sec = s;
    rows.push(
      c.type === 'pspawn'
        ? { label: 'Ped Models', val: `${c.nveh} ›`, kind: 'sub', run: () => open('spawn:' + c.id), desc: c.hint_en }
        : cardRow(c),
    );
  }
  return { title: cat, rows };
}

function menuCard(cid) {
  const c = state.cards.find((x) => x.id === cid);
  if (!c) return { title: '?', rows: [] };
  const rows = [],
    ok = canAct(),
    id = encodeURIComponent(c.id);
  if (c.input) {
    const isTime = c.input.kind === 'time',
      key = 'in:' + c.id;
    if (!fields.has(key)) fields.set(key, isTime ? '12:00' : String(c.input.def));
    rows.push({
      kind: 'field',
      key,
      label: c.name,
      mode: isTime ? 'numeric' : 'decimal',
      go: 'Apply',
      dis: !ok,
      desc: c.hint_en,
      run: () => {
        const raw = fields.get(key) ?? '';
        let v;
        if (isTime) {
          const m = /^\s*(\d{1,2}):(\d{1,2})\s*$/.exec(raw);
          if (!m || +m[1] > 23 || +m[2] > 59) {
            note = { kind: 'warn', text: 'Time must look like 08:30.' };
            return render();
          }
          v = +m[1] * 60 + +m[2];
        } else {
          v = Number(raw.replace(/,/g, ''));
          if (!raw.trim() || !Number.isFinite(v)) {
            note = { kind: 'warn', text: 'Type a number.' };
            return render();
          }
        }
        act(`/api/apply?id=${id}&opt=${c.inopt ?? 0}&value=${v}`);
      },
    });
  }
  const searchKey = 'options:' + c.id;
  const query = c.searchable ? (fields.get(searchKey) ?? '').trim().toLowerCase() : '';
  if (c.searchable)
    rows.push({
      kind: 'field',
      key: searchKey,
      label: 'Search weapons',
      placeholder: 'Search weapons',
      type: 'search',
      filter: true,
      desc: 'Filter by weapon name, item name or group.',
    });
  let matches = 0;
  for (const o of visibleOpts(c)) {
    if (query && ![optName(o), o.item || '', o.group || ''].some((v) => v.toLowerCase().includes(query))) continue;
    matches++;
    const sel = state.connected && c.sel === o.k;
    rows.push({
      label: optName(o),
      val: c.searchable ? o.group || '' : sel ? '●' : '',
      cls: sel ? 'mark' : '',
      kind: 'action',
      dis: !ok,
      desc: c.hint_en,
      run: () => act(`/api/apply?id=${id}&opt=${o.k}`),
    });
  }
  if (c.searchable && !matches) rows.push({ kind: 'info', label: 'No weapons match.', val: '' });
  const st = stateText(c);
  return { title: c.name + (st ? ` · ${st}` : ''), rows };
}

function menuSpawn(cid) {
  const c = state.cards.find((x) => x.id === cid);
  const ped = c && c.type === 'pspawn',
    key = 'q:' + cid;
  const q = (fields.get(key) ?? '').trim().toLowerCase();
  const rows = [
    {
      kind: 'field',
      key,
      label: 'Search',
      placeholder: ped ? 'Search people and animals' : 'Search vehicles',
      type: 'search',
      filter: true,
      desc: 'Type to filter the list.',
    },
  ];
  const restore = ped && state.cards.find((x) => x.id === 'gta6_ped_restore');
  if (restore) rows.push(cardRow(restore));
  const mine = vehicles.filter(
    (v) =>
      v.card === cid &&
      (!q || vehName(v).toLowerCase().includes(q) || v.model.includes(q) || (v.group || '').toLowerCase().includes(q)),
  );
  for (const v of mine)
    rows.push({
      kind: 'veh',
      label: vehName(v),
      val: ped ? v.group || '' : v.display ? v.model : '',
      hash: v.hash,
      picked: v.hash === getPicked(cid),
      desc: ped ? `${v.model} · ${PED_NOTE}` : c ? c.hint_en : '',
      run: () => {
        setPicked(cid, v.hash);
        note = null;
        render();
      },
    });
  if (!mine.length) rows.push({ kind: 'info', label: 'Nothing matches.', val: '' });
  return { title: ped ? 'Ped Models' : 'Vehicle Spawner', rows, spawn: cid };
}

function menuLog() {
  return { title: 'Log', rows: [{ kind: 'log' }], desc: 'Newest lines are at the bottom.' };
}

function menuLang() {
  return {
    title: 'Language',
    rows: LANGS.map((l) => ({
      label: l.name,
      val: l.code === lang ? '●' : '',
      cls: l.code === lang ? 'mark' : '',
      kind: 'action',
      desc: 'Interface language.',
      run: () => {
        setLang(l.code);
        back();
      },
    })),
  };
}

function currentMenu() {
  const id = stack[stack.length - 1];
  if (id === 'main') return menuMain();
  if (id === 'conn') return menuConn();
  if (id === 'log') return menuLog();
  if (id === 'lang') return menuLang();
  if (id.startsWith('cat:')) return menuCat(id.slice(4));
  if (id.startsWith('card:')) return menuCard(id.slice(5));
  if (id.startsWith('spawn:')) return menuSpawn(id.slice(6));
  return menuMain();
}

// ---------- category tabs (GTA VI settings style strip) ----------
// Guarded: a page without the #tabs element (e.g. the DOM stand-in used by tests) simply skips it.
let tabsKey = '';
function tabTargets() {
  const list = [['main', 'Main']];
  for (const cat of CAT_ORDER) {
    if (state && state.cards.some((c) => c.cat === cat && c.type !== 'vspawn')) list.push(['cat:' + cat, cat]);
  }
  return list;
}
function tabKey(id) {
  if (!state || id === 'main' || id === 'conn' || id === 'log') return 'main';
  if (id.startsWith('cat:')) return id;
  if (id.startsWith('card:')) {
    const c = state.cards.find((x) => x.id === id.slice(5));
    return c ? 'cat:' + c.cat : 'main';
  }
  if (id.startsWith('spawn:')) {
    const c = state.cards.find((x) => x.id === id.slice(6));
    return c ? 'cat:' + c.cat : 'main';
  }
  return 'main';
}
function syncTabs(id) {
  const track = $('tab-track');
  if (!track || !state) return;
  const tabs = tabTargets(),
    key = tabKey(id),
    sig = tabs.map((t) => t[0]).join('|');
  if (sig !== tabsKey) {
    track.replaceChildren(
      ...tabs.map(([k, label]) =>
        el('button', {
          class: 'tab',
          type: 'button',
          text: label,
          'data-k': k,
          onclick: () => {
            const at = stack.indexOf(k);
            if (at >= 0) stack = stack.slice(0, at + 1);
            else {
              stack = ['main'];
              if (k !== 'main') stack.push(k);
            }
            note = null;
            render();
          },
        }),
      ),
    );
    tabsKey = sig;
  }
  for (const b of [...track.children]) b.className = 'tab' + (b.dataset.k === key ? ' active' : '');
}

// ---------- row icons (console-menu style) ----------
const ICONS = {
  Connection: '🔗',
  'Vehicle Spawner': '🚗',
  Vehicle: '🚗',
  Player: '👤',
  Weapons: '🔫',
  World: '🌍',
  Money: '💰',
  Log: '📋',
  Health: '❤️',
  'Wanted level': '⭐',
  'Ped Models': '🧍',
  'Invincible + stamina': '🛡️',
  'Disable motion blur': '💨',
  'LOD scale': '👁️',
  'Weather (XOM-safe)': '☁️',
  'Frame time target (Experimental)': '⏱️',
  'Frame lock (refresh pacing)': '🔒',
  'Cash (wallet)': '💵',
  'Home stash': '🏠',
  'Give weapon': '🎯',
  'Freeze time': '⏸️',
  'Set time': '🕒',
  'Clock speed': '⏩',
  Search: '🔍',
  'Search weapons': '🔍',
  Game: '🎮',
  Debugger: '🛠️',
  Firmware: '⚙️',
  Menu: '📱',
  Disconnect: '⏏️',
};
const iconFor = (r) => (r.kind === 'header' ? '' : ICONS[r.label] || (r.kind === 'info' ? '•' : '▸'));

// ---------- draw ----------
const selectable = (r) => r.kind !== 'info' && r.kind !== 'log' && r.kind !== 'header';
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
  if (r.kind === 'field') {
    const inp = $('list').querySelector(`[data-i="${i}"] input`);
    if (inp) inp.focus();
    return render();
  }
  if (r.dis) return need();
  r.run();
}

// Text-box rows are kept as the same DOM nodes across redraws (keyed by menu + field key): recreating an
// input while someone types in it loses characters, focus and the on-screen keyboard.
function fieldRow(id, r, i) {
  const list = $('list');
  const k = id + '|' + r.key;
  let row = [...list.children].find((n) => n.dataset && n.dataset.fk === k);
  if (!row) {
    const inp = el('input', {
      type: r.type || 'text',
      inputmode: r.mode || 'text',
      autocomplete: 'off',
      spellcheck: 'false',
      placeholder: t(r.placeholder || ''),
      'aria-label': t(r.label),
      'data-key': r.key,
    });
    inp.value = fields.get(r.key) ?? '';
    row = el('div', { class: 'row field', 'data-fk': k }, inp);
    inp.addEventListener('input', () => {
      fields.set(row._r.key, inp.value);
      if (row._r.filter) cursor.set(id, +row.dataset.i);
      render();
    });
    inp.addEventListener('focus', () => {
      if (cursor.get(id) !== +row.dataset.i) {
        cursor.set(id, +row.dataset.i);
        render();
      }
    });
    inp.addEventListener('keydown', (e) => {
      if (e.key === 'Enter' && row._r.run) {
        e.preventDefault();
        row._r.dis ? need() : row._r.run();
      }
    });
    if (r.go) row.append(el('button', { class: 'go', type: 'button', text: t(r.go), onclick: () => row._r.run() }));
  }
  row._r = r;
  row.dataset.i = i;
  const go = row.querySelector('.go');
  if (go) go.disabled = !!r.dis;
  return row;
}

function drawRows(id, cur) {
  const list = $('list');
  const want = items.map((r, i) => {
    if (r.kind === 'log') return el('pre', { class: 'logtext', text: logText || 'Nothing yet.' });
    if (r.kind === 'field') return fieldRow(id, r, i);
    if (r.kind === 'header') return el('div', { class: 'sec', text: t(r.label) });
    const row = el(
      r.kind === 'info' ? 'div' : 'button',
      {
        class:
          'row' +
          (r.kind === 'info' ? ' info' : '') +
          (i === cur ? ' cur' : '') +
          (r.dis || r.dis2 ? ' dis' : '') +
          (r.picked ? ' picked' : ''),
        type: r.kind === 'info' ? null : 'button',
        role: 'option',
        'aria-selected': String(i === cur),
        'aria-disabled': r.dis ? 'true' : null,
        tabindex: '-1',
        'data-i': i,
      },
      el('span', { class: 'ico', text: iconFor(r), 'aria-hidden': 'true' }),
      el('span', { class: 'label', text: t(r.label) }),
      el('span', { class: 'val ' + (r.cls || ''), text: tval(r.val || '') }),
    );
    if (r.kind !== 'info') row.addEventListener('click', () => activate(i));
    return row;
  });
  const keep = new Set(want);
  const top = list.scrollTop;
  for (const n of [...list.children]) if (!keep.has(n)) n.remove();
  want.forEach((n, i) => {
    if (list.children[i] !== n) list.insertBefore(n, list.children[i] || null);
  }); // kept nodes that are already in place are not touched
  list.scrollTop = top;
}

function drawSpawnBar(cid) {
  const box = $('action');
  const sp = state.spawn;
  const card = state.cards.find((x) => x.id === cid);
  const ped = card && card.type === 'pspawn';
  const picked = getPicked(cid);
  const v = vehicles.find((x) => x.hash === picked && x.card === cid);
  const mine = sp.id === cid,
    running = mine && sp.phase !== 'idle';
  const verb = ped ? 'Spawn & become' : 'Spawn';
  const btn = el('button', {
    class: 'spawn-btn',
    type: 'button',
    id: 'spawn',
    disabled: !canAct() || !v || running,
    text: running
      ? ped
        ? t('Working…')
        : t('Spawning…')
      : v
        ? `${t(verb)} ${vehName(v)}`
        : ped
          ? t('Pick a model')
          : t('Pick a vehicle'),
  });
  btn.addEventListener('click', () => {
    if (!v) return;
    btn.disabled = true; // no second request while this one is on its way
    act(`/api/spawn?id=${encodeURIComponent(cid)}&hash=${picked}${ped ? '&opts=1' : ''}`, false); // a spawn shows its progress: do not wait for the end
  });
  box.replaceChildren(btn);
  if (running)
    box.append(
      el(
        'div',
        { class: 'bar' },
        el('i', { style: `width:${Math.min(100, sp.timeout ? (sp.ms / sp.timeout) * 100 : 0)}%` }),
      ),
    );
  box.hidden = false;
  // the result gets its own line under the button, so the row description below stays readable
  let res = null;
  if (running)
    res = {
      kind: '',
      text: `${ped && sp.phase === 'spawning' ? t('Creating') : t(PHASE[sp.phase] || '')}: ${sp.display}${sp.phase === 'loading' ? ` · ${(sp.ms / 1000).toFixed(1)} s` : ''}`,
    };
  else if (mine && sp.result !== 'none') {
    const kind =
      sp.result === 'ok'
        ? 'ok'
        : ['unconfirmed', 'floating', 'timeout', 'not_in_game', 'not_picked_up'].includes(sp.result)
          ? 'warn'
          : 'bad';
    const table = ped ? { ...RESULT, ...PED_RESULT } : RESULT;
    res = { kind, text: (table[sp.result] || table.error)(sp.display, Math.round((sp.timeout || 6000) / 1000)) };
  } else if (!state.connected) res = { kind: 'warn', text: t('Connect first.') };
  if (res)
    box.append(
      el('p', { class: 'result ' + res.kind, id: 'result', role: 'status', 'aria-live': 'polite', text: res.text }),
    );
}

function render() {
  const dot = $('dot');
  if (!state) {
    $('conn-text').textContent = reachable ? t('Loading…') : t('Menu not reachable');
    dot.className = 'dot' + (reachable ? '' : ' bad');
    return;
  }
  const on = !!state.connected,
    busy = !!state.busy || slow,
    bad = on && state.game.verified < 0;
  dot.className = 'dot' + (!reachable ? ' bad' : busy ? ' busy' : bad ? ' bad' : on ? ' on' : '');
  $('conn-text').textContent = !reachable
    ? t('Menu not reachable')
    : busy
      ? t('Working…')
      : bad
        ? t('Unsupported game version · everything is blocked')
        : on
          ? t('Connected · game running')
          : t('Not connected');

  const id = stack[stack.length - 1];
  const menu = currentMenu();
  items = menu.rows;
  const cur = clampCursor(id);
  $('title').textContent = ttitle(menu.title);
  $('back').hidden = stack.length < 2;
  const total = items.filter(selectable).length,
    pos = items.slice(0, cur + 1).filter(selectable).length;
  $('count').textContent = total && id !== 'log' ? `${pos} / ${total}` : '';
  syncTabs(id);

  const sig =
    id +
    '|' +
    cur +
    '|' +
    (id === 'log'
      ? logText.length
      : items
          .map((r) => [r.kind, r.label, r.val, r.cls, r.dis || r.dis2 ? 1 : 0, r.picked ? 1 : 0].join('~'))
          .join('|'));
  if (sig !== drawn) {
    const sameMenu = drawn.split('|')[0] === id;
    drawRows(id, cur);
    drawn = sig;
    const list = $('list');
    if (!sameMenu) list.scrollTop = id === 'log' ? list.scrollHeight : 0;
    const row = list.querySelector('.row.cur');
    if (row && sameMenu && lastInput === 'key') row.scrollIntoView({ block: 'nearest' });
  }

  if (menu.spawn) drawSpawnBar(menu.spawn);
  else $('action').hidden = true;
  const r = items[cur];
  const desc = $('desc');
  const show = note || { kind: '', text: (r && r.desc) || menu.desc || NOTE };
  desc.className = 'desc ' + (show.kind || '');
  desc.textContent = t(show.text);
}

// ---------- keyboard ----------
let lastInput = 'touch';
document.addEventListener('keydown', (e) => {
  const typing = e.target.tagName === 'INPUT';
  const id = stack[stack.length - 1];
  const move = (d) => {
    let i = cursor.get(id) ?? 0;
    for (let n = 0; n < items.length; n++) {
      i = (i + d + items.length) % items.length;
      if (selectable(items[i])) break;
    }
    cursor.set(id, i);
    lastInput = 'key';
    if (typing) e.target.blur();
    render();
  };
  if (e.key === 'ArrowDown') {
    e.preventDefault();
    move(1);
  } else if (e.key === 'ArrowUp') {
    e.preventDefault();
    move(-1);
  } else if (typing) {
    if (e.key === 'Escape') e.target.blur();
  } else if (e.key === 'Enter' || e.key === 'ArrowRight') {
    e.preventDefault();
    lastInput = 'key';
    const r = items[cursor.get(id)];
    if (r && r.kind === 'veh') {
      r.run();
      const b = $('spawn');
      if (e.key === 'Enter' && b && !b.disabled) b.click();
    } else activate(cursor.get(id));
  } else if (e.key === 'Backspace' || e.key === 'Escape' || e.key === 'ArrowLeft') {
    e.preventDefault();
    back();
  }
});
document.addEventListener('pointerdown', () => {
  lastInput = 'touch';
});
$('back').addEventListener('click', back);

// ---------- polling ----------
// Idle: a look every 1.5 s (another phone may have changed something). Busy: a long poll that the server
// answers as soon as the state changes, so progress and the result appear without a polling delay.
let timer = null,
  polling = false;
function schedule() {
  clearTimeout(timer);
  if (!document.hidden) timer = setTimeout(poll, state && state.busy && reachable ? 0 : reachable ? 1500 : 3000);
}
async function poll() {
  if (polling) return;
  polling = true;
  clearTimeout(timer);
  try {
    const long = state && state.busy && reachable ? `&rev=${state.rev}&wait=8000` : '';
    const r = await api('GET', `/api/state?since=${seq}${long}`);
    if (!r.ok || !applyState(r.body)) throw new Error('state');
    if (!vehicles.length && state.cards.some((c) => c.type === 'vspawn')) {
      const v = await api('GET', '/api/vehicles');
      if (v.ok && Array.isArray(v.body)) vehicles = v.body;
    }
  } catch {
    reachable = false;
  }
  polling = false;
  render();
  schedule();
}
document.addEventListener('visibilitychange', () => {
  if (!document.hidden) poll();
});

// Theme switch: Vice sunset (default) / Leonida blue. The button only exists on the real page.
const themeBtn = $('theme');
function applyTheme(mode) {
  if (document.documentElement && document.documentElement.setAttribute) {
    document.documentElement.setAttribute('data-theme', mode === 'blue' ? 'blue' : 'sunset');
  }
  if (themeBtn) themeBtn.textContent = mode === 'blue' ? '☀' : '◐';
}
if (themeBtn) {
  let theme = store.get('theme', 'sunset');
  applyTheme(theme);
  themeBtn.addEventListener('click', () => {
    theme = theme === 'blue' ? 'sunset' : 'blue';
    store.set('theme', theme);
    applyTheme(theme);
  });
}

// Language picker button (opens the Language menu); the button only exists on the real page.
const langBtn = $('lang');
if (langBtn) langBtn.addEventListener('click', () => open('lang'));
applyLang();

// A service worker only registers on a secure origin (https or localhost). Over plain http on the
// console's IP the page still works; it just cannot be cached for offline start.
if ('serviceWorker' in navigator && window.isSecureContext) navigator.serviceWorker.register('/sw.js').catch(() => {});

render();
poll();
