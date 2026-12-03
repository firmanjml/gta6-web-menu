// The page script (web/app.js) run for real: against the real Linux build and the simulated console, in a
// small stand-in for the browser's DOM. It checks that the menu draws, that rows open submenus, and that a
// press reaches the game and shows its result. It does not check how the page looks.
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const { rig, sleep } = require('./rig.js');

// ---- just enough DOM for web/app.js ----
class Element {
  constructor(tag) {
    this.tagName = tag.toUpperCase();
    this.children = [];
    this.parent = null;
    this.dataset = {};
    this.attributes = {};
    this.listeners = {};
    this.className = '';
    this.text = '';
    this.hidden = false;
    this.disabled = false;
    this.value = '';
    this.scrollTop = 0;
    this.scrollHeight = 0;
  }
  get textContent() {
    return this.text + this.children.map((c) => c.textContent).join('');
  }
  set textContent(value) {
    for (const c of this.children) c.parent = null;
    this.children = [];
    this.text = String(value);
  }
  setAttribute(name, value) {
    if (name.startsWith('data-')) this.dataset[name.slice(5)] = String(value);
    else if (name === 'disabled') this.disabled = true;
    else if (name === 'hidden') this.hidden = true;
    else this.attributes[name] = String(value);
  }
  addEventListener(type, fn) {
    (this.listeners[type] ||= []).push(fn);
  }
  dispatch(type, event = {}) {
    for (const fn of this.listeners[type] || []) fn({ target: this, preventDefault() {}, ...event });
  }
  click() {
    if (!this.disabled) this.dispatch('click');
  }
  focus() {}
  blur() {}
  scrollIntoView() {}
  remove() {
    if (!this.parent) return;
    this.parent.children.splice(this.parent.children.indexOf(this), 1);
    this.parent = null;
  }
  insertBefore(node, ref) {
    node.remove();
    node.parent = this;
    const at = ref ? this.children.indexOf(ref) : -1;
    if (at < 0) this.children.push(node);
    else this.children.splice(at, 0, node);
    return node;
  }
  append(...nodes) {
    for (const n of nodes) this.insertBefore(n, null);
  }
  replaceChildren(...nodes) {
    this.textContent = '';
    this.append(...nodes);
  }
  // one compound selector: tag, .class and [data-x="y"] parts
  matches(compound) {
    const parts = compound.match(/^[a-z]+|\.[\w-]+|\[data-[\w-]+="[^"]*"\]/g) || [];
    return parts.every((p) => {
      if (p[0] === '.') return this.className.split(/\s+/).includes(p.slice(1));
      if (p[0] === '[') {
        const [, key, value] = /\[data-([\w-]+)="([^"]*)"\]/.exec(p);
        return this.dataset[key] === value;
      }
      return this.tagName === p.toUpperCase();
    });
  }
  descendants() {
    return this.children.flatMap((c) => [c, ...c.descendants()]);
  }
  querySelectorAll(selector) {
    const compounds = selector.trim().split(/\s+/);
    const last = compounds.pop();
    const under = (node, rest) => {
      if (!rest.length) return true;
      for (let p = node.parent; p; p = p.parent) if (p.matches(rest.at(-1))) return under(p, rest.slice(0, -1));
      return false;
    };
    return this.descendants().filter((n) => n.matches(last) && under(n, compounds));
  }
  querySelector(selector) {
    return this.querySelectorAll(selector)[0] || null;
  }
}

// loads the page against the menu program at url; returns what a test needs to drive it
function openPage(url) {
  const byId = {};
  const root = new Element('body');
  for (const id of ['back', 'title', 'count', 'list', 'action', 'desc', 'dot', 'conn-text']) {
    byId[id] = new Element(id === 'back' ? 'button' : 'div');
    root.append(byId[id]);
  }
  byId.back.hidden = true;
  const requests = [];
  const document = {
    hidden: false,
    getElementById: (id) => byId[id],
    createElement: (tag) => new Element(tag),
    addEventListener() {},
  };
  const context = vm.createContext({
    document,
    window: { isSecureContext: false },
    navigator: {},
    localStorage: { getItem: () => null, setItem() {} },
    fetch: (resource, options = {}) => {
      requests.push(`${options.method || 'GET'} ${resource}`);
      return fetch(url + resource, options);
    },
    setTimeout,
    clearTimeout,
    console,
  });
  vm.runInContext(fs.readFileSync(path.join(__dirname, '..', 'web', 'app.js'), 'utf8'), context);
  const rows = () => byId.list.children.filter((n) => n.className.split(' ').includes('row'));
  const label = (row) => (row.querySelector('.label') || row).textContent;
  return {
    byId,
    requests,
    labels: () => rows().map(label),
    row: (text) => rows().find((r) => label(r) === text),
    value: (text) =>
      rows()
        .find((r) => label(r) === text)
        .querySelector('.val').textContent,
    close: () => (document.hidden = true), // stops the page's polling
  };
}

async function until(what, check, timeout = 5000) {
  for (const t0 = Date.now(); !check(); await sleep(20)) {
    if (Date.now() - t0 > timeout) throw new Error(`timed out waiting for: ${what}`);
  }
}

test('the page: draws the menu, opens submenus, and a press reaches the game and shows its result', async () => {
  const r = await rig();
  await r.connect();
  const page = openPage(r.url);
  const { byId } = page;
  try {
    // main menu: Connection, the spawner shortcut, the groups, the log
    await until('the connected main menu', () => /Connected/.test(byId['conn-text'].textContent));
    assert.equal(byId.title.textContent, 'Main Menu');
    for (const name of ['Connection', 'Vehicle Spawner', 'Vehicle', 'Player', 'Weapons', 'World', 'Money', 'Log']) {
      assert.ok(page.labels().includes(name), name);
    }
    assert.equal(byId.back.hidden, true);

    // a group opens as a submenu with its cards
    page.row('Player').click();
    assert.equal(byId.title.textContent, 'Player');
    assert.equal(byId.back.hidden, false);
    for (const name of ['Health', 'Wanted level', 'Ped Models', 'Become a nearby ped']) {
      assert.ok(page.labels().includes(name), name);
    }

    // a card with options lists them; pressing one runs it and the answer to that press carries the result
    page.row('Wanted level').click();
    assert.equal(byId.title.textContent, 'Wanted level');
    assert.deepEqual(page.labels(), ['None', '★', '★★', '★★★', '★★★★', '★★★★★', '★★★★★★']);
    const before = r.mock.calls.length;
    page.row('★★★').click();
    await until('the wanted level call', () => r.mock.calls.length > before);
    const press = page.requests.find((q) => q.startsWith('POST /api/apply?id=gta6_wanted'));
    assert.match(press, /opt=3&wait=1&since=\d+$/);
    await until('the page to be idle again', () => /Connected/.test(byId['conn-text'].textContent));
    assert.doesNotMatch(byId.desc.className, /warn|bad/);

    // back goes up one level; the log shows what happened
    byId.back.click();
    assert.equal(byId.title.textContent, 'Player');
    byId.back.click();
    assert.equal(byId.title.textContent, 'Main Menu');
    page.row('Log').click();
    await until('the log to show the action', () => /Wanted level[\s\S]*Done\./.test(byId.list.textContent));

    // a toggle shows its state read from the game
    byId.back.click();
    page.row('World').click();
    assert.equal(page.value('Freeze time'), 'OFF');
    page.row('Freeze time').click();
    await until('the toggle to read ON', () => page.value('Freeze time') === 'ON');
  } finally {
    page.close();
    await r.stop();
  }
  assert.deepEqual(r.mock.errors, []);
});
