// GTA VI Live Remote: the page. It polls /api/state and sends button presses to /api/*.
// The server runs one job at a time, so the page only has to show what it reports.
'use strict';

const T = {
  en: {
    connect: 'Connect', disconnect: 'Disconnect', lang: 'عربي',
    notConnected: 'Not connected', connected: 'Connected · game running', working: 'Working…',
    unsupported: 'unsupported game version', offline: 'Remote not reachable',
    hostLabelPs5: 'ps5debug address (leave as is on the console)', hostLabelPc: 'PS5 IP address',
    connectHint: 'Load ps5debug first, start the game, then connect. Connecting only reads.',
    badVersion: 'This is not GTA VI PPSA38500 01.002.001. Every card is blocked.',
    all: 'All', on: 'On', off: 'Off', apply: 'Apply', readError: 'Read error', partial: 'Partial',
    cats: { Vehicle: 'Vehicle', Player: 'Player', World: 'World', Money: 'Money', Visual: 'Visual', Other: 'Other' },
    search: 'Search vehicles', noMatch: 'No vehicle matches.', spawn: 'Spawn', spawning: 'Spawning…',
    picked: 'Selected:', pickFirst: 'Pick a vehicle', timeBad: 'Time must look like 08:30', numBad: 'Type a number',
    busy: 'Another action is still running.', needConnect: 'Connect first.', failed: 'Request failed.',
    phase: { preparing: 'Preparing…', loading: 'Loading model…', spawning: 'Spawning…', releasing: 'Releasing the model request…' },
    result: {
      ok: (n) => `Spawned ${n} next to you.`,
      unconfirmed: (n) => `The spawn call for ${n} ran, but the game did not report a new vehicle. Look around you.`,
      timeout: (n, s) => `${n} did not load within ${s} s. Nothing was spawned and the request was released. Try again.`,
      unknown_model: (n) => `This game build has no model for ${n}.`,
      not_in_game: () => 'No player found. Load into story mode, then try again.',
      build_mismatch: () => 'Game build check failed. The spawner is blocked.',
      not_picked_up: () => 'The game did not run the call. Unpause or leave the menu, then try again.',
      error: () => 'The spawn failed. Open the log for details.',
      busy: () => 'A spawn is already running.',
    },
    log: 'Log',
    note: 'Story mode only. Use at your own risk and save often. Changes live in the game\'s memory and reset when the game restarts.',
    credits: 'Built on <a href="https://github.com/0xOthmanGTA/GTA6-Live-Mods">GTA VI Live Mods</a> by 0x6162 and <a href="https://github.com/insertwhatever/basic-menu-src">Basic Menu</a> by XeMo. Visual tweaks from ZiZc3\'s VI-Patch.',
  },
  ar: {
    connect: 'اتصال', disconnect: 'قطع الاتصال', lang: 'English',
    notConnected: 'غير متصل', connected: 'متصل · اللعبة شغّالة', working: 'جاري التنفيذ…',
    unsupported: 'نسخة اللعبة غير مدعومة', offline: 'ما قدرت أوصل للأداة',
    hostLabelPs5: 'عنوان ps5debug (خلّه مثل ما هو على الجهاز)', hostLabelPc: 'IP الجهاز',
    connectHint: 'شغّل ps5debug أول، وافتح اللعبة، وبعدها اتصل. الاتصال يقرأ بس.',
    badVersion: 'هذي مو GTA VI PPSA38500 01.002.001. كل البطاقات مقفلة.',
    all: 'الكل', on: 'تشغيل', off: 'إيقاف', apply: 'تطبيق', readError: 'خطأ قراءة', partial: 'جزئي',
    cats: { Vehicle: 'السيارة', Player: 'اللاعب', World: 'العالم', Money: 'الفلوس', Visual: 'الصورة', Other: 'أخرى' },
    search: 'دوّر على سيارة', noMatch: 'ما فيه سيارة بهذا الاسم.', spawn: 'استدعاء', spawning: 'جاري الاستدعاء…',
    picked: 'المختارة:', pickFirst: 'اختر سيارة', timeBad: 'الوقت لازم يكون مثل 08:30', numBad: 'اكتب رقم',
    busy: 'فيه عملية ثانية شغّالة.', needConnect: 'اتصل أول.', failed: 'الطلب ما نجح.',
    phase: { preparing: 'تجهيز…', loading: 'تحميل الموديل…', spawning: 'جاري الاستدعاء…', releasing: 'تحرير طلب الموديل…' },
    result: {
      ok: (n) => `طلعت ${n} جنبك.`,
      unconfirmed: (n) => `أمر استدعاء ${n} اشتغل، بس اللعبة ما سجّلت سيارة جديدة. شوف حولك.`,
      timeout: (n, s) => `${n} ما تحمّلت خلال ${s} ثانية. ما طلع شي وتم تحرير الطلب. جرّب مرة ثانية.`,
      unknown_model: (n) => `هذي النسخة من اللعبة ما فيها موديل ${n}.`,
      not_in_game: () => 'ما لقيت اللاعب. ادخل القصة أول وجرّب مرة ثانية.',
      build_mismatch: () => 'فحص نسخة اللعبة فشل. الاستدعاء مقفل.',
      not_picked_up: () => 'اللعبة ما نفّذت الأمر. شيل الإيقاف المؤقت أو اطلع من القائمة وجرّب.',
      error: () => 'الاستدعاء فشل. افتح السجل للتفاصيل.',
      busy: () => 'فيه استدعاء شغّال.',
    },
    log: 'السجل',
    note: 'للقصة بس. الاستخدام على مسؤوليتك، واحفظ كثير. التعديلات في ذاكرة اللعبة وتروح لما تعيد تشغيلها.',
    credits: 'مبني على <a href="https://github.com/0xOthmanGTA/GTA6-Live-Mods">GTA VI Live Mods</a> من 0x6162 و<a href="https://github.com/insertwhatever/basic-menu-src">Basic Menu</a> من XeMo. تعديلات الصورة من VI-Patch حق ZiZc3.',
  },
};

const CAT_ORDER = ['Vehicle', 'Player', 'World', 'Money', 'Visual', 'Other'];
const $ = (id) => document.getElementById(id);
const store = {
  get(k, d) { try { return localStorage.getItem(k) ?? d; } catch { return d; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch { /* private mode */ } },
};

let lang = store.get('lang', (navigator.language || 'en').startsWith('ar') ? 'ar' : 'en');
let t = T[lang];
let state = null;          // last /api/state
let reachable = true;
let seq = 0;               // last log line received
let cat = store.get('cat', 'all');
let vehicles = [];
let picked = store.get('vehicle', '');
let built = '';            // signature of the card structure currently in the DOM
let note = null;           // {id, text} short message shown on one card (validation, busy)
const ui = new Map();      // card id -> elements to update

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
async function act(path, cardId) {
  if (sending) return;
  sending = true;
  note = null;
  try {
    const r = await api('POST', path);
    if (!r.ok) {
      const err = r.body && r.body.error;
      note = { id: cardId, text: err === 'busy' ? t.busy : err === 'not_connected' ? t.needConnect : t.failed };
    }
  } catch {
    note = { id: cardId, text: t.offline };
  }
  sending = false;
  await poll(true);
}

const cardName = (c) => (lang === 'ar' && c.name_ar) || c.name;
const cardHint = (c) => (lang === 'ar' ? c.hint_ar : c.hint_en) || '';
const optName = (o) => (lang === 'ar' ? o.name_ar : o.name_en) || o.name;
const vehName = (v) => v.display || v.model;

function stateText(c) {
  if (c.status === 'nc') return '';
  if (c.status === 'err') return t.readError;
  if (c.status === 'partial') return t.partial;
  if (c.type === 'check') return c.status === 'on' ? t.on : t.off;
  if (c.type === 'invitem' || c.type === 'value') return c.status === 'on' ? c.text : '';
  if (c.type === 'ncall') {
    if (c.text && c.status === 'on') return c.text;
    if (c.onoff && c.status === 'on') return t.on;
    if (c.onoff && c.status === 'off') return t.off;
  }
  if ((c.type === 'ncall' || c.type === 'list') && c.cur >= 0 && c.opts && c.opts[c.cur]) return optName(c.opts[c.cur]);
  return '';
}

// ---------- build (once per structure / language) ----------
function buildCard(c) {
  const refs = { card: null, state: null, btns: [], note: null };
  const head = el('div', { class: 'card-head' }, el('h2', { text: cardName(c) }), refs.state = el('span', { class: 'state' }));
  const card = refs.card = el('article', { class: 'card', 'data-cat': c.cat }, head);
  if (cardHint(c)) card.append(el('p', { class: 'desc', text: cardHint(c) }));

  if (c.type === 'vspawn') { buildSpawner(c, card, refs); ui.set(c.id, refs); return card; }

  if (c.input) {
    const isTime = c.input.kind === 'time';
    const inp = el('input', { inputmode: isTime ? 'numeric' : 'decimal', autocomplete: 'off', 'aria-label': cardName(c), value: isTime ? '12:00' : String(c.input.def) });
    const go = () => {
      let v;
      if (isTime) {
        const m = /^\s*(\d{1,2}):(\d{1,2})\s*$/.exec(inp.value);
        if (!m || +m[1] > 23 || +m[2] > 59) { note = { id: c.id, text: t.timeBad }; return render(); }
        v = +m[1] * 60 + +m[2];
      } else {
        v = Number(inp.value.replace(/,/g, ''));
        if (!inp.value.trim() || !Number.isFinite(v)) { note = { id: c.id, text: t.numBad }; return render(); }
      }
      act(`/api/apply?id=${encodeURIComponent(c.id)}&opt=${c.inopt ?? 0}&value=${v}`, c.id);
    };
    inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') go(); });
    const b = el('button', { class: 'btn', type: 'button', text: t.apply, onclick: go });
    refs.btns.push({ b, k: -2 });
    card.append(el('div', { class: 'input-row' }, inp, b));
  }
  const row = el('div', { class: 'btns' });
  if (c.type === 'check') {
    const on = el('button', { class: 'btn', type: 'button', text: t.on, onclick: () => act(`/api/apply?id=${encodeURIComponent(c.id)}`, c.id) });
    const off = el('button', { class: 'btn', type: 'button', text: t.off, onclick: () => act(`/api/off?id=${encodeURIComponent(c.id)}`, c.id) });
    refs.btns.push({ b: on, k: 'on' }, { b: off, k: 'off' });
    row.append(on, off);
  } else if (c.opts) {
    for (const o of c.opts) {
      if (o.hidden) continue;
      const b = el('button', { class: 'btn', type: 'button', text: optName(o), onclick: () => act(`/api/apply?id=${encodeURIComponent(c.id)}&opt=${o.k}`, c.id) });
      refs.btns.push({ b, k: o.k });
      row.append(b);
    }
  }
  if (row.children.length) card.append(row);
  card.append(refs.note = el('p', { class: 'hint', hidden: true, role: 'status' }));
  ui.set(c.id, refs);
  return card;
}

function buildSpawner(c, card, refs) {
  card.classList.add('wide');
  const list = el('div', { class: 'veh-list', role: 'listbox', 'aria-label': cardName(c), tabindex: '-1' });
  const search = el('input', { class: 'veh-search', type: 'search', placeholder: t.search, 'aria-label': t.search, autocomplete: 'off', spellcheck: 'false' });
  const pickedEl = el('span', { class: 'picked' });
  const spawnBtn = el('button', { class: 'btn primary', type: 'button', text: t.spawn });
  const result = el('div', { class: 'result', role: 'status', 'aria-live': 'polite', hidden: true });
  const fill = () => {
    const q = search.value.trim().toLowerCase();
    const mine = vehicles.filter((v) => v.card === c.id && (!q || vehName(v).toLowerCase().includes(q) || v.model.includes(q)));
    list.replaceChildren();
    if (!mine.length) list.append(el('p', { class: 'veh-empty', text: t.noMatch }));
    for (const v of mine) {
      const item = el('button', { class: 'veh-item', type: 'button', role: 'option', 'aria-selected': String(v.hash === picked), 'data-hash': v.hash },
        el('span', { text: vehName(v) }), v.display ? el('small', { text: v.model }) : null);
      item.addEventListener('click', () => {
        picked = v.hash; store.set('vehicle', picked);
        for (const n of list.querySelectorAll('[aria-selected="true"]')) n.setAttribute('aria-selected', 'false');
        item.setAttribute('aria-selected', 'true');
        render();
      });
      list.append(item);
    }
  };
  search.addEventListener('input', fill);
  spawnBtn.addEventListener('click', () => {
    if (!picked) return;
    spawnBtn.disabled = true;                 // no second request while this one is on its way
    act(`/api/spawn?id=${encodeURIComponent(c.id)}&hash=${picked}`, c.id);
  });
  card.append(search, list, el('div', { class: 'spawn-row' }, spawnBtn, pickedEl), result);
  Object.assign(refs, { spawn: { list, fill, pickedEl, spawnBtn, result } });
  fill();
  const sel = list.querySelector('[aria-selected="true"]');
  if (sel) requestAnimationFrame(() => { list.scrollTop = sel.offsetTop - list.clientHeight / 2; });
}

function buildAll() {
  ui.clear();
  // by category, the spawner first inside its category; otherwise the order of the definitions
  const rank = (c) => CAT_ORDER.indexOf(c.cat) * 2 + (c.type === 'vspawn' ? 0 : 1);
  const cards = state.cards.slice().sort((a, b) => rank(a) - rank(b));
  $('cards').replaceChildren(...cards.map(buildCard));
  const cats = ['all', ...CAT_ORDER.filter((k) => cards.some((c) => c.cat === k))];
  if (!cats.includes(cat)) cat = 'all';
  $('cats').replaceChildren(...cats.map((k) => el('button', {
    class: 'chip', type: 'button', 'aria-pressed': String(k === cat), text: k === 'all' ? t.all : (t.cats[k] || k),
    onclick: () => { cat = k; store.set('cat', k); render(); },
  })));
}

// ---------- update ----------
function renderSpawner(c, refs, canAct) {
  const s = refs.spawn; const sp = state.spawn;
  const v = vehicles.find((x) => x.hash === picked && x.card === c.id);
  s.pickedEl.replaceChildren();
  if (v) s.pickedEl.append(t.picked + ' ', el('b', { text: vehName(v) }));
  else s.pickedEl.textContent = t.pickFirst;
  const mine = sp.id === c.id;
  const running = mine && sp.phase !== 'idle';
  s.spawnBtn.disabled = !canAct || !v || running;
  s.spawnBtn.textContent = running ? t.spawning : t.spawn;
  s.result.className = 'result';
  if (note && note.id === c.id) {
    s.result.hidden = false; s.result.classList.add('warn'); s.result.textContent = note.text;
  } else if (running) {
    s.result.hidden = false;
    const secs = (sp.ms / 1000).toFixed(1);
    s.result.replaceChildren(el('span', { text: `${t.phase[sp.phase] || ''} ${sp.display}${sp.phase === 'loading' ? ` · ${secs} s` : ''}` }),
      el('div', { class: 'bar' }, el('i', { style: `width:${Math.min(100, sp.timeout ? (sp.ms / sp.timeout) * 100 : 0)}%` })));
  } else if (mine && sp.result !== 'none') {
    const f = t.result[sp.result] || t.result.error;
    s.result.hidden = false;
    s.result.classList.add(sp.result === 'ok' ? 'ok' : sp.result === 'unconfirmed' || sp.result === 'timeout' || sp.result === 'not_in_game' || sp.result === 'not_picked_up' ? 'warn' : 'bad');
    s.result.textContent = f(sp.display, Math.round((sp.timeout || 6000) / 1000));
  } else s.result.hidden = true;
}

function render() {
  t = T[lang];
  document.documentElement.lang = lang;
  document.documentElement.dir = lang === 'ar' ? 'rtl' : 'ltr';
  $('btn-lang').textContent = t.lang;
  $('log-title').textContent = t.log;
  $('foot-note').textContent = t.note;
  $('credits').innerHTML = t.credits;   // fixed strings from T above, never data
  $('connect-hint').textContent = t.connectHint;

  const dot = $('dot');
  if (!state) { $('conn-text').textContent = reachable ? '…' : t.offline; dot.className = 'dot' + (reachable ? '' : ' bad'); return; }
  const on = !!state.connected, busy = !!state.busy, bad = on && state.game.verified < 0;
  dot.className = 'dot' + (!reachable ? ' bad' : busy ? ' busy' : on ? ' on' : '');
  let line = !reachable ? t.offline : busy ? t.working : on ? t.connected : t.notConnected;
  if (on && !busy && reachable) {
    if (bad) line += ' · ' + t.unsupported;
    else if (state.dbg.fw) line += ` · FW ${Math.floor(state.dbg.fw / 100)}.${String(state.dbg.fw % 100).padStart(2, '0')}`;
  }
  $('conn-text').textContent = line;
  $('btn-conn').textContent = on ? t.disconnect : t.connect;
  $('btn-conn').disabled = busy;
  $('btn-connect2').textContent = t.connect;
  $('btn-connect2').disabled = busy;
  $('connect-panel').hidden = on;
  $('host-label').textContent = state.app.platform === 'ps5' ? t.hostLabelPs5 : t.hostLabelPc;
  const host = $('host');
  if (!host.value && document.activeElement !== host) host.value = store.get('host:' + state.app.platform, state.host || '');
  $('banner').hidden = !bad;
  $('banner').textContent = t.badVersion;

  const sig = lang + '|' + vehicles.length + '|' + state.cards.map((c) => c.id).join(',');
  if (sig !== built) { buildAll(); built = sig; }

  const canAct = on && !busy && !bad && reachable;
  for (const c of state.cards) {
    const refs = ui.get(c.id);
    if (!refs) continue;
    refs.card.hidden = cat !== 'all' && c.cat !== cat;
    const st = stateText(c);
    refs.state.textContent = st;
    refs.state.classList.toggle('on', c.status === 'on' && !!c.onoff);
    for (const { b, k } of refs.btns) {
      b.disabled = !canAct;
      const sel = k === 'on' ? c.status === 'on' : k === 'off' ? c.status === 'off' : k >= 0 && c.sel === k;
      b.classList.toggle('sel', on && sel);
      if (k !== -2) b.setAttribute('aria-pressed', String(on && sel));
    }
    if (refs.note) { const mine = note && note.id === c.id; refs.note.hidden = !mine; refs.note.textContent = mine ? note.text : ''; }
    if (refs.spawn) renderSpawner(c, refs, canAct);
  }
  for (const chip of $('cats').children) chip.setAttribute('aria-pressed', String(chip.textContent === (cat === 'all' ? t.all : (t.cats[cat] || cat))));
}

// ---------- polling ----------
let timer = null, polling = false;
async function poll(now) {
  if (polling) return;
  polling = true;
  clearTimeout(timer);
  try {
    const r = await api('GET', `/api/state?since=${seq}`);
    if (!r.ok || !r.body) throw new Error('state');
    if (r.body.seq < seq) { seq = 0; $('log').textContent = ''; }   // the remote was restarted
    state = r.body; reachable = true;
    if (state.log.length) {
      const log = $('log');
      const atEnd = log.scrollTop + log.clientHeight >= log.scrollHeight - 8;
      log.append(state.log.map((l) => l.t).join('\n') + '\n');
      if (log.textContent.length > 60000) log.textContent = log.textContent.slice(-40000);
      if (atEnd) log.scrollTop = log.scrollHeight;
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
  void now;
}

function connect() {
  const host = $('host').value.trim();
  if (state) store.set('host:' + state.app.platform, host);
  act('/api/connect' + (host ? `?host=${encodeURIComponent(host)}` : ''), null);
}
$('btn-conn').addEventListener('click', () => (state && state.connected ? act('/api/disconnect', null) : connect()));
$('btn-connect2').addEventListener('click', connect);
$('host').addEventListener('keydown', (e) => { if (e.key === 'Enter') connect(); });
$('btn-lang').addEventListener('click', () => { lang = lang === 'ar' ? 'en' : 'ar'; store.set('lang', lang); render(); });
document.addEventListener('visibilitychange', () => { if (!document.hidden) poll(true); });

// A service worker only registers on a secure origin (https or localhost). Over plain http on the
// console's IP the page still works; it just cannot be cached for offline start.
if ('serviceWorker' in navigator && window.isSecureContext) navigator.serviceWorker.register('/sw.js').catch(() => {});

render();
poll(true);
