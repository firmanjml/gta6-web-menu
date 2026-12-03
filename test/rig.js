// Shared by the end-to-end tests: starts the real Linux build (dist/gta6-web-menu) next to a simulated
// console (test/mock_ps5.js) and drives it through the HTTP API the page uses.
'use strict';
const { after } = require('node:test');
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const net = require('node:net');
const fs = require('node:fs');
const path = require('node:path');
const { MockPs5, A, THUNK, BATCH, PLAYER_POS } = require('./mock_ps5.js');

const BIN = path.join(__dirname, '..', 'dist', 'gta6-web-menu');
const SPAWNER = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', 'vehicle_spawner.json'), 'utf8')).mods[0];
const hashOf = (model) => SPAWNER.vehicles.find((v) => v.model === model).hash;
const H = {
  heli: hashOf('annihilator'),
  boat: hashOf('jetmax'),
  bike: hashOf('sanchez'),
  bus: hashOf('airbus'),
  amb: hashOf('ambulance'),
};
const PEDS = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', 'ped_spawner.json'), 'utf8')).mods[0];
const pedHash = (model) => PEDS.peds.find((v) => v.model === model).hash;
const P = {
  lucia: pedHash('player_story000_00'),
  mandy: pedHash('cs_mandy'),
  dog: pedHash('crm_dog_boxer_m_00'),
  cat: pedHash('crm_cat_feral_m_00'),
};
const MODELS = [
  { hash: P.lucia, where: 'main' },
  { hash: P.mandy, where: 'alt' },
  { hash: P.dog, where: 'main' },
  { hash: H.heli, where: 'main' },
  { hash: H.boat, where: 'alt' },
  { hash: H.bike, where: 'main' },
  { hash: H.bus, where: 'excluded' },
];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const live = new Set();
after(async () => {
  for (const x of live) await x.stop();
});

function freePort() {
  return new Promise((res) => {
    const s = net.createServer();
    s.listen(0, '127.0.0.1', () => {
      const p = s.address().port;
      s.close(() => res(p));
    });
  });
}

// starts a mock console and a remote connected to nothing yet
async function rig(opts = {}, existingMock = null) {
  const mock = existingMock || new MockPs5({ models: MODELS, ...opts });
  if (!existingMock) await mock.listen();
  const port = await freePort();
  const proc = spawn(BIN, ['127.0.0.1', String(port)], {
    env: { ...process.env, GTA6_DEBUG_PORT: String(mock.port) },
    stdio: ['ignore', 'ignore', 'pipe'],
  });
  let log = '';
  proc.stderr.on('data', (d) => {
    log += d;
  });
  const url = `http://127.0.0.1:${port}`;
  const r = {
    mock,
    proc,
    url,
    log: () => log,
    get: async (p) => (await fetch(url + p)).json(),
    post: async (p, headers = { 'X-Live-Remote': '1' }) => {
      const x = await fetch(url + p, { method: 'POST', headers });
      return { status: x.status, body: await x.json() };
    },
    state: () => r.get('/api/state'),
    idle: async (timeout = 15000) => {
      const t0 = Date.now();
      for (;;) {
        const s = await r.state();
        if (!s.busy) return s;
        if (Date.now() - t0 > timeout) throw new Error('still busy');
        await sleep(40);
      }
    },
    connect: async () => {
      assert.equal((await r.post('/api/connect')).status, 200);
      return r.idle();
    },
    spawnVeh: (hash) => r.post(`/api/spawn?id=gta6_vehicle_spawn&hash=${hash}`),
    spawnPed: (hash, opts = 0) => r.post(`/api/spawn?id=gta6_ped_spawn&hash=${hash}&opts=${opts}`),
    stop: async () => {
      live.delete(r);
      if (proc.exitCode === null && proc.signalCode === null) {
        proc.kill('SIGKILL');
        await new Promise((res) => proc.once('exit', res));
      }
      if (!existingMock) await mock.close();
    },
  };
  live.add(r);
  for (let i = 0; i < 100; i++) {
    try {
      await r.state();
      break;
    } catch {
      await sleep(30);
    }
  }
  return r;
}
const names = (mock) => mock.calls.map((c) => c.fn);

module.exports = { rig, names, sleep, H, P, MODELS, SPAWNER, PEDS, BIN };
