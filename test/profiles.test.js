// Static checks for multi-profile build definitions and the XOM-safe 01.003.001 beta profile (no console needed).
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

test('01.003.001 beta profile enables memory patches only and keeps native-hook features gated off', () => {
  assert.equal(p0103.status, 'beta');
  assert.ok(p0103.verify.length >= 3, 'beta profile must carry immutable .rodata fingerprints');
  assert.ok(p0103.mods.length >= 1, 'beta profile must expose XOM-safe RW mods');
  assert.equal(p0103.nativehook, undefined, 'beta profile must not define unverified nativehook addresses');
  assert.equal(p0103.cash_refresh, undefined, 'beta profile must not define unverified cash refresh addresses');
  assert.ok(Array.isArray(p0103.title_ids) && p0103.title_ids.includes('PPSA38500'));
  assert.ok(p0103.title_ids.includes('PPSA01547'));

  assert.equal(p0103.features.memory_patches, true);
  const gatedOff = [
    'nativehook',
    'script_hook',
    'stamina',
    'money',
    'vehicle_spawner',
    'ped_spawner',
    'weapons',
    'wanted',
  ];
  assert.deepEqual(Object.keys(p0103.features).sort(), ['memory_patches', ...gatedOff].sort());
  for (const key of gatedOff) {
    assert.equal(p0103.features[key], false, `feature ${key} must stay false until native offsets are verified`);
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
  assert.ok(caveMax - caveMin >= 0x2000n);
  assert.ok(scratchMax - scratchMin >= 0x100000n);
});

test('01.003.001 verify[] and mods stay outside execute-only .text (XOM-safe)', () => {
  const textEnd = hex(p0103.layout.text_end);
  const relroStart = hex(p0103.layout.relro_start);
  const bssStart = hex(p0103.layout.bss_start);
  const bssEnd = hex(p0103.layout.bss_end);

  for (const v of p0103.verify) {
    assert.match(v.offset, /^[0-9A-F]+$/);
    assert.match(v.bytes, /^([0-9A-F]{2})+$/);
    const addr = hex(v.offset);
    const len = BigInt(v.bytes.length / 2);
    assert.ok(
      addr >= textEnd && addr + len <= relroStart,
      `verify site 0x${v.offset} must lie in readable .rodata (outside XOM .text)`,
    );
  }

  const modIds = new Set();
  const ranges = [];
  for (const m of p0103.mods) {
    assert.ok(!modIds.has(m.id), `duplicate 01.003.001 mod id: ${m.id}`);
    modIds.add(m.id);
    assert.ok(m.type === 'checkbox' || m.type === 'list', `${m.id} must be a checkbox or list data patch`);
    assert.ok(!p0102.mods.some((old) => old.id === m.id), `${m.id} must not collide with a 01.002.001 mod id`);

    const memSets = m.type === 'checkbox' ? [m.memory] : m.options.map((o) => o.memory);
    for (const set of memSets) {
      assert.ok(Array.isArray(set) && set.length > 0);
      for (const e of set) {
        assert.match(e.offset, /^[0-9A-F]+$/);
        assert.match(e.on, /^([0-9A-F]{2})+$/);
        assert.match(e.off, /^([0-9A-F]{2})+$/);
        assert.equal(e.on.length, e.off.length);
        const addr = hex(e.offset);
        const len = BigInt(e.on.length / 2);
        assert.ok(
          addr >= bssStart && addr + len <= bssEnd,
          `${m.id} @ 0x${e.offset} must lie in writable RW .data/.bss (outside XOM .text)`,
        );
        if (m.type === 'checkbox') ranges.push([`${m.id}@${e.offset}`, addr, addr + len]);
      }
    }
  }
  for (let i = 0; i < ranges.length; i++) {
    const [n1, a1, b1] = ranges[i];
    for (let j = i + 1; j < ranges.length; j++) {
      const [n2, a2, b2] = ranges[j];
      assert.ok(b1 <= a2 || b2 <= a1, `overlap between ${n1} and ${n2}`);
    }
  }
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

test('multi-profile JSON keys, ASLR base lookup, and embedded asset declarations stay aligned', () => {
  const modsC = readText('src/mods.c');
  const rpcC = readText('src/ps5rpc.c');
  const assetsS = readText('src/assets.S');
  const appC = readText('src/app.c');

  for (const key of Object.keys(p0103.layout)) {
    if (key.startsWith('_')) continue;
    assert.ok(modsC.includes(`"${key}"`), `src/mods.c must parse layout key "${key}"`);
  }
  for (const key of Object.keys(p0103.features)) {
    assert.ok(modsC.includes(`"${key}"`), `src/mods.c must parse feature key "${key}"`);
  }
  assert.ok(rpcC.includes('CMD_PROC_MAPS'), 'src/ps5rpc.c must support dynamic ASLR base lookup');
  assert.ok(modsC.includes('mods_set_base'), 'src/mods.c must rebase loaded packs for ASLR');
  assert.ok(appC.includes('rpc_find_base'), 'src/app.c must query executable base on connect');
  assert.ok(assetsS.includes('"defs/gta6_ppsa38500_0103.json"'), 'src/assets.S must embed 01.003.001 profile');
  assert.ok(appC.includes('asset_defs_0103'), 'src/app.c must load 01.003.001 profile');
});
