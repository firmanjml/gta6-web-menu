// End-to-end tests: wanted level: six stars and None.
// The real Linux build (dist/gta6-web-menu) talks to the simulated console (test/mock_ps5.js) over the ps5debug
// protocol and is driven through the HTTP API the page uses. See test/rig.js. Run with: make test
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { rig, names } = require('./rig.js');
const { A } = require('./mock_ps5.js');

test('six stars: raise the 17010 point ceiling to the real sixth threshold and verify engine readback', async () => {
  const r = await rig();
  await r.connect();
  const pad = r.mock.u64(A.got);
  const scratch = Buffer.from('cd'.repeat(48), 'hex');
  r.mock.write(A.mailbox + 0x90n, scratch);
  await r.post('/api/apply?id=gta6_wanted&opt=6');
  const state = await r.idle();
  assert.deepEqual(names(r.mock), ['SetWantedPointCeiling', 'SetPlayerWanted']);
  assert.equal(r.mock.calls[0].points, 17011);
  assert.equal(r.mock.calls[0].thread, 'script');
  assert.equal(r.mock.wantedStars, 6);
  assert.equal(r.mock.wantedPoints, 17011);
  assert.ok(state.log.some((entry) => /six stars verified: 6 stars, 17011 points/.test(entry.t)));
  assert.ok(r.mock.read(A.mailbox + 0x90n, 48).equals(scratch));
  assert.equal(r.mock.u64(A.got), pad);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('six stars: wrong helper, occupied cave and missing player refuse before writes', async () => {
  for (const flag of ['wantedSixWrongSignature', 'wantedSixCaveUsed', 'noPlayer']) {
    const r = await rig({ [flag]: true });
    await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=6');
    const state = await r.idle();
    assert.equal(r.mock.writes, 0, flag);
    assert.deepEqual(r.mock.calls, []);
    assert.ok(
      state.log.some((entry) => /Failed/.test(entry.t)),
      flag,
    );
    await r.stop();
  }
});

test('six stars: changed thresholds, rejected ceiling, clamped level and paused scripts never report verified', async () => {
  for (const flag of ['wantedSixBadThreshold', 'wantedSixCapRejected', 'wantedSixStuck', 'paused']) {
    const r = await rig({ [flag]: true });
    await r.connect();
    if (flag === 'paused') r.mock.scriptsRunning = false;
    await r.post('/api/apply?id=gta6_wanted&opt=6');
    const state = await r.idle();
    assert.ok(
      state.log.some((entry) => /Failed/.test(entry.t)),
      flag,
    );
    assert.ok(!state.log.some((entry) => /six stars verified/.test(entry.t)), flag);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('wanted None: clear stored search records even when stars were already zero; keep streaming scratch intact', async () => {
  const r = await rig();
  await r.connect();
  const pad = r.mock.u64(A.got);
  r.mock.wantedStars = r.mock.wantedPoints = 0;
  const scratch = Buffer.from('1234567890abcdef'.repeat(6), 'hex');
  r.mock.write(A.mailbox + 0x90n, scratch);
  await r.post('/api/apply?id=gta6_wanted&opt=0');
  const s = await r.idle();
  assert.deepEqual(names(r.mock), ['SetPlayerWanted', 'WantedFullReset', 'WantedObservers', 'WantedRecognitionQuery']);
  assert.ok(s.log.some((l) => /local appearance flags remaining 0\/6; witness reports 0/.test(l.t)));
  assert.ok(s.log.some((l) => /tracked recognition associations: none reported/.test(l.t)));
  assert.equal(r.mock.wantedRecords, 0);
  assert.equal(r.mock.u64(A.got), pad, 'no pad hook needed');
  assert.ok(r.mock.read(A.mailbox + 0x90n, scratch.length).equals(scratch));
  assert.ok(s.log.some((l) => /empty search records verified/.test(l.t)));
  assert.ok(s.log.some((l) => /appearance HUD effect needs console testing/.test(l.t)));
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('wanted None: signature mismatch, missing player and occupied cave refuse without game calls', async () => {
  for (const flag of [
    'wantedWrongSignature',
    'wantedWrongQuerySignature',
    'wantedBadPool',
    'noPlayer',
    'wantedCaveUsed',
  ]) {
    const r = await rig({ [flag]: true });
    await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=0');
    const s = await r.idle();
    assert.equal(r.mock.writes, 0);
    assert.deepEqual(r.mock.calls, []);
    assert.ok(s.log.some((l) => /Failed/.test(l.t)));
    assert.equal(r.mock.wantedRecords, 3);
    await r.stop();
  }
});

test('wanted None: retained records or missing component never report a verified reset', async () => {
  for (const flag of ['wantedRetainRecords', 'wantedMissingComponent']) {
    const r = await rig({ [flag]: true });
    await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=0');
    const s = await r.idle();
    assert.ok(s.log.some((l) => /reset not verified/.test(l.t)));
    assert.ok(!s.log.some((l) => /empty search records verified/.test(l.t)));
    assert.equal(r.mock.wantedRecords, 3);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('wanted None: retained local appearance, witness reports, tracked recognition or recycled identity fail verification', async () => {
  for (const [flag, message] of [
    ['wantedRetainAppearance', /local appearance flags remaining 6\/6/],
    ['wantedRetainReports', /witness reports 6/],
    ['wantedRetainTracked', /tracked recognition associations: still present/],
    ['wantedChangeGeneration', /recognition reset not verified after readback/],
  ]) {
    const r = await rig({ [flag]: true });
    await r.connect();
    await r.post('/api/apply?id=gta6_wanted&opt=0');
    const s = await r.idle();
    assert.ok(
      s.log.some((l) => message.test(l.t)),
      flag,
    );
    assert.ok(
      s.log.some((l) => /Failed/.test(l.t)),
      flag,
    );
    assert.ok(!s.log.some((l) => /empty search records verified/.test(l.t)), flag);
    assert.deepEqual(r.mock.errors, []);
    await r.stop();
  }
});

test('wanted None: script timeout does not claim success or clear records; retry works', async () => {
  const r = await rig();
  await r.connect();
  r.mock.scriptsRunning = false;
  await r.post('/api/apply?id=gta6_wanted&opt=0');
  let s = await r.idle();
  assert.ok(s.log.some((l) => /reset unconfirmed/.test(l.t)));
  assert.equal(r.mock.wantedRecords, 3);
  assert.deepEqual(r.mock.calls, []);
  r.mock.scriptsRunning = true;
  await r.post('/api/apply?id=gta6_wanted&opt=0');
  s = await r.idle();
  assert.ok(s.log.some((l) => /empty search records verified/.test(l.t)));
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
