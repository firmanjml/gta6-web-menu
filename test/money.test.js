// End-to-end tests: the cash HUD redraw.
// The real Linux build (dist/gta6-web-menu) talks to the simulated console (test/mock_ps5.js) over the ps5debug
// protocol and is driven through the HTTP API the page uses. See test/rig.js. Run with: make test
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { rig, names } = require('./rig.js');
const { A } = require('./mock_ps5.js');

test('manual cash redraw: discoverable Money action, script thread only, repeatable without changing quantities', async () => {
  const r = await rig();
  const s = await r.connect();
  const card = s.cards.find((c) => c.id === 'gta6_cash_redraw');
  assert.equal(card.name, 'Cash Update Hud (Experimental)');
  assert.equal(card.cat, 'Money');
  assert.equal(card.opts.length, 2);
  assert.equal(card.opts[0].name, 'Run');
  assert.equal(card.opts[1].name, 'Event only');
  assert.ok(!card.input);
  assert.ok(!names(r.mock).includes('CashRedraw'), 'connecting must not redraw');
  const pad = r.mock.u64(A.got);
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0');
  const done = await r.idle();
  assert.equal(done.cards.find((c) => c.id === card.id).cur, 0);
  assert.ok(done.log.some((l) => /cash refresh call completed/.test(l.t)));
  assert.ok(
    done.log.some((l) =>
      /cash bindings: dispatched; listeners 1; accepted combined=1 wallet=1 stash=1 other=1/.test(l.t),
    ),
  );
  assert.ok(
    done.log.some((l) => /cash event sample before: bridge 1, manager present, routes 3, pool 2\/256/.test(l.t)),
  );
  assert.ok(done.log.some((l) => /cash event sample after: bridge 1/.test(l.t)));
  assert.equal(r.mock.u64(A.got), pad, 'the redraw action does not install the pad hook');
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0');
  await r.idle();
  assert.deepEqual(
    r.mock.calls.filter((c) => c.fn === 'CashRedraw').map((c) => c.thread),
    ['script', 'script'],
  );
  assert.equal(r.mock.calls.filter((c) => c.fn === 'CashBindings').length, 2);
  await r.post('/api/apply?id=gta6_cash_redraw&opt=1');
  await r.idle();
  assert.equal(
    r.mock.calls.filter((c) => c.fn === 'CashBindings').length,
    2,
    'Event only retains the previous emitter path',
  );
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('manual cash redraw: missing inventory reports failure without marking the action completed', async () => {
  const r = await rig({ cashNoInventory: true });
  await r.connect();
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0');
  const s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cur, -1);
  assert.ok(s.log.some((l) => /no player inventory/.test(l.t)));
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('cash event bridge sample is read-only and reports disabled bridge without claiming HUD success', async () => {
  const r = await rig({ cashBridgeDisabled: true });
  await r.connect();
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0');
  const s = await r.idle();
  assert.ok(s.log.some((l) => /cash event sample before: bridge 0/.test(l.t)));
  assert.ok(s.log.some((l) => /cash bindings: bridge disabled/.test(l.t)));
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cur, -1);
  assert.equal(r.mock.read(A.cashGate, 1)[0], 0, 'diagnostics must not enable the global bridge');
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('cash binding refresh reports a missing listener instead of accepting mailbox completion as a refresh', async () => {
  const r = await rig({ cashNoListener: true });
  await r.connect();
  await r.post('/api/apply?id=gta6_cash_redraw&opt=0');
  const s = await r.idle();
  assert.ok(s.log.some((l) => /cash bindings: cash listener absent/.test(l.t)));
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cur, -1);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
