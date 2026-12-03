// End-to-end tests: ped models (create and become), become a nearby ped, return to the original character.
// The real Linux build (dist/gta6-web-menu) talks to the simulated console (test/mock_ps5.js) over the ps5debug
// protocol and is driven through the HTTP API the page uses. See test/rig.js. Run with: make test
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { rig, names, P } = require('./rig.js');
const { PLAYER_POS, A } = require('./mock_ps5.js');

test('selected ped model: create the requested model, switch to its exact callback entity, then restore', async () => {
  const r = await rig();
  await r.connect();
  const before = r.mock.u64(A.playerPed);
  assert.equal((await r.spawnPed(P.mandy, 1)).status, 200);
  const s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.peds.length, 1);
  assert.equal(r.mock.peds[0].hash, P.mandy);
  assert.equal(
    r.mock.calls.find((c) => c.fn === 'PedSwitch').handle,
    0xa0007,
    'must select the created ped, not the nearest existing slot 6',
  );
  assert.equal(r.mock.u64(A.playerPed), r.mock.peds[0].ent);
  assert.equal(r.mock.requests.size, 0);
  assert.equal(r.mock.pedBlocks.size, 0);
  assert.ok(names(r.mock).indexOf('PedHostRelease') < names(r.mock).indexOf('StreamRelease'));
  assert.ok(s.log.some((l) => /selected model created and current player verified/.test(l.t)));
  await r.post('/api/apply?id=gta6_ped_restore&opt=0');
  await r.idle();
  assert.equal(r.mock.u64(A.playerPed), before);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('ped models reject legacy flags and unknown hashes before writes', async () => {
  const r = await rig();
  await r.connect();
  for (const flags of [0, 2, 31]) assert.equal((await r.spawnPed(P.dog, flags)).status, 400);
  assert.equal((await r.spawnPed('DEADBEEFDEADBEEF', 1)).status, 400);
  assert.equal((await r.spawnPed(P.cat, 1)).status, 200);
  assert.equal((await r.idle()).spawn.result, 'unknown_model');
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.calls, []);
  await r.stop();
});

test('ped creation signature mismatch refuses before streaming or writes', async () => {
  const r = await rig({ pedCreateWrongSignature: true });
  await r.connect();
  await r.spawnPed(P.lucia, 1);
  assert.equal((await r.idle()).spawn.result, 'build_mismatch');
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.calls, []);
  await r.stop();
});

test('ped queue rejection, allocation failure and incompatible components keep the player and release requests', async () => {
  for (const flag of ['pedQueueRejected', 'pedAllocFail', 'pedNoComponents']) {
    const r = await rig({ [flag]: true });
    await r.connect();
    const before = r.mock.u64(A.playerPed);
    await r.spawnPed(P.dog, 1);
    const s = await r.idle();
    assert.equal(s.spawn.result, flag === 'pedNoComponents' ? 'unconfirmed' : 'error');
    assert.equal(r.mock.u64(A.playerPed), before);
    assert.equal(r.mock.requests.size, 0);
    assert.equal(r.mock.pedBlocks.size, 0);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('ped creation callback timeout does not switch or reuse its result storage', async () => {
  const r = await rig({ pedNeverCreated: true });
  await r.connect();
  const before = r.mock.u64(A.playerPed);
  await r.spawnPed(P.lucia, 1);
  const s = await r.idle(18000);
  assert.equal(s.spawn.result, 'unconfirmed');
  assert.equal(r.mock.u64(A.playerPed), before);
  assert.ok(!names(r.mock).includes('PedSwitch'));
  assert.equal(r.mock.requests.size, 0);
  const firstBlock = r.mock.calls.find((c) => c.fn === 'PedCreateQueue').block;
  r.mock.opts.pedNeverCreated = false;
  await r.spawnPed(P.mandy, 1);
  assert.equal((await r.idle()).spawn.result, 'ok');
  assert.notEqual(r.mock.calls.filter((c) => c.fn === 'PedCreateQueue')[1].block, firstBlock);
  // A late callback only writes its retained heap state, never a later mailbox.
  r.mock.w64(firstBlock + 8n, 0xdeadbeefn);
  r.mock.w32(firstBlock + 16n, 1);
  assert.equal(r.mock.u64(A.playerPed), r.mock.peds[0].ent);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('nearby switch uses script stub, confirms actual player and restores original', async () => {
  const r = await rig();
  await r.connect();
  const before = r.mock.u64(A.playerPed),
    pad = r.mock.u64(A.got);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Player changed');
  assert.notEqual(r.mock.u64(A.playerPed), before);
  assert.equal(r.mock.u64(A.got), pad);
  assert.equal(r.mock.calls.filter((c) => c.fn === 'PedSwitch').length, 1);
  assert.equal(r.mock.calls.find((c) => c.fn === 'PedSwitch').thread, 'script');
  assert.equal(
    r.mock.calls.find((c) => c.fn === 'PedSwitch').handle,
    0xa0006,
    'pool generation differs from component ID 0x60006',
  );
  assert.ok(s.log.some((l) => /1 active others.*1 nearby/.test(l.t)));
  await r.post('/api/apply?id=gta6_ped_restore&opt=0');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'Original character restored');
  assert.equal(r.mock.u64(A.playerPed), before);
  assert.equal(r.mock.requests.size, 0);
  assert.deepEqual(r.mock.spawned, []);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('restore before a switch and empty nearby pool make no writes', async () => {
  const r = await rig({ pedNoNearby: true });
  await r.connect();
  await r.post('/api/apply?id=gta6_ped_restore&opt=0');
  let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'No original character saved');
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'No nearby ped within 30 m');
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.calls, []);
  await r.stop();
});

test('ped helper signature mismatch blocks only the experimental switch before writes', async () => {
  const r = await rig({ pedWrongSignature: true });
  const s = await r.connect();
  assert.equal(s.game.verified, 1);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  const done = await r.idle();
  assert.equal(done.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Ped build check failed');
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.calls, []);
  await r.stop();
});

test('ped refusal, missing components, stale target and vehicle state retain current player', async () => {
  for (const flag of ['pedReject', 'pedNoComponents', 'pedStaleTarget', 'pedInVehicle', 'pedWrongRef']) {
    const r = await rig({ [flag]: true });
    await r.connect();
    const before = r.mock.u64(A.playerPed);
    await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
    const s = await r.idle();
    assert.equal(r.mock.u64(A.playerPed), before);
    assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').cur, -1);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('return refuses a recycled original; repeated switches retain the first original', async () => {
  const r = await rig();
  await r.connect();
  const pool = r.mock.u64(A.pedPool),
    controls = r.mock.u64(pool + 0x20n);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  await r.idle();
  r.mock.w32(controls + 5n * 4n, 0);
  const before = r.mock.u64(A.playerPed);
  await r.post('/api/apply?id=gta6_ped_restore&opt=0');
  let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'Original unavailable/on vehicle');
  assert.equal(r.mock.u64(A.playerPed), before);
  r.mock.w32(controls + 5n * 4n, 0x800a0000);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  await r.idle();
  await r.post('/api/apply?id=gta6_ped_restore&opt=0');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_restore').text, 'Already original character');
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('malformed pool and out-of-range candidate are refused before hook writes', async () => {
  const r = await rig();
  await r.connect();
  const pool = r.mock.u64(A.pedPool),
    objects = r.mock.u64(pool);
  r.mock.w32(pool + 12n, 8193);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Ped pool invalid');
  r.mock.w32(pool + 12n, 16);
  r.mock.setEntityPos(objects + 6n * 0x400n, [PLAYER_POS[0] + 40, PLAYER_POS[1], PLAYER_POS[2]]);
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'No nearby ped within 30 m');
  assert.equal(r.mock.writes, 0);
  await r.stop();
});

test('paused script dispatch times out without switching; retry works', async () => {
  const r = await rig();
  await r.connect();
  const before = r.mock.u64(A.playerPed);
  r.mock.scriptsRunning = false;
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Ped call did not complete');
  assert.equal(r.mock.u64(A.playerPed), before);
  r.mock.scriptsRunning = true;
  await r.post('/api/apply?id=gta6_ped_nearby&opt=0');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_ped_nearby').text, 'Player changed');
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
