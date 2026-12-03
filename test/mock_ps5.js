// A stand-in for the console: a ps5debug server (wire protocol as in ps5debug-NG's PROTOCOL.md) in front
// of a simulated GTA VI process. It is NOT the game. It models only what the remote relies on:
//   - process memory (the 0x400000 image plus a small heap), with unmapped reads failing
//   - the game thread calling scePadReadState through its GOT slot every frame: when the slot points
//     at the mailbox cave and the cave bytes are the expected ones, the mailbox is serviced
//   - the spawner's call stub: when the mailbox calls it, the Basic Menu functions are simulated
//     (StreamRequest / StreamReadyA / StreamReadyB / StreamRelease / SpawnVehicle)
// Tests use it to check the order and arguments of everything the remote does to the game.
'use strict';
const net = require('node:net');
const fs = require('node:fs');
const path = require('node:path');

const BASE = 0x400000n;
const IMAGE_END = BASE + 0xe7c8000n;
const HEAP = 0x200000000n;
const HEAP_END = HEAP + 0x100000n;
const A = {
  got: BASE + 0xa3ea780n,
  cave: BASE + 0x8f6be00n,
  mailbox: BASE + 0xe7c7e00n,
  thunk: BASE + 0x8f6bd60n,
  spawn: BASE + 0x5378380n,
  request: BASE + 0x1908520n,
  readyA: BASE + 0x693730n,
  readyB: BASE + 0x685df0n,
  release: BASE + 0x6b9da0n,
  streamCtx: BASE + 0xcc64b30n,
  archetypes: BASE + 0xe561800n,
  lastVeh: BASE + 0xa753e4cn,
  playerPed: BASE + 0xdcdbcb0n,
  cheatTable: BASE + 0x9ece1d0n,
  setWanted: BASE + 0x53acd60n,
  nPlayerPedId: BASE + 0x6c7c1d0n,
  scriptCave: BASE + 0x8f6bd00n,
  batch: BASE + 0x8f69800n,
  table: BASE + 0xe7c7f00n,
  vehPool: BASE + 0xe799510n,
  scriptLock: BASE + 0xe6b6f10n,
  lockFn: BASE + 0x1050n,
  unlockFn: BASE + 0x1000n,
  vehPhysics: BASE + 0xdfb600n,
  vehPhysicsSync: BASE + 0x3761070n,
  vehVtable: BASE + 0x9a00000n,
  vehSetMatrix: BASE + 0x2345670n,
  nGetCoords: BASE + 0x6b5d2e0n,
  nCreatePed: BASE + 0x6c3a540n,
  nChangePlayerPed: BASE + 0x6c7c7a0n,
  nSetWeather: BASE + 0x6bc52e0n,
  nSetClockTime: BASE + 0x6b14f50n,
  clock: 0xe0ec6e0n,
  cashStub: BASE + 0x8f69a00n,
  cashBindingsStub: BASE + 0x8f69400n,
  cashGate: BASE + 0xc354f30n,
  cashManager: BASE + 0xdcecd10n,
  cashEventPool: BASE + 0xc3551f8n,
  pedStub: BASE + 0x8f69b00n,
  pedPool: BASE + 0xdcece80n,
  pedCreateStub: BASE + 0x8f698c0n,
  pedAlloc: BASE + 0x5d0100n,
  pedFree: BASE + 0x3a4ca0n,
  weaponStub: BASE + 0x8f6a180n,
  weaponTable: BASE + 0xc31ee78n,
  weaponCount: BASE + 0xc31ee80n,
  wantedComponent: HEAP + 0x90000n,
  wantedStub: BASE + 0x8f69f60n,
  wantedSixStub: BASE + 0x8f6a600n,
  wantedPointCap: BASE + 0xcb25de0n,
};
const REAL_PAD_READ = 0x80053c000n;
const THUNK = Buffer.from(
  '534889FB488B03FF7040FF7038488B7808488B7010488B5018488B48204C8B40284C8B4830488B00FFD04883C410488B4B084889015BC3',
  'hex',
);
const PED_POOL_HDR = HEAP + 0x70000n,
  PED_OBJECTS = HEAP + 0x71000n,
  PED_CONTROLS = HEAP + 0x76000n;
const PED = PED_OBJECTS + 5n * 0x400n;
const NEAR_PED = PED_OBJECTS + 6n * 0x400n;
const PED_HANDLE = 0x60005; // type 3 in bits 17..21
const PLAYER_POS = [-1234.5, 678.25, 12.0];
// what the program will write into the game, read from its sources
const source = (...file) => fs.readFileSync(path.join(__dirname, '..', 'src', ...file), 'utf8');
const stubBytes = (name) =>
  Buffer.from(
    source('stubs', `${name}.h`)
      .split('_code[] = {')[1]
      .match(/0x[0-9a-f]{2}/g)
      .map((x) => parseInt(x, 16)),
  );
// a "static const Sig <table>[]" from a source file: [[address, first bytes of the function], ...]
const signatures = (file, table) => {
  const rows = new RegExp(`static const Sig ${table}\\[\\] = \\{([\\s\\S]*?)\\n\\};`).exec(source(file))[1];
  return [...rows.matchAll(/\{0x([0-9A-F]+), \{([^}]+)\}\}/g)].map((m) => [
    BASE + BigInt('0x' + m[1]),
    Buffer.from(m[2].match(/0x[0-9a-f]{2}/g).map((x) => parseInt(x, 16))),
  ]);
};
const BATCH = stubBytes('batch');
const CASH = stubBytes('cash');
const CASH_BINDINGS = stubBytes('cash_bindings');
const PED_STUB = stubBytes('ped_switch');
const PC_STUB = stubBytes('ped_create');
const PC_OFF = Object.fromEntries(
  [...source('stubs', 'ped_create.h').matchAll(/#define PC_(\w+) (0x[0-9a-f]+)/g)].map((m) => [m[1], BigInt(m[2])]),
);
const PC_SIGS = signatures('ped.c', 'ped_create_signatures');
const PED_SIGS = signatures('ped.c', 'ped_signatures');
const WC_STUB = stubBytes('wanted_clear');
const WC_SIGS = signatures('wanted.c', 'wanted_clear_signatures');
const WS_STUB = stubBytes('wanted_six');
const WS_SIGS = signatures('wanted.c', 'wanted_six_signatures');
const WG_STUB = stubBytes('weapon_give');
const WG_SIGS = signatures('weapon.c', 'weapon_give_signatures');
const WEAPONS = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', 'weapons.json'), 'utf8')).mods[0].options;
const WEAPON_GRANTS = JSON.parse(
  fs.readFileSync(path.join(__dirname, 'fixtures', 'weapon-grant-actions.json'), 'utf8'),
);
const POOL_HDR = HEAP + 0x20000n,
  POOL_OBJS = HEAP + 0x21000n,
  POOL_STRIDE = 0x200,
  POOL_CAP = 64,
  PHYS = HEAP + 0x60000n;
const SC_ORIG = Buffer.from('554889E54157', 'hex'); // first 6 bytes of the PLAYER_PED_ID handler

// the script-thread cave Live Mods writes: the pad cave with cmp/cmpxchg on 5, the displaced bytes, jmp back
function scriptCaveBytes(mb, back) {
  const c = Buffer.alloc(91);
  caveBytes(mb, 0n).copy(c, 0, 0, 73);
  c[12] = 5;
  c[32] = 5;
  SC_ORIG.copy(c, 73);
  c[79] = 0x48;
  c[80] = 0xb8;
  c.writeBigUInt64LE(back, 81);
  c[89] = 0xff;
  c[90] = 0xe0;
  return c;
}

function caveBytes(mb, orig) {
  const t = Buffer.from([
    0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0x83, 0x38, 0x01, 0x75, 0x3a, 0x53, 0x57, 0x56, 0x52, 0x51, 0x41, 0x50, 0x41,
    0x51, 0x41, 0x52, 0x41, 0x53, 0x48, 0x89, 0xc3, 0xb8, 0x01, 0, 0, 0, 0xba, 0x03, 0, 0, 0, 0xf0, 0x0f, 0xb1, 0x13,
    0x75, 0x0d, 0x48, 0x8d, 0x7b, 0x10, 0xff, 0x53, 0x08, 0xc7, 0x03, 0x02, 0, 0, 0, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59,
    0x41, 0x58, 0x59, 0x5a, 0x5e, 0x5f, 0x5b, 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0,
  ]);
  t.writeBigUInt64LE(mb, 2);
  t.writeBigUInt64LE(orig, 75);
  return t;
}

class MockPs5 {
  // opts: wrongBuild, noPlayer, badCheatTable, thunkAreaUsed, models (array of {hash, where: 'main'|'alt'|'excluded'})
  constructor(opts = {}) {
    this.opts = opts;
    this.pages = new Map();
    this.paused = false; // game paused: the pad-read hook is not called
    this.loadMs = 300; // time a model takes to become ready
    this.neverLoad = false;
    this.recordHandle = true; // SpawnVehicle stores the new handle in LastCheatVeh
    this.requests = new Map(); // live streaming requests: index -> {model, t0}
    this.nextReq = 1;
    this.moves = []; // set-matrix calls: {ent, locked}
    this.synced = []; // VehPhysicsSync calls
    this.locked = false; // the script lock
    this.peds = []; // peds created: {hash, pos, p3}
    this.pedBlocks = new Set(); // host references to callback storage
    this.wantedStars = 3;
    this.wantedPoints = 300;
    this.wantedRecords = 3;
    this.nextPedBlock = HEAP + 0x88000n;
    this.switched = []; // CHANGE_PLAYER_PED calls: {ent, flags}
    this.coordsFormat = 'packed'; // 'packed' = 4 floats in 16 bytes; 'slots' = one float per 8-byte slot
    this.scriptsRunning = true; // some script calls PLAYER_PED_ID every frame
    this.spawned = []; // model hashes spawned (hex)
    this.calls = []; // every function the "game" was asked to run
    this.errors = []; // things the real game would not survive
    this.writes = 0; // PROC_WRITE commands received
    this.cmds = 0; // every command received (round trips; a write costs one more for its data)
    this.models = new Map(); // hash -> model id
    this.sockets = new Set();
    this.setup();
  }

  // ---- memory ----
  mapped(addr, len) {
    const end = addr + BigInt(len);
    return (addr >= BASE && end <= IMAGE_END) || (addr >= HEAP && end <= HEAP_END);
  }
  page(n) {
    let p = this.pages.get(n);
    if (!p) {
      p = Buffer.alloc(4096);
      this.pages.set(n, p);
    }
    return p;
  }
  read(addr, len) {
    const out = Buffer.alloc(len);
    for (let i = 0; i < len;) {
      const a = addr + BigInt(i);
      const off = Number(a & 0xfffn);
      const n = Math.min(len - i, 4096 - off);
      this.page(a >> 12n).copy(out, i, off, off + n);
      i += n;
    }
    return out;
  }
  write(addr, buf) {
    for (let i = 0; i < buf.length;) {
      const a = addr + BigInt(i);
      const off = Number(a & 0xfffn);
      const n = Math.min(buf.length - i, 4096 - off);
      buf.copy(this.page(a >> 12n), off, i, i + n);
      i += n;
    }
  }
  u16(a) {
    return this.read(a, 2).readUInt16LE(0);
  }
  u32(a) {
    return this.read(a, 4).readUInt32LE(0);
  }
  u64(a) {
    return this.read(a, 8).readBigUInt64LE(0);
  }
  w16(a, v) {
    const b = Buffer.alloc(2);
    b.writeUInt16LE(v);
    this.write(a, b);
  }
  w32(a, v) {
    const b = Buffer.alloc(4);
    b.writeUInt32LE(v >>> 0);
    this.write(a, b);
  }
  w64(a, v) {
    const b = Buffer.alloc(8);
    b.writeBigUInt64LE(BigInt.asUintN(64, BigInt(v)));
    this.write(a, b);
  }

  setup() {
    const o = this.opts;
    const defs = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'defs', 'gta6_ppsa38500_0100.json'), 'utf8'));
    for (const v of defs.verify) {
      // the bytes the remote checks to confirm the game build
      const b = Buffer.from(v.bytes, 'hex');
      if (o.wrongBuild) b[0] ^= 0xff;
      this.write(BASE + BigInt('0x' + v.offset), b);
    }
    // memory the cards read their state from: original ("off") bytes, as in a freshly started game
    for (const m of defs.mods) {
      const sets = m.memory ? [m.memory] : (m.options || []).map((x) => x.memory || []);
      for (const set of sets)
        for (const e of set)
          if (e.off && !e.init) this.write(BASE + BigInt('0x' + e.offset), Buffer.from(e.off, 'hex'));
    }
    this.w64(A.got, REAL_PAD_READ);
    this.write(A.cashGate, Buffer.from([o.cashBridgeDisabled ? 0 : 1]));
    this.w64(A.cashManager, HEAP + 0x80000n);
    this.w32(HEAP + 0x80e94n, 3);
    this.w64(A.cashEventPool, HEAP + 0x85000n);
    this.w32(HEAP + 0x8500cn, 256);
    this.w32(HEAP + 0x85010n, 2);
    for (const [addr, bytes] of PED_SIGS) this.write(addr, bytes);
    for (const [addr, bytes] of PC_SIGS) this.write(addr, bytes);
    for (const [addr, bytes] of WC_SIGS) this.write(addr, bytes);
    for (const [addr, bytes] of WG_SIGS) this.write(addr, bytes);
    for (const [addr, bytes] of WS_SIGS) this.write(addr, bytes);
    this.w32(A.wantedPointCap, 17010);
    if (o.wantedSixWrongSignature) this.write(WS_SIGS[0][0], Buffer.from([0xcc]));
    if (o.wantedSixCaveUsed) this.write(A.wantedSixStub, Buffer.from([0xcc]));
    if (o.weaponWrongSignature) this.write(WG_SIGS[0][0], Buffer.from([0xcc]));
    if (o.weaponCaveUsed) this.write(A.weaponStub, Buffer.from([0xcc]));
    const weaponRows = WEAPON_GRANTS.filter((g) => parseInt(g.spec, 16) !== o.weaponMissingItemHash).sort(
      (a, b) => parseInt(a.action, 16) - parseInt(b.action, 16),
    );
    this.w64(A.weaponTable, HEAP + 0xa0000n);
    this.w16(A.weaponCount, o.weaponTableCount ?? weaponRows.length);
    this.w16(A.weaponCount + 2n, 0xa55a); // independent neighbor; not part of the u16 count
    weaponRows.forEach((g, i) => {
      const r = HEAP + 0xa0000n + BigInt(i * 24),
        list = HEAP + 0xa1000n + BigInt(i * 8),
        op = HEAP + 0xa2000n + BigInt(i * 48);
      this.w32(r, parseInt(g.action, 16));
      this.w64(r + 8n, list);
      this.w16(r + 16n, o.weaponBundleRow ? 2 : 1);
      this.w64(list, op);
      this.w64(op, BASE + 0xa32fa80n);
      this.w64(op + 16n, o.weaponConditionalAction ? 1n : 0n);
      [g.direct, g.preset, g.kit].forEach((h, j) => this.w32(op + 24n + BigInt(j * 4), parseInt(h, 16)));
      this.w32(op + 36n, g.quantity);
      this.write(op + 40n, Buffer.from([g.flags ^ (o.weaponChangedAction ? 1 : 0)]));
    });
    if (o.weaponMissingTable) this.w64(A.weaponTable, 0n);
    if (o.weaponUnknownItem) this.w16(A.weaponCount, 0);
    if (o.wantedWrongSignature) this.write(WC_SIGS[0][0], Buffer.from([0xcc]));
    if (o.wantedWrongQuerySignature) this.write(BASE + 0x5553480n, Buffer.from([0xcc]));
    if (o.wantedCaveUsed) this.write(A.wantedStub, Buffer.from([0xcc]));
    if (o.pedCreateWrongSignature) this.write(PC_SIGS[0][0], Buffer.from([0xcc]));
    if (o.pedWrongSignature) this.write(PED_SIGS[0][0], Buffer.from([0xcc]));
    this.write(A.nPlayerPedId, SC_ORIG);
    const cheats = [0, 0, 0x53775c0n, 0x5377ac0n, 0x5377d50n, 0, 0x53780c0n];
    cheats.forEach((v, i) =>
      this.w64(A.cheatTable + BigInt(i * 8), v ? BASE + BigInt(v) + (o.badCheatTable ? 0x10n : 0n) : 0n),
    );
    if (!o.noPlayer) {
      this.w64(A.playerPed, PED);
      this.w32(PED + 0x9cn, PED_HANDLE);
      this.setEntityPos(PED, PLAYER_POS);
      this.write(PED + 0x50n, Buffer.from(new Float32Array([0, 1, 0]).buffer));
    }
    this.write(PED + 0x30n, Buffer.from([3]));
    this.w64(A.pedPool, PED_POOL_HDR);
    this.w64(PED_POOL_HDR, PED_OBJECTS);
    this.w32(PED_POOL_HDR + 8n, 0x400);
    this.w32(PED_POOL_HDR + 12n, 16);
    this.w64(PED_POOL_HDR + 0x20n, PED_CONTROLS);
    this.w32(PED_POOL_HDR + 0x28n, 0x80000000);
    this.w32(PED_CONTROLS + 5n * 4n, 0x800a0000);
    if (o.wantedBadPool) this.w64(A.pedPool, 0n);
    if (!o.pedNoNearby) {
      this.w32(PED_CONTROLS + 6n * 4n, 0x800a0000);
      this.w32(NEAR_PED + 0x9cn, 0x60006);
      this.write(NEAR_PED + 0x30n, Buffer.from([3]));
      this.setEntityPos(NEAR_PED, [PLAYER_POS[0] + 3, PLAYER_POS[1], PLAYER_POS[2]]);
    }
    if (!o.noPool) {
      this.w64(A.vehPool, POOL_HDR);
      this.w64(POOL_HDR, POOL_OBJS);
      this.w32(POOL_HDR + 8n, POOL_STRIDE);
      this.w32(POOL_HDR + 0xcn, POOL_CAP);
    }
    this.w64(A.vehVtable + 0x178n, A.vehSetMatrix);
    this.w32(A.lastVeh, 0x00012345);
    this.write(A.clock, Buffer.from(new Uint32Array([12, 0, 0]).buffer));
    if (o.thunkAreaUsed) this.write(A.thunk, Buffer.from('CCCCCCCCCCCCCCCC', 'hex'));

    // archetype map (Basic Menu LookupModel): u32 buckets at +4, 0x58-byte buckets from +8
    const BUCKETS = 64n;
    let heap = HEAP + 0x4000n;
    let id = 0x1000;
    const alloc = (n) => {
      const a = heap;
      heap += BigInt((n + 15) & ~15);
      return a;
    };
    this.w32(A.archetypes + 4n, Number(BUCKETS));
    const per = new Map();
    for (const m of o.models || []) {
      const h = BigInt('0x' + m.hash);
      const b = h % BUCKETS;
      if (!per.has(b)) per.set(b, { main: [], alt: [], excl: [] });
      const model = id++;
      (m.where === 'alt' ? per.get(b).alt : per.get(b).main).push([h, model]);
      if (m.where === 'excluded') per.get(b).excl.push(model);
      else this.models.set(m.hash, model);
    }
    for (const [b, e] of per) {
      const B = A.archetypes + 8n + b * 0x58n;
      if (e.main.length) {
        const keys = alloc(8 * e.main.length),
          vals = alloc(4 * e.main.length);
        e.main.forEach(([h, v], i) => {
          this.w64(keys + BigInt(i * 8), h);
          this.w32(vals + BigInt(i * 4), v);
        });
        this.w32(B + 4n, e.main.length);
        this.w64(B + 8n, keys);
        this.w64(B + 0x18n, vals);
      }
      if (e.alt.length) {
        const arr = alloc(16 * e.alt.length);
        e.alt.forEach(([h, v], i) => {
          this.w64(arr + BigInt(i * 16), h);
          this.w32(arr + BigInt(i * 16 + 8), v);
        });
        this.w64(B + 0x48n, arr);
        this.w16(B + 0x50n, e.alt.length);
      }
      if (e.excl.length) {
        const xl = alloc(4 * e.excl.length);
        e.excl.forEach((v, i) => this.w32(xl + BigInt(i * 4), v | 0x40000000)); // only the low 22 bits are compared
        this.w32(B + 0x24n, e.excl.length);
        this.w64(B + 0x28n, xl);
      }
    }
  }

  // entity position: floats at +0x70.. relative to 32 m sectors (int16 at +0x7C/+0x7E)
  setEntityPos(ent, [x, y, z]) {
    const sx = Math.trunc(x / 32),
      sy = Math.trunc(y / 32);
    const b = Buffer.alloc(16);
    b.writeFloatLE(x - 32 * sx, 0);
    b.writeFloatLE(y - 32 * sy, 4);
    b.writeFloatLE(z, 8);
    b.writeInt16LE(sx, 12);
    b.writeInt16LE(sy, 14);
    this.write(ent + 0x70n, b);
  }
  entityPos(ent) {
    const b = this.read(ent + 0x70n, 16);
    return [b.readFloatLE(0) + 32 * b.readInt16LE(12), b.readFloatLE(4) + 32 * b.readInt16LE(14), b.readFloatLE(8)];
  }
  vehicleObj(i) {
    return POOL_OBJS + BigInt((i + 1) * POOL_STRIDE);
  }
  vehiclePos(i) {
    return this.entityPos(this.vehicleObj(i)).map((v) => Math.round(v * 100) / 100);
  }

  // ---- the game thread: one pad read per frame ----
  frame() {
    if (this.paused) return;
    this.scriptFrame();
    const got = this.u64(A.got);
    if (got === REAL_PAD_READ) return;
    if (got !== A.cave) {
      this.errors.push(`GOT slot points at 0x${got.toString(16)}`);
      return;
    }
    if (!this.read(A.cave, 85).equals(caveBytes(A.mailbox, REAL_PAD_READ))) {
      this.errors.push('GOT points at the cave but the cave bytes are wrong');
      return;
    }
    if (this.u32(A.mailbox) !== 1) return;
    this.thread = 'pad';
    this.service();
  }

  // the script thread: a script calls PLAYER_PED_ID; if its first bytes jump to the script cave, flag 5 is serviced
  scriptFrame() {
    if (!this.scriptsRunning) return;
    const site = this.read(A.nPlayerPedId, 6);
    if (site.equals(SC_ORIG)) return;
    const rel = site.readInt32LE(1);
    if (site[0] !== 0xe9 || A.nPlayerPedId + 5n + BigInt(rel) !== A.scriptCave) {
      this.errors.push('PLAYER_PED_ID handler start is corrupted');
      return;
    }
    if (!this.read(A.scriptCave, 91).equals(scriptCaveBytes(A.mailbox, A.nPlayerPedId + 6n))) {
      this.errors.push('script hook jumps to a cave with wrong bytes');
      return;
    }
    if (this.u32(A.mailbox) !== 5) return;
    this.thread = 'script';
    this.service();
  }

  service() {
    this.w32(A.mailbox, 3);
    const fn = this.u64(A.mailbox + 8n);
    const argsPtr = this.u64(A.mailbox + 0x10n),
      retPtr = this.u64(A.mailbox + 0x18n);
    const args = [];
    for (let i = 0; i < 16; i++) args.push(this.u64(argsPtr + BigInt(i * 8)));
    const ret = this.native(fn, args);
    ret.forEach((v, i) => this.w64(retPtr + BigInt(i * 8), v));
    this.w32(A.mailbox, 2);
  }

  native(fn, args) {
    if (fn === A.wantedSixStub) {
      if (!this.read(fn, WS_STUB.length).equals(WS_STUB)) this.errors.push('six-star stub bytes differ');
      if (this.thread !== 'script' || args[0] !== BASE) this.errors.push('six stars outside script thread');
      const player = this.u64(A.playerPed),
        component = A.wantedComponent;
      if (!player || args[1] !== player) return [2n];
      if (this.opts.wantedSixBadThreshold) return [5n];
      this.calls.push({ fn: 'SetWantedPointCeiling', points: 17011, thread: this.thread });
      this.w32(A.wantedPointCap, 17011);
      if (this.opts.wantedSixCapRejected) return [6n];
      this.calls.push({ fn: 'SetPlayerWanted', level: 6n, flags: [1n, 1n, 1n], thread: this.thread });
      this.wantedStars = this.opts.wantedSixStuck ? 5 : 6;
      this.wantedPoints = this.opts.wantedSixStuck ? 17010 : 17011;
      this.w64(component + 8n, player | 3n);
      this.w32(component + 0x5ef8n, this.wantedPoints);
      this.w32(component + 0x5efcn, this.wantedStars);
      return [1n, 17011n, 17011n, BigInt(this.wantedStars), BigInt(this.wantedPoints), player, component, 6n];
    }
    if (fn === A.weaponStub) {
      if (!this.read(fn, WG_STUB.length).equals(WG_STUB)) this.errors.push('weapon stub bytes differ');
      if (this.thread !== 'script' || args[0] !== BASE) this.errors.push('weapon grant outside script thread');
      const player = this.u64(A.playerPed),
        spec = Number(args[2]),
        item = Number(args[3]);
      if (!player || args[1] !== player) return [2n];
      if (this.opts.weaponMissingInventory) return [4n];
      if (this.opts.weaponInvalidInventory) return [5n, args[2], 0xffffffffn, 0xffffffffn, player, HEAP + 0xac000n];
      if (this.opts.weaponNotReady) return [6n, args[2], 0xffffffffn, 0xffffffffn, player, HEAP + 0xac000n];
      const grant = WEAPON_GRANTS.find((g) => parseInt(g.spec, 16) === spec && parseInt(g.action, 16) === item);
      if (!grant) this.errors.push('weapon spec/action mismatch');
      if (this.opts.weaponWrongTarget) return [9n, args[2], 0xffffffffn, 0xffffffffn, player, HEAP + 0xac000n];
      this.calls.push({ fn: 'GiveWeaponItem', item, spec, tag: 0x066532dd, thread: this.thread });
      return [
        this.opts.weaponReject ? 8n : 1n,
        args[2],
        this.opts.weaponReject ? 0xffffffffn : 0n,
        0xffffffffn,
        player,
        HEAP + 0xac000n,
        0xc0000003n,
      ];
    }
    if (fn === A.wantedStub) {
      if (!this.read(fn, WC_STUB.length).equals(WC_STUB)) this.errors.push('wanted stub bytes differ');
      if (this.thread !== 'script' || args[0] !== BASE) this.errors.push('wanted reset dispatch differs');
      const player = this.u64(A.playerPed),
        oldStars = this.wantedStars,
        oldPoints = this.wantedPoints;
      if (args[1] !== player || !player) return [2n];
      const id = this.u32(player + 0x9cn),
        slot = id & 0x1ffff;
      const handle = ((this.u32(PED_CONTROLS + BigInt(slot * 4)) & 0xfffe0000) | slot) >>> 0;
      if (args[2] !== BigInt(handle))
        this.errors.push('wanted recognition query key drops pool control bits or uses component ID');
      if (this.opts.wantedMissingComponent) return [4n];
      this.calls.push({ fn: 'SetPlayerWanted', ped: player, level: 0n, flags: [1n, 1n, 1n], thread: this.thread });
      this.wantedStars = this.wantedPoints = 0;
      if (!this.opts.wantedRetainRecords) this.wantedRecords = 0; // Ordinary clear also clears local snapshots.
      this.calls.push({ fn: 'WantedFullReset', thread: this.thread, native: BASE + 0x6bbad60n });
      if (!this.opts.wantedRetainRecords) this.wantedRecords = 0;
      this.calls.push({ fn: 'WantedObservers', thread: this.thread });
      this.calls.push({ fn: 'WantedRecognitionQuery', handle, thread: this.thread });
      const comp = A.wantedComponent;
      this.w64(comp + 8n, player | 3n);
      this.w32(comp + 0x5ef8n, 0);
      this.w32(comp + 0x5efcn, 0);
      for (let i = 0; i < 3; i++) {
        this.w32(comp + 0x56c0n + BigInt(i * 0x1e0), this.wantedRecords ? 123 : 0x1ffff);
        this.write(comp + 0x573en + BigInt(i * 0x1e0), Buffer.from([this.opts.wantedRetainAppearance ? 1 : 0]));
        this.write(comp + 0x579en + BigInt(i * 0x1e0), Buffer.from([this.opts.wantedRetainAppearance ? 1 : 0]));
        this.write(comp + 0x5f81n + BigInt(i * 0x2290), Buffer.from([this.opts.wantedRetainReports ? 2 : 0]));
      }
      if (this.opts.wantedChangeGeneration) this.w32(PED_CONTROLS + BigInt(slot * 4), 0x800c0000);
      const retained = this.wantedRecords | (this.opts.wantedRetainTracked ? 0x100 : 0);
      return [retained ? 7n : 1n, BigInt(oldStars), BigInt(oldPoints), 0n, 0n, BigInt(retained), comp, player];
    }
    if (fn === A.pedCreateStub) {
      if (!this.read(fn, PC_STUB.length).equals(PC_STUB)) this.errors.push('ped creation stub bytes differ');
      if (this.thread !== 'script' || args[0] !== BASE) this.errors.push('ped creation outside script thread');
      const block = args[2];
      if (!this.pedBlocks.has(block)) this.errors.push('ped creation uses unallocated callback storage');
      if (args[1] === 1n) {
        this.pedBlocks.delete(block);
        this.calls.push({ fn: 'PedHostRelease', block });
        return [1n];
      }
      const d = block + 0x40n,
        cb = block + 0x1b0n;
      const check = (ok, what) => {
        if (!ok) this.errors.push('ped descriptor: ' + what);
      };
      check(
        this.u64(block) === BASE && this.u64(block + 32n) === block && this.u32(block + 20n) === 1,
        'persistent state',
      );
      check(this.u16(d) === 1 && this.u32(d + 4n) === 7 && this.read(d + 8n, 1)[0] === 6, 'type');
      const model = this.u32(d + 12n),
        hash = [...this.models].find(([, v]) => v === model)?.[0];
      check(!!hash && this.requests.size === 1, 'model request must be live');
      check(this.u32(A.mailbox + 0x98n) === model, 'streaming scratch preserved');
      check(this.read(d + 0x10n, 48).equals(this.read(this.u64(A.playerPed) + 0x40n, 48)), 'orientation');
      const pos = [0, 4, 8].map((i) => this.read(d + 0x40n + BigInt(i), 4).readFloatLE(0));
      check(
        pos.every((v, i) => Math.abs(v - (PLAYER_POS[i] + [0, 1.5, 0.15][i])) < 0.001),
        'absolute position',
      );
      check(
        this.u64(d + 0x78n) === 0xdffffffffn &&
          this.u64(d + 0xa4n) === 0x10n &&
          this.u32(d + 0x10cn) === 0x1ffff &&
          this.u64(d + 0x128n) === 0xffffffff0001ffffn,
        'sentinels',
      );
      check(this.read(d + 0x15cn, 16).toString('hex') === 'ffff010000000000ffff0100ffffffff', 'tail');
      const expected = [
        block + 32n,
        fn + PC_OFF.CREATED,
        fn + PC_OFF.COPY,
        fn + PC_OFF.DROP,
        0n,
        0n,
        0n,
        0n,
        0n,
        fn + PC_OFF.READY,
        0n,
        0n,
        0n,
        0n,
        0n,
        0n,
      ];
      check(
        expected.every((v, i) => v === this.u64(cb + BigInt(i * 8))),
        'callbacks',
      );
      this.calls.push({ fn: 'PedCreateQueue', block, model, hash, pos });
      if (this.opts.pedQueueRejected) return [0xffffffffn];
      if (!this.opts.pedNeverCreated) {
        const ent = PED_OBJECTS + 7n * 0x400n;
        this.w32(PED_CONTROLS + 7n * 4n, 0x800a0000);
        this.w32(ent + 0x9cn, 0x60007);
        this.write(ent + 0x30n, Buffer.from([3]));
        this.setEntityPos(ent, pos);
        this.peds.push({ hash, ent, pos });
        this.w64(block + 8n, ent);
        this.w32(block + 16n, 1);
        this.w64(block + 24n, 0x321n);
      }
      return [0x321n];
    }
    if (fn === A.pedStub) {
      if (!this.read(fn, PED_STUB.length).equals(PED_STUB)) this.errors.push('ped stub bytes differ');
      if (this.thread !== 'script' || args[0] !== BASE) this.errors.push('ped switch dispatch differs');
      const old = this.u64(A.playerPed),
        handle = Number(args[1]),
        target = PED_OBJECTS + BigInt(handle & 0x1ffff) * 0x400n;
      const oldSlot = this.u32(old + 0x9cn) & 0x1ffff;
      const oldHandle = (this.u32(PED_CONTROLS + BigInt(oldSlot) * 4n) & 0x7fe0000) | oldSlot;
      let result = 1n;
      if (old !== args[2]) result = 2n;
      else if (
        this.opts.pedStaleTarget ||
        target !== args[3] ||
        (this.u32(target + 0x9cn) & 0x1ffff) !== (handle & 0x1ffff) ||
        (this.u32(PED_CONTROLS + BigInt(handle & 0x1ffff) * 4n) & 0x7fe0000) !== (handle & 0xfffe0000) ||
        !(this.u32(PED_CONTROLS + BigInt(handle & 0x1ffff) * 4n) & 0x80000000)
      )
        result = 4n;
      else if (this.opts.pedNoComponents) result = 5n;
      else if (this.opts.pedWrongRef) result = 6n;
      else if (this.opts.pedReject) result = 7n;
      else if (this.opts.pedInVehicle) result = 8n;
      this.calls.push({ fn: 'PedSwitch', thread: this.thread, handle, result, target, old });
      if (result === 1n) this.w64(A.playerPed, target);
      return [result, old, target, BigInt(oldHandle), args[1], 0n];
    }
    if (fn === A.cashBindingsStub) {
      if (!this.read(fn, CASH_BINDINGS.length).equals(CASH_BINDINGS))
        this.errors.push('cash binding stub bytes differ');
      if (args[5] !== BASE || args[6] !== A.cashStub) this.errors.push('cash binding stub arguments differ');
      const r = this.native(A.cashStub, args.slice(0, 5));
      const status = this.opts.cashBridgeDisabled ? 2n : this.opts.cashNoListener ? 5n : 1n;
      this.calls.push({ fn: 'CashBindings', thread: this.thread });
      return [
        ...r,
        ...Array(Math.max(0, 5 - r.length)).fill(0n),
        status,
        status === 1n ? 15n : 0n,
        status === 1n ? 1n : 0n,
      ];
    }
    if (fn === A.cashStub) {
      if (!this.read(fn, CASH.length).equals(CASH)) {
        this.errors.push('cash redraw stub bytes differ');
        return [0n];
      }
      if (this.thread !== 'script') this.errors.push('cash redraw called outside the script thread');
      const expected = [A.playerPed, BASE + 0x1adff60n, BASE + 0x1adda40n, BASE + 0x1addb30n, BASE + 0x3ba9540n];
      if (args.slice(0, 5).some((a, i) => a !== expected[i])) this.errors.push('cash redraw helper arguments differ');
      this.calls.push({ fn: 'CashRedraw', thread: this.thread });
      return this.opts.cashNoInventory || !this.u64(A.playerPed) ? [0n] : [1n, 77777n, 12345n, 8765n, 18n];
    }
    if (fn === A.thunk) {
      if (!this.read(A.thunk, THUNK.length).equals(THUNK)) {
        this.errors.push('call stub invoked but its bytes are wrong');
        return [0n];
      }
      return [this.cfunc(args[0], args.slice(1, 9))];
    }
    if (fn === A.batch) {
      if (!this.read(A.batch, BATCH.length).equals(BATCH)) {
        this.errors.push('batch stub invoked but its bytes are wrong');
        return [0n];
      }
      const [table, n, lockObj, lockFn, unlockFn] = args;
      let r = 0n,
        ran = 0n;
      this.calls.push({ fn: 'batch', n });
      if (lockFn) {
        if (lockFn !== A.lockFn || lockObj !== A.scriptLock) this.errors.push('batch: wrong lock');
        this.locked = true;
      }
      for (let i = 0n; i < n; i++) {
        const e = [];
        for (let q = 0n; q < 7n; q++) e.push(this.u64(table + i * 56n + q * 8n));
        const a0 = e[6] & 1n ? r : e[1];
        if (e[6] & 2n && !a0) continue;
        r = this.cfunc(e[0], [a0, e[2], e[3], e[4], e[5]]);
        ran++;
      }
      if (unlockFn) {
        if (unlockFn !== A.unlockFn) this.errors.push('batch: wrong unlock');
        this.locked = false;
      }
      return [r, ran];
    }
    this.calls.push({ fn: 'native', addr: fn, args: args.slice(0, 8), thread: this.thread });
    if (fn === A.nPlayerPedId) return [BigInt(PED_HANDLE), 0n];
    if (fn === A.nGetCoords) {
      if (args[0] !== BigInt(PED_HANDLE)) this.errors.push('GET_ENTITY_COORDS: not the player ref');
      const b = Buffer.alloc(24);
      if (this.coordsFormat === 'packed') PLAYER_POS.forEach((v, i) => b.writeFloatLE(v, i * 4));
      else PLAYER_POS.forEach((v, i) => b.writeFloatLE(v, i * 8));
      return [b.readBigUInt64LE(0), b.readBigUInt64LE(8), b.readBigUInt64LE(16)];
    }
    if (fn === A.nCreatePed) {
      this.errors.push('unresolved CREATE_PED must never be dispatched');
      return [0n];
    }
    if (fn === A.nChangePlayerPed) {
      if (this.thread !== 'script') this.errors.push('CHANGE_PLAYER_PED called from the pad thread');
      this.switched.push({ player: args[0], ent: args[1], flags: args.slice(3, 6) });
      return [0xab00n | 1n];
    }
    if (fn === A.nSetClockTime) {
      this.write(A.clock, Buffer.from(new Uint32Array([Number(args[0]), Number(args[1]), Number(args[2])]).buffer));
      return [];
    }
    return [0n];
  }

  // the Basic Menu functions, called with real SysV arguments by the stub
  cfunc(target, a) {
    const hex = (v) => '0x' + v.toString(16);
    if (target === A.pedAlloc) {
      if (this.thread !== 'script' || a[0] !== 0x240n || a[1] !== 16n)
        this.errors.push('ped allocation arguments/thread differ');
      this.calls.push({ fn: 'PedAlloc' });
      if (this.opts.pedAllocFail) return 0n;
      const block = this.nextPedBlock;
      this.nextPedBlock += 0x240n;
      this.pedBlocks.add(block);
      return block;
    }
    if (target === A.pedFree) {
      if (!this.pedBlocks.delete(a[0])) this.errors.push('ped callback storage double free');
      this.calls.push({ fn: 'PedFree', block: a[0] });
      return 0n;
    }
    if (target === A.request) {
      const [req, model, ctx, a4, a5, a6, a7, aux] = a;
      this.calls.push({ fn: 'StreamRequest', req, model: this.u32(model) });
      if (ctx !== A.streamCtx || a4 !== 0n || a5 !== 9n || a6 !== 1n || a7 !== 0n)
        this.errors.push(`StreamRequest: wrong arguments ${a.map(hex)}`);
      if (aux !== req + 0x10n || model !== req + 8n) this.errors.push('StreamRequest: unexpected pointer layout');
      if (!this.read(aux, 16).equals(Buffer.alloc(16))) this.errors.push('StreamRequest: aux block not zeroed');
      if (![...this.models.values()].includes(this.u32(model)))
        this.errors.push(`StreamRequest: unknown model id ${this.u32(model)}`);
      const idx = this.nextReq++;
      this.requests.set(idx, { model: this.u32(model), t0: Date.now(), at: req });
      this.w16(req, idx);
      return 0n;
    }
    if (target === A.readyA || target === A.readyB) {
      const r = this.requests.get(this.u16(a[0]) & 0x3fff);
      this.calls.push({ fn: target === A.readyA ? 'StreamReadyA' : 'StreamReadyB', req: a[0] });
      if (!r) {
        this.errors.push('ready check on a request that does not exist');
        return 0xdead00n;
      }
      const need = target === A.readyA ? this.loadMs / 2 : this.loadMs;
      const ready = !this.neverLoad && Date.now() - r.t0 >= need;
      return 0xdead00n | (ready ? 1n : 0n); // only AL is the bool; the upper bits are junk, as in real code
    }
    if (target === A.release) {
      const idx = this.u16(a[0]) & 0x3fff;
      this.calls.push({ fn: 'StreamRelease', req: a[0], idx });
      if (!this.requests.delete(idx)) this.errors.push(`StreamRelease of unknown request ${idx}`);
      this.w16(a[0], 0);
      return 0n;
    }
    if (target === A.spawn) {
      const hash = a[0].toString(16).toUpperCase().padStart(16, '0');
      this.calls.push({ fn: 'SpawnVehicle', hash, lastVeh: this.u32(A.lastVeh) });
      const model = this.models.get(hash);
      const loaded = [...this.requests.values()].some((r) => r.model === model && Date.now() - r.t0 >= this.loadMs);
      if (model === undefined) this.errors.push(`SpawnVehicle: unknown hash ${hash}`);
      else if (!loaded) this.errors.push(`SpawnVehicle before the model was loaded (${hash})`);
      if (this.u32(A.lastVeh) !== 0x1ffff)
        this.errors.push('SpawnVehicle: LastCheatVeh was not reset (the previous vehicle would be deleted)');
      this.spawned.push(hash);
      const slot = this.spawned.length,
        handle = 0x00040000 + slot,
        obj = POOL_OBJS + BigInt(slot * POOL_STRIDE);
      this.w64(obj, A.vehVtable);
      this.write(obj + 0x30n, Buffer.from([2]));
      this.w32(obj + 0x9cn, handle);
      this.write(obj + 0x40n, Buffer.from(new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0]).buffer));
      this.setEntityPos(obj, [PLAYER_POS[0], PLAYER_POS[1], PLAYER_POS[2] + 30]); // where the real game leaves it: in the air
      if (this.recordHandle) this.w32(A.lastVeh, handle);
      return 0n;
    }
    if (target === A.vehSetMatrix) {
      // vtable[0x178](entity, matrix, 1, 1, 0)
      this.moves.push({ ent: a[0], locked: this.locked, flags: a.slice(2, 5) });
      if (!this.locked) this.errors.push('set matrix called without the script lock');
      if (a[1] & 0xfn) this.errors.push('set matrix: matrix pointer is not 16-byte aligned');
      this.write(a[0] + 0x40n, this.read(a[1], 64));
      return 0n;
    }
    if (target === A.vehPhysics) return this.noPhysics ? 0n : PHYS + (a[0] & 0x1ffffn) * 0x10n;
    if (target === A.vehPhysicsSync) {
      this.synced.push(a[0]);
      if (!this.locked) this.errors.push('physics sync without the lock');
      return 0n;
    }
    if (target === A.setWanted) {
      // Basic Menu SetPlayerWanted(ped*, level, 1, 1, 1)
      this.calls.push({ fn: 'SetPlayerWanted', ped: a[0], level: a[1], flags: a.slice(2, 5) });
      if (a[0] !== PED) this.errors.push('SetPlayerWanted: not the player ped pointer');
      return 0n;
    }
    this.errors.push(`call to an address the mock does not know: ${hex(target)}`);
    return 0n;
  }

  // ---- ps5debug protocol ----
  listen(port = 0) {
    this.server = net.createServer((s) => this.client(s));
    this.timer = setInterval(() => this.frame(), 8);
    return new Promise((res) =>
      this.server.listen(port, '127.0.0.1', () => {
        this.port = this.server.address().port;
        res(this.port);
      }),
    );
  }
  async close() {
    clearInterval(this.timer);
    for (const s of this.sockets) s.destroy();
    await new Promise((res) => this.server.close(res));
  }
  client(s) {
    this.sockets.add(s);
    s.setNoDelay(true);
    s.on('close', () => this.sockets.delete(s));
    s.on('error', () => {});
    let buf = Buffer.alloc(0);
    let pending = null; // pending = {addr, len} of a write waiting for its data
    const status = (v) => {
      const b = Buffer.alloc(4);
      b.writeUInt32LE(v >>> 0);
      s.write(b);
    };
    const OK = 0x80000000,
      ERR = 0xf0000001;
    s.on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      for (;;) {
        if (pending) {
          if (buf.length < pending.len) return;
          this.write(pending.addr, buf.subarray(0, pending.len));
          buf = buf.subarray(pending.len);
          pending = null;
          status(OK);
          continue;
        }
        if (buf.length < 12) return;
        if (buf.readUInt32LE(0) !== 0xffaabbcc) {
          buf = buf.subarray(1);
          continue;
        }
        const cmd = buf.readUInt32LE(4),
          dl = buf.readUInt32LE(8);
        if (buf.length < 12 + dl) return;
        const body = buf.subarray(12, 12 + dl);
        buf = buf.subarray(12 + dl);
        this.cmds++;
        if (cmd === 0xbd000001) {
          const v = Buffer.from('1.3');
          const l = Buffer.alloc(4);
          l.writeUInt32LE(v.length);
          s.write(Buffer.concat([l, v]));
        } else if (cmd === 0xbd000501) {
          const v = Buffer.from('ps5debug-NG by OSR v1.3.2 [mock]\x001.1');
          const l = Buffer.alloc(4);
          l.writeUInt32LE(v.length);
          s.write(Buffer.concat([l, v]));
        } else if (cmd === 0xbd000500) {
          const v = Buffer.alloc(2);
          v.writeUInt16LE(1001);
          s.write(v);
        } else if (cmd === 0xbdaa0001) {
          const procs = [
            ['SceShellCore', 60],
            [this.opts.noGame ? 'other.elf' : 'eboot.bin', 77],
          ];
          const out = Buffer.alloc(4 + procs.length * 36);
          out.writeUInt32LE(procs.length, 0);
          procs.forEach(([n, p], i) => {
            out.write(n, 4 + i * 36, 'latin1');
            out.writeUInt32LE(p, 4 + i * 36 + 32);
          });
          status(OK);
          s.write(out);
        } else if (cmd === 0xbdaa0002) {
          const addr = body.readBigUInt64LE(4),
            len = body.readUInt32LE(12);
          if (!this.mapped(addr, len)) status(ERR);
          else {
            status(OK);
            s.write(this.read(addr, len));
          }
        } else if (cmd === 0xbdaa0003) {
          const addr = body.readBigUInt64LE(4),
            len = body.readUInt32LE(12);
          this.writes++;
          if (!this.mapped(addr, len)) status(ERR);
          else {
            status(OK);
            pending = { addr, len };
          }
        } else status(ERR);
      }
    });
  }
}

module.exports = { MockPs5, A, BASE, THUNK, BATCH, PED_HANDLE, PLAYER_POS };
