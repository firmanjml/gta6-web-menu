// End-to-end tests: connecting, the HTTP API, the memory-patch cards and how fast a press is answered.
// The real Linux build (dist/gta6-web-menu) talks to the simulated console (test/mock_ps5.js) over the ps5debug
// protocol and is driven through the HTTP API the page uses. See test/rig.js. Run with: make test
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const net = require('node:net');
const { spawn } = require('node:child_process');
const { rig, names, sleep, BIN, H, P } = require('./rig.js');
const { A } = require('./mock_ps5.js');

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

test('wrong game build: every card including the spawner is blocked, nothing is written', async () => {
  const r = await rig({ wrongBuild: true });
  const s = await r.connect();
  assert.equal(s.game.verified, -1);
  await r.spawnVeh(H.heli);
  await r.idle();
  await r.post('/api/apply?id=gta6_wanted&opt=3');
  await r.idle();
  await r.post('/api/apply?id=gta6_clock_pause');
  await r.idle();
  assert.equal(r.mock.writes, 0);
  assert.deepEqual(r.mock.spawned, []);
  await r.stop();
});

test('Live Mods cards still work through the ported engine', async () => {
  const r = await rig();
  await r.connect();
  // native call card: wanted level 3 = PLAYER_PED_ID, then SET_PLAYER_WANTED_LEVEL(ped, 3)
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=3')).status, 200);
  await r.idle();
  const wanted = r.mock.calls.find((c) => c.addr === 0x400000n + 0x6bb9f60n);
  assert.ok(wanted, 'SET_PLAYER_WANTED_LEVEL was called');
  assert.deepEqual(wanted.args.slice(0, 3), [0x60005n, 0n, 3n]);
  // the six-star option
  const wc = (await r.state()).cards.find((c) => c.id === 'gta6_wanted');
  assert.equal(wc.opts.length, 7);
  assert.equal(wc.opts[6].name, '★★★★★★');
  r.mock.calls.length = 0;
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=6')).status, 200);
  await r.idle();
  assert.deepEqual(names(r.mock), ['SetWantedPointCeiling', 'SetPlayerWanted']);
  assert.equal(r.mock.wantedStars, 6);
  // None now runs ordinary wanted-zero, full record reset and observer reset on the script entry.
  r.mock.calls.length = 0;
  assert.equal((await r.post('/api/apply?id=gta6_wanted&opt=0')).status, 200);
  await r.idle();
  const clr = r.mock.calls.find((c) => c.fn === 'SetPlayerWanted');
  assert.ok(clr, 'SetPlayerWanted was called');
  assert.equal(clr.level, 0n);
  assert.deepEqual(clr.flags, [1n, 1n, 1n]);
  assert.ok(!r.mock.calls.some((c) => c.addr === 0x400000n + 0x6bb9f60n), 'the native is no longer used for None');
  assert.equal(clr.thread, 'script');
  assert.ok(r.mock.calls.some((c) => c.fn === 'WantedFullReset'));
  assert.equal(r.mock.wantedRecords, 0);
  assert.equal((await r.state()).cards.find((c) => c.id === 'gta6_wanted').opts[0].name, '0');
  // number input card: set time 08:30 -> the clock read back in the card state
  await r.post('/api/apply?id=gta6_time_set&opt=0&value=510');
  let s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_time_set').text, '08:30');
  // checkbox card: freeze time on, then off
  await r.post('/api/apply?id=gta6_clock_pause');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_clock_pause').status, 'on');
  assert.equal(r.mock.read(0x400000n + 0xc354ba0n, 1)[0], 1);
  await r.post('/api/off?id=gta6_clock_pause');
  s = await r.idle();
  assert.equal(s.cards.find((c) => c.id === 'gta6_clock_pause').status, 'off');
  // list card: clock speed x2
  await r.post('/api/apply?id=gta6_clock_speed&opt=3');
  s = await r.idle();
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
  assert.equal((await r.spawnVeh(H.heli)).status, 409); // not connected
  assert.equal((await r.post('/api/connect?host=example.com')).status, 400);
  const page = await fetch(r.url + '/');
  assert.equal(page.status, 200);
  assert.match(await page.text(), /GTA VI Web Menu/);
  for (const p of [
    '/app.js',
    '/style.css',
    '/manifest.webmanifest',
    '/sw.js',
    '/icon.svg',
    '/icon-192.png',
    '/icon-512.png',
  ])
    assert.equal((await fetch(r.url + p)).status, 200, p);
  assert.equal((await fetch(r.url + '/../etc/passwd')).status, 404);
  await r.stop();
  const r2 = await rig({ noGame: true });
  await r2.post('/api/connect');
  const s = await r2.idle();
  assert.equal(s.connected, 0);
  assert.ok(s.log.some((l) => /game is not/.test(l.t)));
  await r2.stop();
});

test('a second instance on the same port replaces the first (payload sent twice)', async () => {
  const r = await rig();
  const port = new URL(r.url).port;
  const second = spawn(BIN, ['127.0.0.1', port], {
    env: { ...process.env, GTA6_DEBUG_PORT: String(r.mock.port) },
    stdio: 'ignore',
  });
  await new Promise((res) => r.proc.once('exit', res));
  let ok = false;
  for (let i = 0; i < 100 && !ok; i++) {
    try {
      ok = (await r.state()).app.name === 'GTA VI Web Menu';
    } catch {
      await sleep(50);
    }
  }
  assert.ok(ok, 'the new instance took over the port');
  second.kill('SIGKILL');
  await new Promise((res) => second.once('exit', res));
  await r.stop();
});

// ---------- experimental switch to an existing nearby ped ----------
test('player actions, Money redraw and the ped catalog are available without an Experimental menu', async () => {
  const r = await rig();
  const s = await r.connect();
  assert.equal(s.cards.find((c) => c.id === 'gta6_cash_redraw').cat, 'Money');
  assert.ok(s.cards.every((c) => c.cat !== 'Experimental'));
  for (const id of ['gta6_ped_spawn', 'gta6_ped_nearby', 'gta6_ped_restore'])
    assert.equal(s.cards.find((c) => c.id === id).cat, 'Player');
  assert.equal(s.cards.find((c) => c.type === 'pspawn').nveh, 610);
  const catalog = await r.get('/api/vehicles');
  assert.equal(catalog.filter((v) => v.card === 'gta6_ped_spawn').length, 610);
  assert.equal((await r.spawnPed(P.dog)).status, 400);
  assert.equal(r.mock.writes, 0);
  await r.stop();
});

// ---------- latency: a press is answered with its result, and a repeated action only does the work itself ----------
test('a press with wait=1 is answered with the finished state: nothing to poll for', async () => {
  const r = await rig();
  const s0 = await r.connect();
  assert.ok(Number.isInteger(s0.rev) && Number.isInteger(s0.boot));
  const x = await r.post('/api/apply?id=gta6_wanted&opt=3&wait=1&since=' + s0.seq);
  assert.equal(x.status, 200);
  assert.equal(x.body.ok, true);
  const s = x.body.state;
  assert.equal(s.busy, 0);
  assert.ok(s.rev > s0.rev);
  assert.equal(s.boot, s0.boot);
  assert.ok(s.log.length && s.log.every((l) => l.n > s0.seq));
  assert.ok(s.log.some((l) => /Done\./.test(l.t)));
  assert.ok(r.mock.calls.length > 0); // the game call ran before the answer was sent
  assert.deepEqual((await r.post('/api/apply?id=gta6_wanted&opt=2')).body, { ok: true }); // without wait: as before
  await r.idle();
  // a refused request is answered at once, with or without wait
  assert.equal((await r.post('/api/apply?id=nope&wait=1')).status, 400);
  // a job longer than the wait: answered with busy=1, and a long poll then reports the end without a polling delay
  r.mock.loadMs = 2600;
  const sp = await r.post(`/api/spawn?id=gta6_vehicle_spawn&hash=${H.bike}&wait=1`);
  assert.equal(sp.body.state.busy, 1);
  let st = sp.body.state;
  const t0 = Date.now();
  while (st.busy) st = await r.get(`/api/state?rev=${st.rev}&wait=8000`);
  assert.equal(st.spawn.result, 'ok');
  assert.ok(Date.now() - t0 < 3000);
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});

test('long poll: silent while nothing changes, answers the moment a job starts', async () => {
  const r = await rig();
  const s0 = await r.connect();
  let t0 = Date.now();
  const same = await r.get(`/api/state?rev=${s0.rev}&wait=400`);
  assert.equal(same.rev, s0.rev);
  assert.ok(Date.now() - t0 >= 350);
  t0 = Date.now();
  const stale = await r.get(`/api/state?rev=${s0.rev - 1}&wait=5000`); // already behind: no wait
  assert.equal(stale.rev, s0.rev);
  assert.ok(Date.now() - t0 < 300);
  const watching = r.get(`/api/state?rev=${s0.rev}&wait=8000`);
  await sleep(100);
  t0 = Date.now();
  await r.post('/api/apply?id=gta6_heal&opt=0');
  const seen = await watching;
  assert.ok(seen.rev > s0.rev);
  assert.ok(Date.now() - t0 < 1000);
  await r.idle();
  await r.stop();
});

test('keep-alive: several requests on one connection; Connection: close is honoured', async () => {
  const r = await rig();
  const port = Number(new URL(r.url).port);
  const talk = (lines) =>
    new Promise((res, rej) => {
      const s = net.connect(port, '127.0.0.1');
      let buf = Buffer.alloc(0);
      const got = [];
      s.on('data', (d) => {
        buf = Buffer.concat([buf, d]);
        for (;;) {
          const h = buf.indexOf('\r\n\r\n');
          if (h < 0) return;
          const head = buf.subarray(0, h).toString();
          const len = Number(/content-length: (\d+)/i.exec(head)[1]);
          if (buf.length < h + 4 + len) return;
          got.push({ head, body: buf.subarray(h + 4, h + 4 + len).toString() });
          buf = buf.subarray(h + 4 + len);
          if (got.length < lines.length) s.write(lines[got.length]);
        }
      });
      s.on('close', () => res(got));
      s.on('error', rej);
      s.write(lines[0]);
    });
  const req = (m, p, extra = '') => `${m} ${p} HTTP/1.1\r\nHost: x\r\nX-Live-Remote: 1\r\n${extra}\r\n`;
  const got = await talk([
    req('GET', '/api/state'),
    req('POST', '/api/disconnect', 'Content-Length: 0\r\n'),
    req('GET', '/api/state', 'Connection: close\r\n'),
  ]);
  assert.equal(got.length, 3);
  assert.match(got[0].head, /Connection: keep-alive/);
  assert.match(got[1].head, /Connection: keep-alive/);
  assert.match(got[2].head, /Connection: close/);
  assert.equal(JSON.parse(got[0].body).connected, 0);
  assert.deepEqual(JSON.parse(got[1].body), { ok: true });
  // HTTP/1.0 and requests with a body are answered and then closed
  const old = await talk([`GET /api/state HTTP/1.0\r\n\r\n`]);
  assert.equal(old.length, 1);
  assert.match(old[0].head, /Connection: close/);
  await r.stop();
});

test('a repeated action does not check the hooks and stubs again; a failed call makes the next one check again', async () => {
  const r = await rig();
  const s0 = await r.connect();
  const card = s0.cards.find((c) => c.id === 'gta6_give_weapon');
  const k = card.opts.find((o) => o.item === 'weapon_pistol_military').k;
  const give = async () => {
    await r.post(`/api/apply?id=gta6_give_weapon&opt=${k}`);
    return r.idle();
  };
  let s = await give();
  assert.ok(s.log.some((l) => /weapon grant stub installed/.test(l.t)));
  const stub = r.mock.read(A.weaponStub, 857);
  // second time: only the mailbox is written (arguments, results, header, flag); far fewer commands than the first
  let w0 = r.mock.writes,
    c0 = r.mock.cmds;
  s = await give();
  assert.equal(r.mock.writes - w0, 4);
  assert.ok(r.mock.cmds - c0 < 30, `commands: ${r.mock.cmds - c0}`);
  assert.equal(s.cards.find((c) => c.id === card.id).text, 'Request accepted');
  assert.equal(r.mock.calls.length, 2);
  // the call times out (no script runs), and meanwhile the stub disappears: the next action must notice and write it again
  r.mock.scriptsRunning = false;
  s = await give();
  assert.ok(s.log.some((l) => /Failed/.test(l.t)));
  assert.equal(r.mock.calls.length, 2);
  r.mock.write(A.weaponStub, Buffer.alloc(857));
  r.mock.scriptsRunning = true;
  const seq = s.seq;
  s = await give();
  assert.ok(
    (await r.get('/api/state')).log.filter((l) => l.n > seq).some((l) => /weapon grant stub installed/.test(l.t)),
  );
  assert.ok(r.mock.read(A.weaponStub, 857).equals(stub));
  assert.equal(r.mock.calls.length, 3);
  // a reconnect starts a new session too: a stub that changed while disconnected is refused, not trusted
  await r.post('/api/disconnect');
  await r.idle();
  r.mock.write(A.weaponStub, Buffer.from([0x90]));
  await r.connect();
  w0 = r.mock.writes;
  s = await give();
  assert.equal(r.mock.writes, w0);
  assert.equal(r.mock.calls.length, 3);
  assert.ok(s.log.some((l) => /Failed/.test(l.t)));
  assert.deepEqual(r.mock.errors, []);
  await r.stop();
});
