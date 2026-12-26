// Static checks for multi-profile build definitions and the 01.003.001 scaffold (no console needed).
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const ROOT = path.join(__dirname, '..');
const loadJson = (rel) => JSON.parse(fs.readFileSync(path.join(ROOT, rel), 'utf8'));
const readText = (rel) => fs.readFileSync(path.join(ROOT, rel), 'utf8');
const hex = (s) => BigInt('0x' + s);

const p0102 = loadJson('defs/gta6_ppsa38500_0100.json');
const p0103 = loadJson('defs/gta6_ppsa38500_0103.json');
const spawner = loadJson('defs/vehicle_spawner.json');
const peds = loadJson('defs/ped_spawner.json');
const weapons = loadJson('defs/weapons.json');

test('base build profiles have unique (id, version) pairs and consistent process/base', () => {
  const profiles = [p0102, p0103];
  const keys = new Set();
  for (const p of profiles) {
    assert.ok(p.id && p.version && p.process && p.base);
    assert.equal(p.process, 'eboot.bin');
    assert.equal(p.base, '400000');
    const key = `${p.id}@${p.version}`;
    assert.ok(!keys.has(key), `duplicate profile key: ${key}`);
    keys.add(key);
  }
  assert.equal(p0102.version, '01.002.001');
  assert.equal(p0103.version, '01.003.001');
});

test('01.002.001 profile and extension files remain intact and scoped to 01.002.001', () => {
  assert.ok(p0102.verify.length >= 2);
  assert.ok(p0102.nativehook && p0102.nativehook.got && p0102.nativehook.cave && p0102.nativehook.mailbox);
  assert.ok(p0102.mods.length > 0);
  assert.equal(p0102.status, undefined, '01.002.001 stays a verified default pack without scaffold markers');
  for (const ext of [spawner, peds, weapons]) {
    assert.equal(ext.extends, p0102.id);
    assert.equal(ext.version, p0102.version);
    assert.notEqual(ext.version, p0103.version);
  }
});

test('01.003.001 profile is strictly scaffolded with all features gated off', () => {
  assert.equal(p0103.status, 'scaffold');
  assert.deepEqual(p0103.verify, [], 'scaffold must not ship unverified build-check bytes');
  assert.deepEqual(p0103.mods, [], 'scaffold must not ship unverified gameplay cards');
  assert.equal(p0103.nativehook, undefined, 'scaffold must not define unverified hook addresses');
  assert.equal(p0103.cash_refresh, undefined, 'scaffold must not define unverified cash refresh addresses');
  assert.ok(Array.isArray(p0103.title_ids) && p0103.title_ids.includes('PPSA38500'));
  assert.ok(p0103.title_ids.includes('PPSA01547'));

  const expectedFeatures = [
    'memory_patches',
    'nativehook',
    'script_hook',
    'stamina',
    'money',
    'vehicle_spawner',
    'ped_spawner',
    'weapons',
    'wanted',
  ];
  assert.deepEqual(Object.keys(p0103.features).sort(), [...expectedFeatures].sort());
  for (const key of expectedFeatures) {
    assert.equal(p0103.features[key], false, `feature ${key} must be false in scaffold`);
  }
});

test('01.003.001 layout bounds are valid, non-overlapping, and match ViceTuner public ranges', () => {
  const l = p0103.layout;
  assert.equal(l.text_end, '8EC92CC');
  assert.equal(l.text_cave_min, '8EC9300');
  assert.equal(l.text_cave_max, '8ECC000');
  assert.equal(l.relro_start, '9E28000');
  assert.equal(l.relro_end, 'A34C000');
  assert.equal(l.pltgot, 'A346108');
  assert.equal(l.got_start, 'A346000');
  assert.equal(l.got_end, 'A348000');
  assert.equal(l.bss_start, 'A34C000');
  assert.equal(l.bss_end, 'E6E1DA8');
  assert.equal(l.bss_scratch_min, 'DA24000');
  assert.equal(l.bss_scratch_max, 'DBA3D94');

  const textEnd = hex(l.text_end);
  const caveMin = hex(l.text_cave_min);
  const caveMax = hex(l.text_cave_max);
  const relroStart = hex(l.relro_start);
  const relroEnd = hex(l.relro_end);
  const pltgot = hex(l.pltgot);
  const gotStart = hex(l.got_start);
  const gotEnd = hex(l.got_end);
  const bssStart = hex(l.bss_start);
  const bssEnd = hex(l.bss_end);
  const scratchMin = hex(l.bss_scratch_min);
  const scratchMax = hex(l.bss_scratch_max);

  assert.ok(textEnd <= caveMin && caveMin < caveMax && caveMax <= relroStart);
  assert.ok(relroStart <= gotStart && gotStart < gotEnd && gotEnd <= relroEnd);
  assert.ok(gotStart <= pltgot && pltgot < gotEnd);
  assert.ok(relroEnd <= bssStart && bssStart <= scratchMin && scratchMin < scratchMax && scratchMax <= bssEnd);
  // Cave holds at least 8 KiB for future stubs/hooks; scratch holds at least 1 MiB.
  assert.ok(caveMax - caveMin >= 0x2000n);
  assert.ok(scratchMax - scratchMin >= 0x100000n);
});

test('01.002.001 cave, mailbox, and GOT addresses fall outside 01.003.001 bounds', () => {
  const l = p0103.layout;
  const caveMin = hex(l.text_cave_min);
  const caveMax = hex(l.text_cave_max);
  const gotStart = hex(l.got_start);
  const gotEnd = hex(l.got_end);
  const scratchMin = hex(l.bss_scratch_min);
  const scratchMax = hex(l.bss_scratch_max);

  const inRange = (addr, len, lo, hi) => addr >= lo && addr + len <= hi;

  // All 01.002.001 code caves sit past 01.003.001's .text tail cave.
  const oldCaves = [
    ['pad cave', hex(p0102.nativehook.cave), 85n],
    ['script cave', hex(p0102.nativehook.script_cave), 91n],
    ['thunk', hex(spawner.mods[0].thunk), 55n],
    ['batch', hex(spawner.mods[0].place.batch), 128n],
    ['cash refresh', hex(p0102.cash_refresh.cave), 128n],
  ];
  for (const [name, addr, len] of oldCaves) {
    assert.equal(inRange(addr, len, caveMin, caveMax), false, `${name} must be rejected by 01.003.001 cave bounds`);
  }
  assert.equal(
    inRange(hex(p0102.nativehook.mailbox), 0x100n, scratchMin, scratchMax),
    false,
    '01.002.001 mailbox must be rejected by 01.003.001 BSS bounds',
  );
  assert.equal(
    inRange(hex(p0102.nativehook.got), 8n, gotStart, gotEnd),
    false,
    '01.002.001 scePadReadState GOT slot must be rejected by 01.003.001 GOT bounds',
  );
});

test('multi-profile JSON keys match C loader and embedded asset declarations', () => {
  const modsC = readText('src/mods.c');
  const assetsS = readText('src/assets.S');
  const appC = readText('src/app.c');

  for (const key of Object.keys(p0103.layout)) {
    if (key.startsWith('_')) continue;
    assert.ok(modsC.includes(`"${key}"`), `src/mods.c must parse layout key "${key}"`);
  }
  for (const key of Object.keys(p0103.features)) {
    assert.ok(modsC.includes(`"${key}"`), `src/mods.c must parse feature key "${key}"`);
  }
  assert.ok(assetsS.includes('"defs/gta6_ppsa38500_0103.json"'), 'src/assets.S must embed 01.003.001 profile');
  assert.ok(appC.includes('asset_defs_0103'), 'src/app.c must load 01.003.001 profile');
});
