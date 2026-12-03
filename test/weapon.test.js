// End-to-end tests: give weapon.
// The real Linux build (dist/gta6-web-menu) talks to the simulated console (test/mock_ps5.js) over the ps5debug
// protocol and is driven through the HTTP API the page uses. See test/rig.js. Run with: make test
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { rig } = require('./rig.js');
const { A } = require('./mock_ps5.js');

test('weapon menu: 99 searchable choices; one selected item request runs on script thread and preserves scratch', async () => {
  const r = await rig();
  const initial = await r.connect();
  const card = initial.cards.find((c) => c.id === 'gta6_give_weapon');
  assert.equal(card.cat, 'Weapons');
  assert.equal(card.name, 'Give weapon');
  assert.equal(card.searchable, 1);
  assert.equal(card.opts.length, 99);
  assert.ok(card.opts.every((o) => /^(weapon_|WEAPONSPEC_)/.test(o.item) && o.group));
  const option = card.opts.find((o) => o.item === 'weapon_pistol_military');
  const pad = r.mock.u64(A.got),
    scratch = Buffer.from('ab'.repeat(48), 'hex');
  r.mock.write(A.mailbox + 0x90n, scratch);
  await r.post(`/api/apply?id=gta6_give_weapon&opt=${option.k}&value=999999999`);
  const done = await r.idle();
  assert.deepEqual(r.mock.calls, [
    { fn: 'GiveWeaponItem', item: 0x6b1fa28f, spec: 0x362c337e, tag: 0x066532dd, thread: 'script' },
  ]);
  assert.equal(done.cards.find((c) => c.id === card.id).text, 'Request accepted');
  assert.ok(done.log.some((l) => /Possession\/equipping is not verified/.test(l.t)));
  assert.ok(done.log.some((l) => /inventory C0000003: local transaction route/.test(l.t)));
  assert.ok(r.mock.read(A.mailbox + 0x90n, 48).equals(scratch));
  assert.equal(r.mock.u64(A.got), pad);
  assert.equal((await r.post('/api/apply?id=gta6_give_weapon&opt=999')).status, 400);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('weapon menu: selected heavy weapons, launcher and SMG use verified action keys instead of spec hashes', async () => {
  const r = await rig();
  const initial = await r.connect();
  const card = initial.cards.find((c) => c.id === 'gta6_give_weapon');
  for (const [name, spec, action] of [
    ['Hillinger Boomer', 0x9a605b86, 0x070d745d],
    ['Aluminum Bat', 0xa856495a, 0x9e6a8ea1],
    ['AdB M350', 0xd1882243, 0x50d7bed9],
    ['Goodwin LMG 6', 0xf2fb85f4, 0x2d58b65e],
    ['Hauners H-AT', 0x1fef3cbd, 0x9eec382d],
    ['Vom Feuer VF5', 0x9b877501, 0x33268e11],
  ]) {
    const option = card.opts.find((o) => o.name === name);
    assert.ok(option, name);
    await r.post(`/api/apply?id=gta6_give_weapon&opt=${option.k}`);
    const done = await r.idle();
    assert.equal(r.mock.calls.at(-1).item, action);
    assert.equal(r.mock.calls.at(-1).spec, spec);
    assert.equal(done.cards.find((c) => c.id === card.id).text, 'Request accepted');
  }
  assert.equal(r.mock.calls.length, 6);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('weapon menu: unsupported throwables and a missing standalone action make no writes or game calls', async () => {
  const r = await rig({ weaponMissingItemHash: 0xd1882243 });
  const initial = await r.connect();
  const card = initial.cards.find((c) => c.id === 'gta6_give_weapon');
  for (const name of ['Sticky Bomb', 'Molotov', 'Frag Grenade', 'AdB M350']) {
    const option = card.opts.find((o) => o.name === name);
    await r.post(`/api/apply?id=gta6_give_weapon&opt=${option.k}`);
    const done = await r.idle();
    assert.match(
      done.cards.find((c) => c.id === card.id).text,
      name === 'AdB M350' ? /Standalone grant not in table/ : /No standalone grant available/,
    );
  }
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.calls, []);
  await r.stop();
});

test('weapon menu: wrong helper, occupied code, missing table or player refuse before writes', async () => {
  for (const flag of [
    'weaponWrongSignature',
    'weaponCaveUsed',
    'weaponMissingTable',
    'weaponUnknownItem',
    'weaponBundleRow',
    'weaponConditionalAction',
    'weaponChangedAction',
    'noPlayer',
    'wrongBuild',
  ]) {
    const r = await rig({ [flag]: true });
    await r.connect();
    await r.post('/api/apply?id=gta6_give_weapon&opt=0');
    const s = await r.idle();
    assert.equal(r.mock.writes, 0, flag);
    assert.deepEqual(r.mock.calls, []);
    assert.ok(
      s.log.some((l) => /Failed/.test(l.t)),
      flag,
    );
    await r.stop();
  }
});

test('weapon menu: u16 table count ignores the next word; empty and oversized tables make no writes', async () => {
  for (const [count, expected] of [
    [43, 'Request accepted'],
    [0, 'Item table unavailable'],
    [8193, 'Item table unavailable'],
  ]) {
    const r = await rig({ weaponTableCount: count });
    await r.connect();
    await r.post('/api/apply?id=gta6_give_weapon&opt=0');
    const s = await r.idle();
    assert.equal(s.cards.find((c) => c.id === 'gta6_give_weapon').text, expected);
    assert.ok(s.log.some((l) => l.t.includes(`count(u16) ${count}, reads table=0 count=0`)));
    assert.equal(r.mock.calls.length, count === 43 ? 1 : 0);
    if (count !== 43) assert.equal(r.mock.writes, 0);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('weapon menu: unavailable inventory and game rejection never show accepted', async () => {
  for (const [flag, text] of [
    ['weaponMissingInventory', 'No character inventory'],
    ['weaponInvalidInventory', 'Inventory identity invalid'],
    ['weaponNotReady', 'Inventory not ready'],
    ['weaponReject', 'Game rejected request'],
    ['weaponWrongTarget', 'Grant target not verified'],
  ]) {
    const r = await rig({ [flag]: true });
    await r.connect();
    await r.post('/api/apply?id=gta6_give_weapon&opt=0');
    const s = await r.idle();
    assert.equal(s.cards.find((c) => c.id === 'gta6_give_weapon').text, text);
    assert.ok(s.log.some((l) => /Failed/.test(l.t)));
    assert.ok(!s.log.some((l) => /Request accepted/.test(l.t)));
    assert.equal(r.mock.calls.length, flag === 'weaponReject' ? 1 : 0);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('weapon menu: script timeout stays unconfirmed; retry submits only once', async () => {
  const r = await rig();
  await r.connect();
  r.mock.scriptsRunning = false;
  await r.post('/api/apply?id=gta6_give_weapon&opt=0');
  const s = await r.idle();
  assert.ok(s.log.some((l) => /Request unconfirmed/.test(l.t)));
  assert.deepEqual(r.mock.calls, []);
  r.mock.scriptsRunning = true;
  await r.post('/api/apply?id=gta6_give_weapon&opt=0');
  await r.idle();
  assert.equal(r.mock.calls.length, 1);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
