// End-to-end tests: the real Linux build of the remote (dist/gta6-web-menu) talking to the mock
// console (test/mock_ps5.js) over the ps5debug protocol, driven through the same HTTP API the page uses.
// Run with: make test
'use strict';
const { test, after } = require('node:test');
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const net = require('node:net');
const fs = require('node:fs');
const path = require('node:path');
const { MockPs5, A, THUNK, BATCH, PLAYER_POS } = require('./mock_ps5.js');

const BIN = path.join(__dirname, '..', 'dist', 'gta6-web-menu');
const SPAWNER = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', 'vehicle_spawner.json'), 'utf8')).mods[0];
const hashOf = (model) => SPAWNER.vehicles.find((v) => v.model === model).hash;
const H = { heli: hashOf('annihilator'), boat: hashOf('jetmax'), bike: hashOf('sanchez'), bus: hashOf('airbus'), amb: hashOf('ambulance') };
const PEDS = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', 'ped_spawner.json'), 'utf8')).mods[0];
const pedHash = (model) => PEDS.peds.find((v) => v.model === model).hash;
const P = { lucia: pedHash('player_story000_00'), mandy: pedHash('cs_mandy'), dog: pedHash('crm_dog_boxer_m_00'), cat: pedHash('crm_cat_feral_m_00') };
const MODELS = [{ hash: P.lucia, where: 'main' }, { hash: P.mandy, where: 'alt' }, { hash: P.dog, where: 'main' }, { hash: H.heli, where: 'main' }, { hash: H.boat, where: 'alt' }, { hash: H.bike, where: 'main' }, { hash: H.bus, where: 'excluded' }];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const live = new Set();
after(async () => { for (const x of live) await x.stop(); });

function freePort() {
  return new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
}

// starts a mock console and a remote connected to nothing yet
async function rig(opts = {}, existingMock = null) {
  const mock = existingMock || new MockPs5({ models: MODELS, ...opts });
  if (!existingMock) await mock.listen();
  const port = await freePort();
  const proc = spawn(BIN, ['127.0.0.1', String(port)], { env: { ...process.env, GTA6_DEBUG_PORT: String(mock.port) }, stdio: ['ignore', 'ignore', 'pipe'] });
  let log = ''; proc.stderr.on('data', (d) => { log += d; });
  const url = `http://127.0.0.1:${port}`;
  const r = {
    mock, proc, url, log: () => log,
    get: async (p) => (await fetch(url + p)).json(),
    post: async (p, headers = { 'X-Live-Remote': '1' }) => { const x = await fetch(url + p, { method: 'POST', headers }); return { status: x.status, body: await x.json() }; },
    state: () => r.get('/api/state'),
    idle: async (timeout = 15000) => { const t0 = Date.now(); for (;;) { const s = await r.state(); if (!s.busy) return s; if (Date.now() - t0 > timeout) throw new Error('still busy'); await sleep(40); } },
    connect: async () => { assert.equal((await r.post('/api/connect')).status, 200); return r.idle(); },
    spawnVeh: (hash) => r.post(`/api/spawn?id=gta6_vehicle_spawn&hash=${hash}`),
    spawnPed: (hash, opts = 0) => r.post(`/api/spawn?id=gta6_ped_spawn&hash=${hash}&opts=${opts}`),
    stop: async () => { live.delete(r); if (proc.exitCode === null && proc.signalCode === null) { proc.kill('SIGKILL'); await new Promise((res) => proc.once('exit', res)); } if (!existingMock) await mock.close(); },
  };
  live.add(r);
  for (let i = 0; i < 100; i++) { try { await r.state(); break; } catch { await sleep(30); } }
  return r;
}
const names = (mock) => mock.calls.map((c) => c.fn);

test('weapon menu: 99 searchable choices; one selected item request runs on script thread and preserves scratch', async () => {
  const r = await rig(); const initial = await r.connect();
  const card = initial.cards.find((c) => c.id === 'gta6_give_weapon');
  assert.equal(card.cat, 'Weapons'); assert.equal(card.name, 'Give weapon'); assert.equal(card.searchable, 1);
  assert.equal(card.opts.length, 99); assert.ok(card.opts.every((o) => /^(weapon_|WEAPONSPEC_)/.test(o.item) && o.group));
  const option = card.opts.find((o) => o.item === 'weapon_pistol_military');
  const pad = r.mock.u64(A.got), scratch = Buffer.from('ab'.repeat(48), 'hex');
  r.mock.write(A.mailbox + 0x90n, scratch);
  await r.post(`/api/apply?id=gta6_give_weapon&opt=${option.k}&value=999999999`); const done = await r.idle();
  assert.deepEqual(r.mock.calls, [{ fn: 'GiveWeaponItem', item: 0x6b1fa28f, spec: 0x362c337e, tag: 0x066532dd, thread: 'script' }]);
  assert.equal(done.cards.find((c) => c.id === card.id).text, 'Request accepted');
  assert.ok(done.log.some((l) => /Possession\/equipping is not verified/.test(l.t)));
  assert.ok(done.log.some((l) => /inventory C0000003: local transaction route/.test(l.t)));
  assert.ok(r.mock.read(A.mailbox + 0x90n, 48).equals(scratch)); assert.equal(r.mock.u64(A.got), pad);
  assert.equal((await r.post('/api/apply?id=gta6_give_weapon&opt=999')).status, 400);
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('weapon menu: selected heavy weapons, launcher and SMG use verified action keys instead of spec hashes', async () => {
  const r = await rig(); const initial = await r.connect();
  const card = initial.cards.find((c) => c.id === 'gta6_give_weapon');
  for (const [name, spec, action] of [['Hillinger Boomer', 0x9a605b86, 0x070d745d], ['Aluminum Bat', 0xa856495a, 0x9e6a8ea1], ['AdB M350', 0xd1882243, 0x50d7bed9], ['Goodwin LMG 6', 0xf2fb85f4, 0x2d58b65e], ['Hauners H-AT', 0x1fef3cbd, 0x9eec382d], ['Vom Feuer VF5', 0x9b877501, 0x33268e11]]) {
    const option = card.opts.find((o) => o.name === name); assert.ok(option, name);
    await r.post(`/api/apply?id=gta6_give_weapon&opt=${option.k}`); const done = await r.idle();
    assert.equal(r.mock.calls.at(-1).item, action); assert.equal(r.mock.calls.at(-1).spec, spec);
    assert.equal(done.cards.find((c) => c.id === card.id).text, 'Request accepted');
  }
  assert.equal(r.mock.calls.length, 6); assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('weapon menu: unsupported throwables and a missing standalone action make no writes or game calls', async () => {
  const r = await rig({ weaponMissingItemHash: 0xd1882243 }); const initial = await r.connect();
  const card = initial.cards.find((c) => c.id === 'gta6_give_weapon');
  for (const name of ['Sticky Bomb', 'Molotov', 'Frag Grenade', 'AdB M350']) {
    const option = card.opts.find((o) => o.name === name);
    await r.post(`/api/apply?id=gta6_give_weapon&opt=${option.k}`); const done = await r.idle();
    assert.match(done.cards.find((c) => c.id === card.id).text, name === 'AdB M350' ? /Standalone grant not in table/ : /No standalone grant available/);
  }
  assert.equal(r.mock.writes, 0); assert.deepEqual(r.mock.calls, []); await r.stop();
});

test('weapon menu: wrong helper, occupied code, missing table or player refuse before writes', async () => {
  for (const flag of ['weaponWrongSignature', 'weaponCaveUsed', 'weaponMissingTable', 'weaponUnknownItem', 'weaponBundleRow', 'weaponConditionalAction', 'weaponChangedAction', 'noPlayer', 'wrongBuild']) {
    const r = await rig({ [flag]: true }); await r.connect();
    await r.post('/api/apply?id=gta6_give_weapon&opt=0'); const s = await r.idle();
    assert.equal(r.mock.writes, 0, flag); assert.deepEqual(r.mock.calls, []);
    assert.ok(s.log.some((l) => /Failed/.test(l.t)), flag); await r.stop();
  }
});

test('weapon menu: u16 table count ignores the next word; empty and oversized tables make no writes', async () => {
  for (const [count, expected] of [[43, 'Request accepted'], [0, 'Item table unavailable'], [8193, 'Item table unavailable']]) {
    const r = await rig({ weaponTableCount: count }); await r.connect();
    await r.post('/api/apply?id=gta6_give_weapon&opt=0'); const s = await r.idle();
    assert.equal(s.cards.find((c) => c.id === 'gta6_give_weapon').text, expected);
    assert.ok(s.log.some((l) => l.t.includes(`count(u16) ${count}, reads table=0 count=0`)));
    assert.equal(r.mock.calls.length, count === 43 ? 1 : 0);
    if (count !== 43) assert.equal(r.mock.writes, 0);
    assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('weapon menu: unavailable inventory and game rejection never show accepted', async () => {
  for (const [flag, text] of [['weaponMissingInventory', 'No character inventory'], ['weaponInvalidInventory', 'Inventory identity invalid'], ['weaponNotReady', 'Inventory not ready'], ['weaponReject', 'Game rejected request'], ['weaponWrongTarget', 'Grant target not verified']]) {
    const r = await rig({ [flag]: true }); await r.connect();
    await r.post('/api/apply?id=gta6_give_weapon&opt=0'); const s = await r.idle();
    assert.equal(s.cards.find((c) => c.id === 'gta6_give_weapon').text, text);
    assert.ok(s.log.some((l) => /Failed/.test(l.t))); assert.ok(!s.log.some((l) => /Request accepted/.test(l.t)));
    assert.equal(r.mock.calls.length, flag === 'weaponReject' ? 1 : 0);
    assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('weapon menu: script timeout stays unconfirmed; retry submits only once', async () => {
  const r = await rig(); await r.connect(); r.mock.scriptsRunning = false;
  await r.post('/api/apply?id=gta6_give_weapon&opt=0'); const s = await r.idle();
  assert.ok(s.log.some((l) => /Request unconfirmed/.test(l.t))); assert.deepEqual(r.mock.calls, []);
  r.mock.scriptsRunning = true; await r.post('/api/apply?id=gta6_give_weapon&opt=0'); await r.idle();
  assert.equal(r.mock.calls.length, 1); assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('six stars: raise the 17010 point ceiling to the real sixth threshold and verify engine readback', async () => {
  const r = await rig(); await r.connect(); const pad = r.mock.u64(A.got);
  const scratch = Buffer.from('cd'.repeat(48), 'hex'); r.mock.write(A.mailbox + 0x90n, scratch);
  await r.post('/api/apply?id=gta6_wanted&opt=6'); const state = await r.idle();
  assert.deepEqual(names(r.mock), ['SetWantedPointCeiling', 'SetPlayerWanted']);
  assert.equal(r.mock.calls[0].points, 17011); assert.equal(r.mock.calls[0].thread, 'script');
  assert.equal(r.mock.wantedStars, 6); assert.equal(r.mock.wantedPoints, 17011);
  assert.ok(state.log.some((entry) => /six stars verified: 6 stars, 17011 points/.test(entry.t)));
  assert.ok(r.mock.read(A.mailbox + 0x90n, 48).equals(scratch)); assert.equal(r.mock.u64(A.got), pad);
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('six stars: wrong helper, occupied cave and missing player refuse before writes', async () => {
  for (const flag of ['wantedSixWrongSignature', 'wantedSixCaveUsed', 'noPlayer']) {
    const r = await rig({ [flag]: true }); await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=6'); const state = await r.idle();
    assert.equal(r.mock.writes, 0, flag); assert.deepEqual(r.mock.calls, []);
    assert.ok(state.log.some((entry) => /Failed/.test(entry.t)), flag); await r.stop();
  }
});

test('six stars: changed thresholds, rejected ceiling, clamped level and paused scripts never report verified', async () => {
  for (const flag of ['wantedSixBadThreshold', 'wantedSixCapRejected', 'wantedSixStuck', 'paused']) {
    const r = await rig({ [flag]: true }); await r.connect();
    if (flag === 'paused') r.mock.scriptsRunning = false;
    await r.post('/api/apply?id=gta6_wanted&opt=6'); const state = await r.idle();
    assert.ok(state.log.some((entry) => /Failed/.test(entry.t)), flag);
    assert.ok(!state.log.some((entry) => /six stars verified/.test(entry.t)), flag);
    assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('wanted None: clear stored search records even when stars were already zero; keep streaming scratch intact', async () => {
  const r = await rig(); await r.connect(); const pad = r.mock.u64(A.got);
  r.mock.wantedStars = r.mock.wantedPoints = 0;
  const scratch = Buffer.from('1234567890abcdef'.repeat(6), 'hex');
  r.mock.write(A.mailbox + 0x90n, scratch);
  await r.post('/api/apply?id=gta6_wanted&opt=0'); const s = await r.idle();
  assert.deepEqual(names(r.mock), ['SetPlayerWanted', 'WantedFullReset', 'WantedObservers', 'WantedRecognitionQuery']);
  assert.ok(s.log.some((l) => /local appearance flags remaining 0\/6; witness reports 0/.test(l.t)));
  assert.ok(s.log.some((l) => /tracked recognition associations: none reported/.test(l.t)));
  assert.equal(r.mock.wantedRecords, 0); assert.equal(r.mock.u64(A.got), pad, 'no pad hook needed');
  assert.ok(r.mock.read(A.mailbox + 0x90n, scratch.length).equals(scratch));
  assert.ok(s.log.some((l) => /empty search records verified/.test(l.t)));
  assert.ok(s.log.some((l) => /appearance HUD effect needs console testing/.test(l.t)));
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('wanted None: signature mismatch, missing player and occupied cave refuse without game calls', async () => {
  for (const flag of ['wantedWrongSignature', 'wantedWrongQuerySignature', 'wantedBadPool', 'noPlayer', 'wantedCaveUsed']) {
    const r = await rig({ [flag]: true }); await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=0'); const s = await r.idle();
    assert.equal(r.mock.writes, 0); assert.deepEqual(r.mock.calls, []);
    assert.ok(s.log.some((l) => /Failed/.test(l.t)));
    assert.equal(r.mock.wantedRecords, 3); await r.stop();
  }
});

test('wanted None: retained records or missing component never report a verified reset', async () => {
  for (const flag of ['wantedRetainRecords', 'wantedMissingComponent']) {
    const r = await rig({ [flag]: true }); await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=0'); const s = await r.idle();
    assert.ok(s.log.some((l) => /reset not verified/.test(l.t)));
    assert.ok(!s.log.some((l) => /empty search records verified/.test(l.t)));
    assert.equal(r.mock.wantedRecords, 3); assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('wanted None: retained local appearance, witness reports, tracked recognition or recycled identity fail verification', async () => {
  for (const [flag, message] of [
    ['wantedRetainAppearance', /local appearance flags remaining 6\/6/],
    ['wantedRetainReports', /witness reports 6/],
    ['wantedRetainTracked', /tracked recognition associations: still present/],
    ['wantedChangeGeneration', /recognition reset not verified after readback/],
  ]) {
    const r = await rig({ [flag]: true }); await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=0'); const s = await r.idle();
    assert.ok(s.log.some((l) => message.test(l.t)), flag);
    assert.ok(s.log.some((l) => /Failed/.test(l.t)), flag);
    assert.ok(!s.log.some((l) => /empty search records verified/.test(l.t)), flag);
    assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('wanted None: script timeout does not claim success or clear records; retry works', async () => {
  const r = await rig(); await r.connect(); r.mock.scriptsRunning = false;
  await r.post('/api/apply?id=gta6_wanted&opt=0'); let s = await r.idle();
  assert.ok(s.log.some((l) => /reset unconfirmed/.test(l.t))); assert.equal(r.mock.wantedRecords, 3);
  assert.deepEqual(r.mock.calls, []);
  r.mock.scriptsRunning = true; await r.post('/api/apply?id=gta6_wanted&opt=0'); s = await r.idle();
  assert.ok(s.log.some((l) => /empty search records verified/.test(l.t)));
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('manual cash redraw: discoverable Money action, script thread only, repeatable without changing quantities', async () => {
  const r = await rig(); const s = await r.connect();
  const card = s.cards.find((c) => c.id === 'gta6_cash_redraw');
  assert.equal(card.name, 'Cash Update Hud (Experimental)'); assert.equal(card.cat, 'Money');
  assert.equal(card.opts.length, 2); assert.equal(card.opts[0].name, 'Run');
  assert.equal(card.opts[1].name, 'Event only'); assert.ok(!card.input);
  assert.ok(!names(r.mock).includes('CashRedraw'), 'connecting must not redraw');
  const pad = r.mock.u64(A.got);
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0'); const done = await r.idle();
  assert.equal(done.cards.find((c) => c.id === card.id).cur, 0);
  assert.ok(done.log.some((l) => /cash refresh call completed/.test(l.t)));
  assert.ok(done.log.some((l) => /cash bindings: dispatched; listeners 1; accepted combined=1 wallet=1 stash=1 other=1/.test(l.t)));
  assert.ok(done.log.some((l) => /cash event sample before: bridge 1, manager present, routes 3, pool 2\/256/.test(l.t)));
  assert.ok(done.log.some((l) => /cash event sample after: bridge 1/.test(l.t)));
  assert.equal(r.mock.u64(A.got), pad, 'the redraw action does not install the pad hook');
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0'); await r.idle();
  assert.deepEqual(r.mock.calls.filter((c) => c.fn === 'CashRedraw').map((c) => c.thread), ['script', 'script']);
  assert.equal(r.mock.calls.filter((c) => c.fn === 'CashBindings').length, 2);
  await r.post('/api/apply?id=gta6_cash_redraw&opt=1'); await r.idle();
  assert.equal(r.mock.calls.filter((c) => c.fn === 'CashBindings').length, 2, 'Event only retains the previous emitter path');
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('manual cash redraw: missing inventory reports failure without marking the action completed', async () => {
  const r = await rig({ cashNoInventory: true }); await r.connect();
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0'); const s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cur, -1);
  assert.ok(s.log.some((l) => /no player inventory/.test(l.t)));
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('cash event bridge sample is read-only and reports disabled bridge without claiming HUD success', async () => {
  const r = await rig({ cashBridgeDisabled: true }); await r.connect();
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0'); const s = await r.idle();
  assert.ok(s.log.some((l) => /cash event sample before: bridge 0/.test(l.t)));
  assert.ok(s.log.some((l) => /cash bindings: bridge disabled/.test(l.t)));
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cur, -1);
  assert.equal(r.mock.read(A.cashGate, 1)[0], 0, 'diagnostics must not enable the global bridge');
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('cash binding refresh reports a missing listener instead of accepting mailbox completion as a refresh', async () => {
  const r = await rig({ cashNoListener: true }); await r.connect();
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0'); const s = await r.idle();
  assert.ok(s.log.some((l) => /cash bindings: cash listener absent/.test(l.t)));
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cur, -1);
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('connect: reads only, confirms the game build, reports ps5debug-NG and firmware', async () => {
  const r = await rig();
  const s = await r.connect();
  assert.equal(s.connected, 1);
  assert.equal(s.game.verified, 1);
  assert.equal(s.app.version, '0.3.1');
  assert.ok(s.log.some((l) => l.t.startsWith('Build: 0.3.1.')));
  assert.match(s.dbg.brand, /ps5debug-NG/);
  assert.equal(s.dbg.fw, 1001);
  assert.equal(r.mock.writes, 0, 'connecting must not write to the game');
  assert.ok(s.cards.some((c) => c.id === 'gta6_vehicle_spawn' && c.nveh === 254));
  await r.stop();
});

test('spawn: request, wait until ready, spawn, release', async () => {
  const r = await rig(); await r.connect();
  assert.equal((await r.spawnVeh(H.heli)).status, 200);
  const s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(s.spawn.phase, 'idle');
  assert.equal(s.spawn.model, 'annihilator');
  assert.deepEqual(r.mock.spawned, [H.heli]);
  assert.equal(r.mock.requests.size, 0, 'the model request must be released');
  assert.deepEqual(r.mock.errors, []);
  const seq = names(r.mock).filter((n) => !n.startsWith('StreamReady') && n !== 'native' && n !== 'batch');
  assert.deepEqual(seq, ['StreamRequest', 'SpawnVehicle', 'StreamRelease']);
  assert.equal(names(r.mock).at(-1), 'batch', 'the move comes after the release');
  assert.ok(names(r.mock).includes('StreamReadyA') && names(r.mock).includes('StreamReadyB'));
  assert.ok(r.mock.read(A.thunk, THUNK.length).equals(THUNK), 'call stub bytes in game memory');
  assert.ok(r.mock.read(A.mailbox + 0x90n, 0x30).equals(Buffer.alloc(0x30)), 'scratch block cleared');
  // the vehicle was hanging 30 m up; it is now 6 m in front of the player (facing +y), 0.5 m above the player's height
  assert.deepEqual(r.mock.vehiclePos(0), [PLAYER_POS[0], PLAYER_POS[1] + 6, PLAYER_POS[2] + 0.5]);
  assert.equal(r.mock.moves.length, 1); assert.equal(r.mock.moves[0].locked, true); assert.deepEqual(r.mock.moves[0].flags, [1n, 1n, 0n]);
  assert.equal(r.mock.synced.length, 1, 'vehicle physics synced');
  assert.equal(r.mock.locked, false, 'script lock released');
  assert.ok(r.mock.read(A.batch, BATCH.length).equals(BATCH), 'batch stub bytes in game memory');
  assert.ok(s.log.some((l) => /moved in front of you/.test(l.t)));
  await r.stop();
});

test('spawn: a model found through the secondary table works too; a second spawn reuses the stub', async () => {
  const r = await rig(); await r.connect();
  await r.spawnVeh(H.boat); let s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  await r.spawnVeh(H.bike); s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.deepEqual(r.mock.spawned, [H.boat, H.bike]);
  assert.equal(r.mock.requests.size, 0);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('the page stays responsive during a slow load and sees progress', async () => {
  const r = await rig(); r.mock.loadMs = 1500; await r.connect();
  await r.spawnVeh(H.heli);
  let maxMs = 0, sawLoading = false, slowest = 0;
  for (;;) {
    const t0 = Date.now(); const s = await r.state(); slowest = Math.max(slowest, Date.now() - t0);
    if (s.spawn.phase === 'loading') { sawLoading = true; maxMs = Math.max(maxMs, s.spawn.ms); }
    if (!s.busy) break;
    await sleep(60);
  }
  assert.ok(sawLoading, 'state reported the loading phase');
  assert.ok(maxMs >= 800, `progress timer advanced (${maxMs} ms)`);
  assert.ok(slowest < 500, `state requests answered quickly while busy (slowest ${slowest} ms)`);
  assert.equal((await r.state()).spawn.result, 'ok');
  await r.stop();
});

test('duplicate requests: only one spawn runs', async () => {
  const r = await rig(); r.mock.loadMs = 700; await r.connect();
  const res = await Promise.all([r.spawnVeh(H.heli), r.spawnVeh(H.heli), r.spawnVeh(H.bike)]);
  assert.deepEqual(res.map((x) => x.status).sort(), [200, 409, 409]);
  assert.ok(res.filter((x) => x.status === 409).every((x) => x.body.error === 'busy'));
  await sleep(200);
  assert.equal((await r.spawnVeh(H.heli)).status, 409, 'still refused while the first is loading');
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=0')).status, 409, 'other cards are refused too');
  await r.idle();
  assert.equal(r.mock.spawned.length, 1);
  assert.equal(names(r.mock).filter((n) => n === 'StreamRequest').length, 1);
  assert.equal(r.mock.requests.size, 0);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('timeout: nothing is spawned and the request is released', async () => {
  const r = await rig(); r.mock.neverLoad = true; await r.connect();
  const t0 = Date.now();
  await r.spawnVeh(H.heli);
  const s = await r.idle(20000);
  const took = Date.now() - t0;
  assert.equal(s.spawn.result, 'timeout');
  assert.ok(took >= 5900 && took < 9000, `gave up after about 6 s (${took} ms)`);
  assert.deepEqual(r.mock.spawned, []);
  assert.equal(r.mock.requests.size, 0, 'released after the timeout');
  assert.equal(names(r.mock).at(-1), 'StreamRelease');
  assert.deepEqual(r.mock.errors, []);
  // and the next spawn works
  r.mock.neverLoad = false;
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'ok');
  await r.stop();
});

test('unknown and excluded models are refused before anything is written', async () => {
  const r = await rig(); await r.connect();
  await r.spawnVeh(H.amb); let s = await r.idle();
  assert.equal(s.spawn.result, 'unknown_model');
  await r.spawnVeh(H.bus); s = await r.idle();
  assert.equal(s.spawn.result, 'unknown_model');
  assert.equal(r.mock.writes, 0);
  assert.equal(r.mock.calls.length, 0);
  assert.equal((await r.spawnVeh('DEADBEEFDEADBEEF')).status, 400, 'hashes outside the list are rejected');
  await r.stop();
});

test('game paused: clear result, no leak, works after unpausing', async () => {
  const r = await rig(); await r.connect();
  r.mock.paused = true;
  await r.spawnVeh(H.heli); let s = await r.idle();
  assert.equal(s.spawn.result, 'not_picked_up');
  assert.deepEqual(r.mock.spawned, []);
  r.mock.paused = false;
  await r.spawnVeh(H.heli); s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.requests.size, 0);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('game pauses in the middle of a load: the request is released by the next spawn', async () => {
  const r = await rig(); r.mock.loadMs = 2500; await r.connect();
  await r.spawnVeh(H.heli);
  await sleep(600); r.mock.paused = true;
  let s = await r.idle();
  assert.equal(s.spawn.result, 'not_picked_up');
  assert.equal(r.mock.requests.size, 1, 'the request could not be released while paused');
  r.mock.paused = false; r.mock.loadMs = 200;
  await r.spawnVeh(H.bike); s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.requests.size, 0, 'old and new request both released');
  assert.deepEqual(names(r.mock).filter((n) => !n.startsWith('StreamReady') && n !== 'native' && n !== 'batch'), ['StreamRequest', 'StreamRelease', 'StreamRequest', 'SpawnVehicle', 'StreamRelease']);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('remote killed mid-spawn: a new instance releases the leftover request first', async () => {
  const r1 = await rig(); r1.mock.loadMs = 3000; await r1.connect();
  await r1.spawnVeh(H.heli);
  await sleep(500);
  r1.proc.kill('SIGKILL'); await new Promise((res) => r1.proc.once('exit', res));
  assert.equal(r1.mock.requests.size, 1);
  await sleep(100);
  r1.mock.loadMs = 200;
  const r2 = await rig({}, r1.mock); await r2.connect();
  await r2.spawnVeh(H.bike);
  const s = await r2.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r1.mock.requests.size, 0);
  assert.deepEqual(r1.mock.errors, []);
  await r2.stop(); await r1.stop();
});

test('wrong game build: every card including the spawner is blocked, nothing is written', async () => {
  const r = await rig({ wrongBuild: true });
  const s = await r.connect();
  assert.equal(s.game.verified, -1);
  await r.spawnVeh(H.heli); await r.idle();
  await r.post('/api/apply?id=gta6_wanted&opt=3'); await r.idle();
  await r.post('/api/apply?id=gta6_clock_pause'); await r.idle();
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.spawned, []);
  await r.stop();
});

test('Basic Menu checks: cheat table mismatch and missing player stop the spawn before any write', async () => {
  let r = await rig({ badCheatTable: true }); await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'build_mismatch');
  assert.equal(r.mock.writes, 0);
  await r.stop();
  r = await rig({ noPlayer: true }); await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'not_in_game');
  assert.equal(r.mock.writes, 0);
  await r.stop();
});

test('call stub area already used by something else: refuses, leaves it untouched', async () => {
  const r = await rig({ thunkAreaUsed: true }); await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'error');
  assert.equal(r.mock.read(A.thunk, 8).toString('hex'), 'cccccccccccccccc');
  assert.deepEqual(r.mock.spawned, []);
  await r.stop();
});

test('spawn call ran but the game recorded no vehicle: reported as unconfirmed, still released', async () => {
  const r = await rig(); r.mock.recordHandle = false; await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'unconfirmed');
  assert.equal(r.mock.requests.size, 0);
  await r.stop();
});

test('Live Mods cards still work through the ported engine', async () => {
  const r = await rig(); await r.connect();
  // native call card: wanted level 3 = PLAYER_PED_ID, then SET_PLAYER_WANTED_LEVEL(ped, 3)
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=3')).status, 200); await r.idle();
  const wanted = r.mock.calls.find((c) => c.addr === 0x400000n + 0x6BB9F60n);
  assert.ok(wanted, 'SET_PLAYER_WANTED_LEVEL was called');
  assert.deepEqual(wanted.args.slice(0, 3), [0x60005n, 0n, 3n]);
  // option added by defs/extras.json: 6 stars
  const wc = (await r.state()).cards.find((c) => c.id === 'gta6_wanted');
  assert.equal(wc.opts.length, 7); assert.equal(wc.opts[6].name, '★★★★★★');
  r.mock.calls.length = 0;
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=6')).status, 200); await r.idle();
  assert.deepEqual(names(r.mock), ['SetWantedPointCeiling', 'SetPlayerWanted']);
  assert.equal(r.mock.wantedStars, 6);
  // None now runs ordinary wanted-zero, full record reset and observer reset on the script entry.
  r.mock.calls.length = 0;
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=0')).status, 200); await r.idle();
  const clr = r.mock.calls.find((c) => c.fn === 'SetPlayerWanted');
  assert.ok(clr, 'SetPlayerWanted was called');
  assert.equal(clr.level, 0n); assert.deepEqual(clr.flags, [1n, 1n, 1n]);
  assert.ok(!r.mock.calls.some((c) => c.addr === 0x400000n + 0x6BB9F60n), 'the native is no longer used for None');
  assert.equal(clr.thread, 'script');
  assert.ok(r.mock.calls.some((c) => c.fn === 'WantedFullReset'));
  assert.equal(r.mock.wantedRecords, 0);
  assert.equal((await r.state()).cards.find((c) => c.id === 'gta6_wanted').opts[0].name, '0');
  // number input card: set time 08:30 -> the clock read back in the card state
  await r.post('/api/apply?id=gta6_time_set&opt=0&value=510'); let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_time_set').text, '08:30');
  // checkbox card: freeze time on, then off
  await r.post('/api/apply?id=gta6_clock_pause'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_clock_pause').status, 'on');
  assert.equal(r.mock.read(0x400000n + 0xC354BA0n, 1)[0], 1);
  await r.post('/api/off?id=gta6_clock_pause'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_clock_pause').status, 'off');
  // list card: clock speed x2
  await r.post('/api/apply?id=gta6_clock_speed&opt=3'); s = await r.idle();
  const cs = s.cards.find((c) => c.id === 'gta6_clock_speed');
  assert.equal(cs.sel, 3);
  assert.deepEqual(r.mock.errors, []);
  // a spawn after other cards used the mailbox still works
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'ok');
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('API guards: POST needs the custom header; game not running is reported', async () => {
  const r = await rig();
  assert.equal((await r.post('/api/connect', {})).status, 403);
  assert.equal((await r.spawnVeh(H.heli)).status, 409);   // not connected
  assert.equal((await r.post('/api/connect?host=example.com')).status, 400);
  const page = await fetch(r.url + '/');
  assert.equal(page.status, 200); assert.match(await page.text(), /GTA VI Web Menu/);
  for (const p of ['/app.js', '/style.css', '/manifest.webmanifest', '/sw.js', '/icon.svg', '/icon-192.png', '/icon-512.png'])
    assert.equal((await fetch(r.url + p)).status, 200, p);
  assert.equal((await fetch(r.url + '/../etc/passwd')).status, 404);
  await r.stop();
  const r2 = await rig({ noGame: true });
  await r2.post('/api/connect'); const s = await r2.idle();
  assert.equal(s.connected, 0);
  assert.ok(s.log.some((l) => /game is not/.test(l.t)));
  await r2.stop();
});

test('a second instance on the same port replaces the first (payload sent twice)', async () => {
  const r = await rig();
  const port = new URL(r.url).port;
  const second = spawn(BIN, ['127.0.0.1', port], { env: { ...process.env, GTA6_DEBUG_PORT: String(r.mock.port) }, stdio: 'ignore' });
  await new Promise((res) => r.proc.once('exit', res));
  let ok = false;
  for (let i = 0; i < 100 && !ok; i++) { try { ok = (await r.state()).app.name === 'GTA VI Web Menu'; } catch { await sleep(50); } }
  assert.ok(ok, 'the new instance took over the port');
  second.kill('SIGKILL'); await new Promise((res) => second.once('exit', res));
  await r.stop();
});

// ---------- experimental switch to an existing nearby ped ----------
test('player actions, Money redraw and the ped catalog are available without an Experimental menu', async () => {
  const r = await rig(); const s = await r.connect();
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cat, 'Money');
  assert.ok(s.cards.every((c) => c.cat !== 'Experimental'));
  for (const id of ['gta6_ped_spawn', 'gta6_ped_nearby', 'gta6_ped_restore']) assert.equal(s.cards.find((c) => c.id === id).cat, 'Player');
  assert.equal(s.cards.find((c) => c.type === 'pspawn').nveh, 610);
  const catalog = await r.get('/api/vehicles');
  assert.equal(catalog.filter((v) => v.card === 'gta6_ped_spawn').length, 610);
  assert.equal((await r.spawnPed(P.dog)).status, 400); assert.equal(r.mock.writes, 0);
  await r.stop();
});

test('selected ped model: create the requested model, switch to its exact callback entity, then restore', async () => {
  const r = await rig(); await r.connect(); const before = r.mock.u64(A.playerPed);
  assert.equal((await r.spawnPed(P.mandy, 1)).status, 200); const s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.peds.length, 1); assert.equal(r.mock.peds[0].hash, P.mandy);
  assert.equal(r.mock.calls.find((c) => c.fn === 'PedSwitch').handle, 0xa0007, 'must select the created ped, not the nearest existing slot 6');
  assert.equal(r.mock.u64(A.playerPed), r.mock.peds[0].ent);
  assert.equal(r.mock.requests.size, 0); assert.equal(r.mock.pedBlocks.size, 0);
  assert.ok(names(r.mock).indexOf('PedHostRelease') < names(r.mock).indexOf('StreamRelease'));
  assert.ok(s.log.some((l) => /selected model created and current player verified/.test(l.t)));
  await r.post('/api/apply?id=gta6_ped_restore&opt=0'); await r.idle();
  assert.equal(r.mock.u64(A.playerPed), before);
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('ped models reject legacy flags and unknown hashes before writes', async () => {
  const r = await rig(); await r.connect();
  for (const flags of [0, 2, 31]) assert.equal((await r.spawnPed(P.dog, flags)).status, 400);
  assert.equal((await r.spawnPed('DEADBEEFDEADBEEF', 1)).status, 400);
  assert.equal((await r.spawnPed(P.cat, 1)).status, 200);
  assert.equal((await r.idle()).spawn.result, 'unknown_model');
  assert.equal(r.mock.writes, 0); assert.deepEqual(r.mock.calls, []); await r.stop();
});

test('ped creation signature mismatch refuses before streaming or writes', async () => {
  const r = await rig({ pedCreateWrongSignature: true }); await r.connect();
  await r.spawnPed(P.lucia, 1); assert.equal((await r.idle()).spawn.result, 'build_mismatch');
  assert.equal(r.mock.writes, 0); assert.deepEqual(r.mock.calls, []); await r.stop();
});

test('ped queue rejection, allocation failure and incompatible components keep the player and release requests', async () => {
  for (const flag of ['pedQueueRejected', 'pedAllocFail', 'pedNoComponents']) {
    const r = await rig({ [flag]: true }); await r.connect(); const before = r.mock.u64(A.playerPed);
    await r.spawnPed(P.dog, 1); const s = await r.idle();
    assert.equal(s.spawn.result, flag === 'pedNoComponents' ? 'unconfirmed' : 'error');
    assert.equal(r.mock.u64(A.playerPed), before); assert.equal(r.mock.requests.size, 0);
    assert.equal(r.mock.pedBlocks.size, 0); assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('ped creation callback timeout does not switch or reuse its result storage', async () => {
  const r = await rig({ pedNeverCreated: true }); await r.connect(); const before = r.mock.u64(A.playerPed);
  await r.spawnPed(P.lucia, 1); const s = await r.idle(18000);
  assert.equal(s.spawn.result, 'unconfirmed'); assert.equal(r.mock.u64(A.playerPed), before);
  assert.ok(!names(r.mock).includes('PedSwitch')); assert.equal(r.mock.requests.size, 0);
  const firstBlock = r.mock.calls.find((c) => c.fn === 'PedCreateQueue').block;
  r.mock.opts.pedNeverCreated = false; await r.spawnPed(P.mandy, 1); assert.equal((await r.idle()).spawn.result, 'ok');
  assert.notEqual(r.mock.calls.filter((c) => c.fn === 'PedCreateQueue')[1].block, firstBlock);
  // A late callback only writes its retained heap state, never a later mailbox.
  r.mock.w64(firstBlock + 8n, 0xdeadbeefn); r.mock.w32(firstBlock + 16n, 1);
  assert.equal(r.mock.u64(A.playerPed), r.mock.peds[0].ent);
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('nearby switch uses script stub, confirms actual player and restores original', async () => {
  const r = await rig(); await r.connect(); const before = r.mock.u64(A.playerPed), pad = r.mock.u64(A.got);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Player changed');
  assert.notEqual(r.mock.u64(A.playerPed), before); assert.equal(r.mock.u64(A.got), pad);
  assert.equal(r.mock.calls.filter((c) => c.fn === 'PedSwitch').length, 1);
  assert.equal(r.mock.calls.find((c) => c.fn === 'PedSwitch').thread, 'script');
  assert.equal(r.mock.calls.find((c) => c.fn === 'PedSwitch').handle, 0xa0006, 'pool generation differs from component ID 0x60006');
  assert.ok(s.log.some((l) => /1 active others.*1 nearby/.test(l.t)));
  await r.post('/api/apply?id=gta6_ped_restore&opt=0'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'Original character restored');
  assert.equal(r.mock.u64(A.playerPed), before);
  assert.equal(r.mock.requests.size, 0); assert.deepEqual(r.mock.spawned, []);
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('restore before a switch and empty nearby pool make no writes', async () => {
  const r = await rig({ pedNoNearby: true }); await r.connect();
  await r.post('/api/apply?id=gta6_ped_restore&opt=0'); let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'No original character saved');
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'No nearby ped within 30 m');
  assert.equal(r.mock.writes, 0); assert.deepEqual(r.mock.calls, []); await r.stop();
});

test('ped helper signature mismatch blocks only the experimental switch before writes', async () => {
  const r = await rig({ pedWrongSignature: true }); const s = await r.connect(); assert.equal(s.game.verified, 1);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); const done = await r.idle();
  assert.equal(done.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Ped build check failed');
  assert.equal(r.mock.writes, 0); assert.deepEqual(r.mock.calls, []); await r.stop();
});

test('ped refusal, missing components, stale target and vehicle state retain current player', async () => {
  for (const flag of ['pedReject', 'pedNoComponents', 'pedStaleTarget', 'pedInVehicle', 'pedWrongRef']) {
    const r = await rig({ [flag]: true }); await r.connect(); const before = r.mock.u64(A.playerPed);
    await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); const s = await r.idle();
    assert.equal(r.mock.u64(A.playerPed), before); assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').cur, -1);
    assert.deepEqual(r.mock.errors, []); await r.stop();
  }
});

test('return refuses a recycled original; repeated switches retain the first original', async () => {
  const r = await rig(); await r.connect(); const pool = r.mock.u64(A.pedPool), controls = r.mock.u64(pool + 0x20n);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); await r.idle();
  r.mock.w32(controls + 5n * 4n, 0); const before = r.mock.u64(A.playerPed);
  await r.post('/api/apply?id=gta6_ped_restore&opt=0'); let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'Original unavailable/on vehicle');
  assert.equal(r.mock.u64(A.playerPed), before);
  r.mock.w32(controls + 5n * 4n, 0x800a0000);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); await r.idle();
  await r.post('/api/apply?id=gta6_ped_restore&opt=0'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'Already original character');
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('malformed pool and out-of-range candidate are refused before hook writes', async () => {
  const r = await rig(); await r.connect(); const pool = r.mock.u64(A.pedPool), objects = r.mock.u64(pool);
  r.mock.w32(pool + 12n, 8193);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Ped pool invalid');
  r.mock.w32(pool + 12n, 16); r.mock.setEntityPos(objects + 6n * 0x400n, [PLAYER_POS[0] + 40, PLAYER_POS[1], PLAYER_POS[2]]);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'No nearby ped within 30 m');
  assert.equal(r.mock.writes, 0); await r.stop();
});

test('paused script dispatch times out without switching; retry works', async () => {
  const r = await rig(); await r.connect(); const before = r.mock.u64(A.playerPed); r.mock.scriptsRunning = false;
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Ped call did not complete');
  assert.equal(r.mock.u64(A.playerPed), before);
  r.mock.scriptsRunning = true; await r.post('/api/apply?id=gta6_ped_nearby&opt=0'); s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Player changed');
  assert.deepEqual(r.mock.errors, []); await r.stop();
});

test('vehicle placement: anything unexpected leaves the vehicle alone and says so', async () => {
  // no vehicle pool pointer
  let r = await rig({ noPool: true }); await r.connect();
  await r.spawnVeh(H.heli); let s = await r.idle();
  assert.equal(s.spawn.result, 'floating');
  assert.deepEqual(r.mock.spawned, [H.heli]);
  assert.equal(r.mock.moves.length, 0);
  assert.equal(r.mock.requests.size, 0);
  assert.ok(s.log.some((l) => /not moved: vehicle pool not readable/.test(l.t)));
  await r.stop();
  // the game did not record a handle: nothing to move
  r = await rig(); r.mock.recordHandle = false; await r.connect();
  await r.spawnVeh(H.heli); s = await r.idle();
  assert.equal(s.spawn.result, 'unconfirmed'); assert.equal(r.mock.moves.length, 0);
  // no physics object: the matrix is still set, the sync is skipped
  r.mock.recordHandle = true; r.mock.noPhysics = true;
  await r.spawnVeh(H.bike); s = await r.idle();
  assert.equal(s.spawn.result, 'ok'); assert.equal(r.mock.moves.length, 1); assert.equal(r.mock.synced.length, 0);
  assert.equal(r.mock.locked, false);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('vehicle placement: a paused game after the spawn reports floating, and the next spawn still works', async () => {
  const r = await rig(); await r.connect();
  const realFrame = r.mock.cfunc.bind(r.mock);
  r.mock.cfunc = (target, a) => { const v = realFrame(target, a); if (target === A.release) r.mock.paused = true; return v; };   // pause right after the release
  await r.spawnVeh(H.heli); let s = await r.idle();
  assert.equal(s.spawn.result, 'floating');
  assert.equal(r.mock.requests.size, 0);
  r.mock.cfunc = realFrame; r.mock.paused = false;
  await r.spawnVeh(H.bike); s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
