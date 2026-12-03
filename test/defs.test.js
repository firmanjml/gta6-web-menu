// Static checks on the definition files (no console needed).
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const load = (f) => JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', f), 'utf8'));
const main = load('gta6_ppsa38500_0100.json');
const ext = load('vehicle_spawner.json');
const sp = ext.mods[0];
const hex = (s) => BigInt('0x' + s);

// MurmurHash3 x64_128, seed 0, low 64 bits: the game's model hash (of the lower-case model name)
const M = (1n << 64n) - 1n;
const rotl = (x, r) => ((x << BigInt(r)) | (x >> BigInt(64 - r))) & M;
const fmix = (k) => {
  k ^= k >> 33n;
  k = (k * 0xff51afd7ed558ccdn) & M;
  k ^= k >> 33n;
  k = (k * 0xc4ceb9fe1a85ec53n) & M;
  k ^= k >> 33n;
  return k;
};
function mm3(str) {
  const d = Buffer.from(str, 'utf8');
  const len = d.length;
  let h1 = 0n,
    h2 = 0n;
  const c1 = 0x87c37b91114253d5n,
    c2 = 0x4cf5ad432745937fn;
  const nb = len >> 4;
  for (let i = 0; i < nb; i++) {
    let k1 = d.readBigUInt64LE(i * 16),
      k2 = d.readBigUInt64LE(i * 16 + 8);
    k1 = (k1 * c1) & M;
    k1 = rotl(k1, 31);
    k1 = (k1 * c2) & M;
    h1 ^= k1;
    h1 = rotl(h1, 27);
    h1 = (h1 + h2) & M;
    h1 = (h1 * 5n + 0x52dce729n) & M;
    k2 = (k2 * c2) & M;
    k2 = rotl(k2, 33);
    k2 = (k2 * c1) & M;
    h2 ^= k2;
    h2 = rotl(h2, 31);
    h2 = (h2 + h1) & M;
    h2 = (h2 * 5n + 0x38495ab5n) & M;
  }
  const t = d.subarray(nb * 16);
  let k1 = 0n,
    k2 = 0n;
  for (let i = t.length - 1; i >= 8; i--) k2 |= BigInt(t[i]) << BigInt((i - 8) * 8);
  if (t.length > 8) {
    k2 = (k2 * c2) & M;
    k2 = rotl(k2, 33);
    k2 = (k2 * c1) & M;
    h2 ^= k2;
  }
  for (let i = Math.min(t.length, 8) - 1; i >= 0; i--) k1 |= BigInt(t[i]) << BigInt(i * 8);
  if (t.length > 0) {
    k1 = (k1 * c1) & M;
    k1 = rotl(k1, 31);
    k1 = (k1 * c2) & M;
    h1 ^= k1;
  }
  h1 ^= BigInt(len);
  h2 ^= BigInt(len);
  h1 = (h1 + h2) & M;
  h2 = (h2 + h1) & M;
  h1 = fmix(h1);
  h2 = fmix(h2);
  return (h1 + h2) & M;
}

test('murmur3 reference vector', () => {
  // MurmurHash3_x64_128("hello", seed 0) = cbd8a7b341bd9b02 5b1e906a48ae1d19 (h1, h2)
  assert.equal(mm3('hello').toString(16), 'cbd8a7b341bd9b02');
});

test('every vehicle hash is the MurmurHash3 of its model name, with no duplicates', () => {
  assert.equal(sp.vehicles.length, 254);
  for (const v of sp.vehicles) assert.equal(mm3(v.model).toString(16).toUpperCase().padStart(16, '0'), v.hash, v.model);
  assert.equal(new Set(sp.vehicles.map((v) => v.hash)).size, sp.vehicles.length);
});

test('every ped model hash is the MurmurHash3 of its model name, with no duplicates', () => {
  const peds = load('ped_spawner.json').mods[0].peds;
  assert.equal(peds.length, 610);
  for (const v of peds) assert.equal(mm3(v.model).toString(16).toUpperCase().padStart(16, '0'), v.hash, v.model);
  assert.equal(new Set(peds.map((v) => v.hash)).size, peds.length);
  assert.equal(peds.find((v) => v.display === 'Lucia').model, 'player_story000_00');
});

test('the spawner extends the same game build as the Live Mods definitions', () => {
  assert.equal(ext.extends, main.id);
  assert.equal(ext.version, main.version);
  assert.equal(main.version, '01.002.001');
  assert.ok(main.verify.length >= 2, 'the game-build check is still there');
});

test('the call stub and its scratch block do not overlap anything the cards use', () => {
  const stub = [hex(sp.thunk), hex(sp.thunk) + 55n];
  const nh = main.nativehook;
  const used = [
    ['mailbox cave', hex(nh.cave), 85n],
    ['script cave', hex(nh.script_cave), 91n],
  ];
  for (const m of main.mods) {
    const sets = m.memory ? [m.memory] : (m.options || []).flatMap((o) => [o.memory || [], o.after || []]);
    for (const set of sets)
      for (const e of set) used.push([`${m.id} @${e.offset}`, hex(e.offset), BigInt(e.on.length / 2)]);
  }
  for (const [name, a, len] of used) assert.ok(stub[1] <= a || stub[0] >= a + len, `stub overlaps ${name}`);
  // it sits in the gap between the two caves, which are both in the zero padding after the game code
  assert.ok(stub[0] >= hex(nh.script_cave) + 91n && stub[1] <= hex(nh.cave));
  // the batch stub and its call table (placement) are clear of everything too
  const blen = BigInt(
    fs.readFileSync(path.join(__dirname, '..', 'src', 'stubs', 'batch.h'), 'utf8').match(/0x[0-9a-f]{2}/g).length,
  );
  const b0 = hex(sp.place.batch),
    t0 = hex(sp.place.table);
  for (const [name, a, len] of [...used, ['call stub', stub[0], 55n]])
    assert.ok(b0 + blen <= a || b0 >= a + len, `batch stub overlaps ${name}`);
  for (const [name, a, len] of used) assert.ok(t0 + 168n <= a || t0 >= a + len, `call table overlaps ${name}`);
  assert.ok(
    t0 >= hex(nh.mailbox) + 0x100n && t0 + 168n <= 0xe7c7ff0n,
    'call table sits between the mailbox and the stamina save slot',
  );
  // scratch = mailbox +0x90..+0xC0: inside the 16 argument slots, clear of the header and the return slots
  const mb = hex(nh.mailbox);
  for (const [name, a, len] of used) assert.ok(mb + 0xc0n <= a || mb + 0x90n >= a + len, `scratch overlaps ${name}`);
});

test('spawner offsets match Basic Menu Offsets.h', () => {
  assert.deepEqual(
    {
      spawn: sp.spawn,
      request: sp.request,
      ready_a: sp.ready_a,
      ready_b: sp.ready_b,
      release: sp.release,
      ctx: sp.stream_ctx,
      map: sp.archetype_map,
      last: sp.last_cheat_vehicle,
      ped: sp.player_ped,
      table: sp.cheat_table,
    },
    {
      spawn: '5378380',
      request: '1908520',
      ready_a: '693730',
      ready_b: '685DF0',
      release: '6B9DA0',
      ctx: 'CC64B30',
      map: 'E561800',
      last: 'A753E4C',
      ped: 'DCDBCB0',
      table: '9ECE1D0',
    },
  );
  assert.equal(sp.timeout_ms, 6000);
  // same GOT slot Basic Menu hooks for its game-thread tick (scePadReadState)
  assert.equal(main.nativehook.got, 'A3EA780');
});

// These grants use 32-bit inventory hashes, not the spawner's 64-bit model hash.
test('weapon catalog covers all 99 named specs with 26 inventory aliases and guarded exact reference IDs', () => {
  const card = load('weapons.json').mods[0];
  const hash = (name) => {
    let h = 0;
    for (const c of name.toLowerCase()) {
      h = (h + c.charCodeAt(0)) >>> 0;
      h = (h + (h << 10)) >>> 0;
      h ^= h >>> 6;
    }
    h = (h + (h << 3)) >>> 0;
    h ^= h >>> 11;
    return (h + (h << 15)) >>> 0;
  };
  const seen = new Set();
  for (const o of card.options) {
    assert.match(o.item, /^(weapon_|WEAPONSPEC_)/);
    assert.equal(hash(o.item), Number(hex(o.hash)));
    assert.equal(o.steps[0].special, 'weapon_give');
    assert.equal(o.steps[0].value, hash(o.source_spec));
    assert.ok(!seen.has(o.hash));
    seen.add(o.hash);
  }
  assert.equal(card.options.length, 99);
  assert.equal(new Set(card.options.map((o) => o.source_spec)).size, 99);
  assert.equal(card.options.filter((o) => o.grant_id_kind === 'inventory_alias').length, 26);
  const grants = JSON.parse(fs.readFileSync(path.join(__dirname, 'fixtures', 'weapon-grant-actions.json'), 'utf8'));
  assert.equal(grants.length, 43);
  assert.equal(new Set(grants.map((g) => g.spec)).size, 43);
  for (const g of grants) {
    assert.ok(card.options.some((o) => o.source_hash === g.spec));
    assert.notEqual(g.spec, g.action);
    assert.ok(
      fs.readFileSync(path.join(__dirname, '..', 'src', 'weapon.c'), 'utf8').includes(`{0x${g.spec}U,0x${g.action}U,`),
    );
  }
  for (const o of card.options) {
    assert.equal(hash(o.source_spec), Number(hex(o.source_hash)));
    if (o.grant_id_kind === 'reference_candidate') {
      assert.equal(o.item, o.source_spec);
      assert.equal(o.hash, o.source_hash);
    }
  }
  for (const name of [
    'Sticky Bomb',
    'Flash Grenade',
    'Frag Grenade',
    'Molotov',
    'Hauners H-AT',
    'AdB M350',
    'Vom Feuer VF5',
  ])
    assert.ok(
      card.options.some((o) => o.name === name),
      name,
    );
  const bytes = (name) =>
    fs.readFileSync(path.join(__dirname, '..', 'src', 'stubs', name), 'utf8').match(/0x[0-9a-f]{2}/g).length;
  assert.ok(0x8f69f60 + bytes('wanted_clear.h') <= 0x8f6a180);
  assert.ok(0x8f6a180 + bytes('weapon_give.h') <= 0x8f6a600);
  assert.ok(0x8f6a600 + bytes('wanted_six.h') <= 0x8f6ae00);
  assert.ok(0x8f6ae00 <= Number(hex(main.nativehook.script_cave)));
});
