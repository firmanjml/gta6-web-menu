# Wanted None: search-record reset investigation

The requested behavior is a one-time removal of the current wanted state and its remembered recognition/search state, so merely being seen again does not revive the old pursuit. This is distinct from disabling future wanted levels. The user's explanation associates red stars with “Appearance seen”; the exact HUD property driving that label has not been recovered or observed at runtime.

The supplied eboot exposes a stronger reset than the menu's previous **None** action. The source now uses it in a guarded experiment. **No PS5 ELF was built for this change.** Existing ELF files still contain the previous behavior. The next explicitly requested build will identify itself as `0.3.0-exp-wanted1`.

## Findings from the supplied binary

Source SELF SHA-256: `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c`. Analysis used Ghidra 12.2 and the existing relocated focused project read-only. Image-relative addresses below become configured runtime addresses by adding `0x400000`. Focused assembly, pseudocode and source-byte verification are retained at `C:\Users\firmanjml\Desktop\eboot-analysis-20261130\focused-wanted-trace`. No game binary was executed locally.

| Entry | Observed behavior |
| --- | --- |
| `0x53ACD60` (runtime `0x57ACD60`) | The internal setter previously used by None: `(ped*, level, 1, 1, 1)`. A zero level resolves component `0x4A`, then calls `0x53ADC80(component, 1)` and performs wider cleanup. Its three trailing flags control nonzero-level paths; changing them does not select a different zero-level reset. |
| `0x6BB9F60` | Normal wanted-level native calls that same setter with flags `1,1,1`; it is not an independent stronger clear. |
| `0x53ADC80` | Calls `0x2F549C0(component, 4, flag)`. With flag `1`, its subsequent reset preserves/reinitializes three existing search snapshots rather than taking the blank-record branch. Other caches/arrays are cleared. |
| `0x6BBAD60` (runtime `0x6FBAD60`) | Separate native, hash `0x6D738559B1B46693`. Accepts one **16-byte entity reference**, resolves and checks the ped and its component, then calls `0x2F549C0(component, 5, 0)`. It also has its own native lock and conditional event notification. This document uses an analyst description, not a recovered official native name. |
| `0x2F549C0` | Third argument selects two materially different branches. Zero initializes all three `0x1E0`-byte snapshot records at component `+0x56C0`, `+0x58A0`, `+0x5A80` to blank/sentinel state. Nonzero invokes `0x2CBD570(record,0,0)` on the existing records instead. |
| `0x2CBD570` | Copies existing timestamps/identity fields into locals, calls the record constructor/reset, then restores or regenerates selected metadata and increments a counter. This is evidence for describing the nonzero path as preserving history; it does not identify every field's gameplay meaning. |
| `0x55529C0` | Iterates tracked observers/entities, checks their association with the player, and updates notification/timing state. The lower-wanted cheat at `0x5377D60` explicitly calls it with `(player,1)`. The normal zero helper only invokes it when the old wanted level is already nonpositive. The experiment calls it explicitly after the two resets. |

The three records contain incident/search references and metadata; calling them **search snapshots** is an inference from their producers/consumers, not a recovered structure name. The ordinary reset's preservation is established in assembly. Its relationship to the visible “Appearance seen” label remains a console-test hypothesis.

Additional routines traced include component resolver `0x27626B0`, component-presence check `0x5E0CC0`, record copy `0x2F54760`, record initialization `0x2CBD3F0` as called by `0x2CBD570`, observer-list cleanup `0x2F55B00`, and the alternate reset caller `0x4A30730`. The latter also selects flag zero. Raw direct-call candidates were collected from source bytes and treated as candidates until disassembly established the calls.

## Source implementation

`defs/extras.json` replaces only the existing zero option's steps with `wanted_clear`. All nonzero wanted options keep their existing definitions. The implementation in `src/mods.c` requires a positively verified build and compares nine 24-byte helper signatures before any write. It checks the current player's type/component ID and refuses missing player state, changed helpers, occupied code or overlapping stubs.

The generated **533-byte** adapter occupies image `0x8F69F60..0x8F6A175`, inside a source-verified zero padding slot ending at `0x8F6A180`. It follows the existing ped-switch stub ending at `0x8F69F53`. Runtime installation accepts only zero or identical bytes. The generator rejects relocations, RIP-relative data and code exceeding the 544-byte slot.

One script-entry mailbox visit (flag `5`) performs the following under the game's recursive native lock:

1. Revalidate the expected current player and resolve component `0x4A`; require the component's tagged owner pointer to match the player.
2. Construct the actual 16-byte reference with `0x8962F0(player,out,2)` and resolve it back through `0x6CCC70`.
3. Call ordinary wanted zero: `0x53ACD60(player,0,1,1,1)`.
4. Invoke native `0x6BBAD60` with that reference and a separate two-slot context, selecting the native's non-preserving reset and notification path.
5. Require the current player still match, then call observer helper `0x55529C0(player,1)`.
6. Read the component's wanted level (`+0x5EFC`), points (`+0x5EF8`) and all three snapshot handles. Success requires zero level/points and sentinel `0x1FFFF` in every snapshot. The host also rereads the player global before accepting success.

The stub does not write game state fields directly. The recovered engine routines own their arrays, resets and notifications. Their paths retain the component itself while resetting its owned record buffers. Mailbox output uses eight slots and preserves the live streaming scratch at `+0x90..+0xBF`. No pad hook is needed for this action.

Logs show before/after wanted values and the number of retained search records. Missing components, identity/reference failures, script timeouts and nonempty readback are failures. The success log explicitly distinguishes verified memory state from the unverified HUD appearance effect. This readback is an immediate result, not a guarantee that a new crime or mission script cannot add wanted state afterward.

## Verification and remaining test

`test/wanted_clear_stub_test.c` executes the exact generated bytes with real SysV trampolines. It checks argument widths, stack alignment, a real two-slot reference, normal/full/observer call order, recursive native locking, zero-star input with retained history, nonzero readback, wrong/missing component ownership, invalid references and changed player identity. The mocks deliberately make ordinary zero preserve records and only the full native clear them.

HTTP tests exercise the real Linux app through simulated ps5debug: wanted-zero routing, record clearing with already-zero stars, scratch preservation, no pad hook, helper mismatch/missing player/occupied cave before writes, missing components, retained records, script timeout and retry. These tests establish the adapter and host behavior against the recovered interface, not a console result.

Only host tests are needed until an ELF build is explicitly requested:

```sh
bash tools/stub/build-wanted-clear.sh
make test
```

When a build is requested and tested, compare the same scenario before/after **Player → Wanted level → 0 (None)**: existing stars, appearance label, red/search state, and whether simple rediscovery without a new offense revives the old pursuit. Preserve the reset log. If readback is clear but the label/pursuit persists, remaining appearance identity or mission-owned state must be traced further; the current evidence does not justify arbitrary memory clearing or a claim that all recognition has been erased.
