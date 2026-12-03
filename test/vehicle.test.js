// End-to-end tests: the vehicle spawner: model loading, the spawn, the release and moving the vehicle.
// The real Linux build (dist/gta6-web-menu) talks to the simulated console (test/mock_ps5.js) over the ps5debug
// protocol and is driven through the HTTP API the page uses. See test/rig.js. Run with: make test
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { rig, names, sleep, H } = require('./rig.js');
const { THUNK, BATCH, PLAYER_POS, A } = require('./mock_ps5.js');

test('spawn: request, wait until ready, spawn, release', async () => {
  const r = await rig();
  await r.connect();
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
  assert.equal(r.mock.moves.length, 1);
  assert.equal(r.mock.moves[0].locked, true);
  assert.deepEqual(r.mock.moves[0].flags, [1n, 1n, 0n]);
  assert.equal(r.mock.synced.length, 1, 'vehicle physics synced');
  assert.equal(r.mock.locked, false, 'script lock released');
  assert.ok(r.mock.read(A.batch, BATCH.length).equals(BATCH), 'batch stub bytes in game memory');
  assert.ok(s.log.some((l) => /moved in front of you/.test(l.t)));
  await r.stop();
});

test('spawn: a model found through the secondary table works too; a second spawn reuses the stub', async () => {
  const r = await rig();
  await r.connect();
  await r.spawnVeh(H.boat);
  let s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  await r.spawnVeh(H.bike);
  s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.deepEqual(r.mock.spawned, [H.boat, H.bike]);
  assert.equal(r.mock.requests.size, 0);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('the page stays responsive during a slow load and sees progress', async () => {
  const r = await rig();
  r.mock.loadMs = 1500;
  await r.connect();
  await r.spawnVeh(H.heli);
  let maxMs = 0,
    sawLoading = false,
    slowest = 0;
  for (;;) {
    const t0 = Date.now();
    const s = await r.state();
    slowest = Math.max(slowest, Date.now() - t0);
    if (s.spawn.phase === 'loading') {
      sawLoading = true;
      maxMs = Math.max(maxMs, s.spawn.ms);
    }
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
  const r = await rig();
  r.mock.loadMs = 700;
  await r.connect();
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
  const r = await rig();
  r.mock.neverLoad = true;
  await r.connect();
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
  const r = await rig();
  await r.connect();
  await r.spawnVeh(H.amb);
  let s = await r.idle();
  assert.equal(s.spawn.result, 'unknown_model');
  await r.spawnVeh(H.bus);
  s = await r.idle();
  assert.equal(s.spawn.result, 'unknown_model');
  assert.equal(r.mock.writes, 0);
  assert.equal(r.mock.calls.length, 0);
  assert.equal((await r.spawnVeh('DEADBEEFDEADBEEF')).status, 400, 'hashes outside the list are rejected');
  await r.stop();
});

test('game paused: clear result, no leak, works after unpausing', async () => {
  const r = await rig();
  await r.connect();
  r.mock.paused = true;
  await r.spawnVeh(H.heli);
  let s = await r.idle();
  assert.equal(s.spawn.result, 'not_picked_up');
  assert.deepEqual(r.mock.spawned, []);
  r.mock.paused = false;
  await r.spawnVeh(H.heli);
  s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.requests.size, 0);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('game pauses in the middle of a load: the request is released by the next spawn', async () => {
  const r = await rig();
  r.mock.loadMs = 2500;
  await r.connect();
  await r.spawnVeh(H.heli);
  await sleep(600);
  r.mock.paused = true;
  let s = await r.idle();
  assert.equal(s.spawn.result, 'not_picked_up');
  assert.equal(r.mock.requests.size, 1, 'the request could not be released while paused');
  r.mock.paused = false;
  r.mock.loadMs = 200;
  await r.spawnVeh(H.bike);
  s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.requests.size, 0, 'old and new request both released');
  assert.deepEqual(
    names(r.mock).filter((n) => !n.startsWith('StreamReady') && n !== 'native' && n !== 'batch'),
    ['StreamRequest', 'StreamRelease', 'StreamRequest', 'SpawnVehicle', 'StreamRelease'],
  );
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('remote killed mid-spawn: a new instance releases the leftover request first', async () => {
  const r1 = await rig();
  r1.mock.loadMs = 3000;
  await r1.connect();
  await r1.spawnVeh(H.heli);
  await sleep(500);
  r1.proc.kill('SIGKILL');
  await new Promise((res) => r1.proc.once('exit', res));
  assert.equal(r1.mock.requests.size, 1);
  await sleep(100);
  r1.mock.loadMs = 200;
  const r2 = await rig({}, r1.mock);
  await r2.connect();
  await r2.spawnVeh(H.bike);
  const s = await r2.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r1.mock.requests.size, 0);
  assert.deepEqual(r1.mock.errors, []);
  await r2.stop();
  await r1.stop();
});

test('Basic Menu checks: cheat table mismatch and missing player stop the spawn before any write', async () => {
  let r = await rig({ badCheatTable: true });
  await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'build_mismatch');
  assert.equal(r.mock.writes, 0);
  await r.stop();
  r = await rig({ noPlayer: true });
  await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'not_in_game');
  assert.equal(r.mock.writes, 0);
  await r.stop();
});

test('call stub area already used by something else: refuses, leaves it untouched', async () => {
  const r = await rig({ thunkAreaUsed: true });
  await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'error');
  assert.equal(r.mock.read(A.thunk, 8).toString('hex'), 'cccccccccccccccc');
  assert.deepEqual(r.mock.spawned, []);
  await r.stop();
});

test('spawn call ran but the game recorded no vehicle: reported as unconfirmed, still released', async () => {
  const r = await rig();
  r.mock.recordHandle = false;
  await r.connect();
  await r.spawnVeh(H.heli);
  assert.equal((await r.idle()).spawn.result, 'unconfirmed');
  assert.equal(r.mock.requests.size, 0);
  await r.stop();
});

test('vehicle placement: anything unexpected leaves the vehicle alone and says so', async () => {
  // no vehicle pool pointer
  let r = await rig({ noPool: true });
  await r.connect();
  await r.spawnVeh(H.heli);
  let s = await r.idle();
  assert.equal(s.spawn.result, 'floating');
  assert.deepEqual(r.mock.spawned, [H.heli]);
  assert.equal(r.mock.moves.length, 0);
  assert.equal(r.mock.requests.size, 0);
  assert.ok(s.log.some((l) => /not moved: vehicle pool not readable/.test(l.t)));
  await r.stop();
  // the game did not record a handle: nothing to move
  r = await rig();
  r.mock.recordHandle = false;
  await r.connect();
  await r.spawnVeh(H.heli);
  s = await r.idle();
  assert.equal(s.spawn.result, 'unconfirmed');
  assert.equal(r.mock.moves.length, 0);
  // no physics object: the matrix is still set, the sync is skipped
  r.mock.recordHandle = true;
  r.mock.noPhysics = true;
  await r.spawnVeh(H.bike);
  s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.equal(r.mock.moves.length, 1);
  assert.equal(r.mock.synced.length, 0);
  assert.equal(r.mock.locked, false);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('vehicle placement: a paused game after the spawn reports floating, and the next spawn still works', async () => {
  const r = await rig();
  await r.connect();
  const realFrame = r.mock.cfunc.bind(r.mock);
  r.mock.cfunc = (target, a) => {
    const v = realFrame(target, a);
    if (target === A.release) r.mock.paused = true;
    return v;
  }; // pause right after the release
  await r.spawnVeh(H.heli);
  let s = await r.idle();
  assert.equal(s.spawn.result, 'floating');
  assert.equal(r.mock.requests.size, 0);
  r.mock.cfunc = realFrame;
  r.mock.paused = false;
  await r.spawnVeh(H.bike);
  s = await r.idle();
  assert.equal(s.spawn.result, 'ok');
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
