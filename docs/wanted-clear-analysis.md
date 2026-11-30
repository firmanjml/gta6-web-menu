# Wanted None: appearance and recognition reset

The requested behavior is a one-time removal of the current wanted state and its remembered recognition/search state, so merely being seen again does not revive the old pursuit. Future offenses can still produce wanted levels. The relationship between this state and the exact visible “Appearance seen” label remains unconfirmed on console.

The original source-only investigation identified itself as `0.3.0-exp-wanted2`. The subsequent user-authorized `0.3.0-weapons1` testing ELF includes these wanted-clear changes. This revision adds evidence-based recognition readback to the guarded reset rather than treating zero stars or empty incident handles as proof of forgotten appearance.

## Evidence and correction

Source SELF SHA-256: `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c`. Reconstructed analysis ELF SHA-256: `a5e7c11e317c0ea6da78871e49ce6af2b99268b2a3adbe6391a976f7797c6e83`. Analysis used Ghidra 12.2, the existing relocated project read-only, and Capstone to validate candidate references. Assembly takes precedence over imperfect decompiler parameter recovery. No game binary was executed locally.

Addresses below are image-relative; add the configured `0x400000` for this runtime. Pseudocode and assembly are retained in `C:/Users/firmanjml/Desktop/eboot-analysis-20261130/focused-wanted-trace`. The byte checks in [wanted-clear-evidence.json](wanted-clear-evidence.json) identify key instructions and helper entry bytes in this exact source.

**Correction to the earlier analysis:** the ordinary reset does not preserve valid local appearance snapshots. Its nonzero-flag branch calls `0x2CBD570(record,0,0)`, which calls `0x2CBD3F0` and clears the record, including both profile-valid bytes and incident handles. It then regenerates/restores selected bookkeeping and increments a counter. The blank-record branch avoids that bookkeeping. That difference alone does not establish a fix for “Appearance seen.” The old mocks incorrectly modeled ordinary reset as retaining all three handles; they now model normal local clearing, with explicit fault injection for failed resets.

| Entry | Observed behavior |
| --- | --- |
| `0x53ACD60` | Internal setter `(ped*, level,1,1,1)`. Zero resolves wanted component `0x4A`, invokes `0x53ADC80(component,1)` and performs other cleanup. The three trailing flags do not select another zero-level branch. |
| `0x53ADC80` | Calls `0x2F549C0(component,4,flag)` and clears other caches/arrays. Explicit observer helper `0x55529C0(player,1)` is only called here when the **old** level is already nonpositive. |
| `0x2F549C0` | Both branches clear the three report counts at component `+0x5F81`, `+0x8211`, `+0xA4A1`. Flag zero blanks three `0x1E0`-byte records at `+0x56C0`, `+0x58A0`, `+0x5A80`; flag nonzero resets them through `0x2CBD570`. Also performs observer-list and incident cleanup. |
| `0x2CBD3F0` / `0x2CBD570` | Constructor clears valid bytes at record `+0x7E`, `+0xDE`, profile data and incident handles. Wrapper increments `+0x1B0`, regenerates timing/seed metadata for its zero arguments, and can preserve other data for different arguments. |
| `0x6BBAD60` | Native hash `0x6D738559B1B46693`: accepts a **16-byte entity reference**, validates ped/component, invokes `0x2F549C0(component,5,0)`, and conditionally queues a notification. Its official name was not recovered. Kept as the existing experiment's canonical blank-bookkeeping reset; it is not proven necessary for appearance forgetting. |
| `0x155EB30` | Builds a current appearance descriptor, including equipment details; descriptor `+0x5E` marks validity. |
| `0x537CCB0` / `0x29ACC50` | Compare appearance descriptors; they inspect validity and compare descriptor fields. Names and detailed gameplay meaning of every field remain inferred. |
| `0x155E540` / `0x5BC9340` | Recognition consumers compare a current descriptor against the selected region's local remembered profile. They also fall back through `0x5553030` to tracked records, including vehicle-related lookup paths. Thus empty local incident handles alone are insufficient evidence. |
| `0x5154A60` | Consumer combines active wanted/recognition checks, regional report banks, current descriptor construction, and the appearance comparison paths. |
| `0x5553030` / `0x554E360` | Look up remembered descriptors through tracked entity component `+0x58` maps, including regional fallback. Descriptor validity is checked before a match is returned. |
| `0x55529C0` | Iterates tracked component pool `0xC31D488`; for eligible entity types 2/3/4 and a matching player key, calls **`0x5548510(map,owner,player,0)`**. After deletion, updates timing/notifies the entity; with flag one also performs vehicle-specific cleanup. The lower-wanted cheat explicitly calls `(player,1)`. |
| `0x5548510` | Deletes matching target-player recognition records, not merely a timestamp: zero region selects all nested regions; it processes/frees `0x130`-byte records, removes nested entries, frees empty containers and erases the outer association. It uses the engine's cleanup callbacks and allocator. |
| `0x5553480` | Read-only engine query: under recognition lock `0xDCDBC30`, scans the tracked pool with similar ownership/network eligibility checks and checks for the supplied player map key. Boolean result is in **AL**. An empty result means no association in this eligible pool, not proof about every script/mission state. |
| `0x6BC01A0` | Another native clears local regional appearance descriptors/report profile fields. It does not establish deletion of the separate tracked maps, so adding it blindly would not replace observer cleanup. |

### Recognition key is not a ped-switch handle

At `0x5552B09..0x5552B49`, cleanup derives the player's pool slot from `(player - pool.objects) / pool.stride`, then uses `(control[slot] & 0xFFFE0000) | slot` as the map key. Query `0x5553480` forwards its full 32-bit input to map lookup at `0x55536A8..0x55536AB`.

This differs from the `0x07FE0000` generation mask used for ped-switch native handles. For example, control `0x800A0000`, slot five, component ID `0x60005` gives recognition key **`0x800A0005`**, not `0xA0005` or `0x60005`. The host validates the current player against the pool before deriving this key, and checks its full control bits again after readback. Existing ped switching is unchanged.

### Scope of the static result

The concrete improvement over the original setter is the unconditional call to the game's tracked-recognition cleanup, followed by a query of the tracked pool with its eligibility checks. The record reset also clears local profile validity and report counts. This establishes a coherent static path for forgetting the current player's recognition associations. It does **not** identify the exact UI property for “Appearance seen,” prove all future pursuits are prevented, or cover unknown mission-owned overrides.

## Source implementation

Only the zero option in `defs/extras.json` routes to `wanted_clear`. Nonzero options are unchanged. `src/mods.c` requires the verified game build, checks twelve helper signatures, validates current ped/pool ownership, refuses occupied/overlapping code, and uses the existing script-thread mailbox without a pad hook.

The generated **534-byte** adapter occupies image `0x8F69F60..0x8F6A176`, inside the source-verified 544-byte zero slot ending at `0x8F6A180`. `tools/stub/build-wanted-clear.sh` uses GCC `-Oz` and rejects relocations, RIP-relative data and overflow. It generates only adapter bytes, not a PS5 payload ELF.

One script visit under the recursive native lock:

1. Revalidate player identity, wanted component and tagged owner pointer.
2. Construct a full 16-byte reference through `0x8962F0`, then resolve it back through `0x6CCC70`. The constructor writes all sixteen bytes.
3. Apply ordinary wanted zero, then native `0x6BBAD60` with a two-slot reference context.
4. Require the same current player, then call `0x55529C0(player,1)` unconditionally.
5. Query `0x5553480(recognitionKey)` using an 8-bit return type. Read stars, points and the three incident handles. Return failure if any remain or the query reports an association.
6. Return the component pointer for read-only host verification. Output slot five contains retained-handle count in its low byte and tracked-query result at bit eight; slot six contains the component pointer, slot seven the player pointer. The native has no return value, so its temporary return pointer does not consume those final outputs.

The host additionally reads both profile-valid bytes in each of the three local records, all three report counts, the component's owner and current stars/points, player global, pool pointer and slot control bits. Unreadable state, any retained flag/report, recycled identity or changed player fails verification. The lookup runs while the game locks are held; later RPC readback is an immediate sample and can observe genuinely new reports. It is not an atomic long-term guarantee.

All state changes go through recovered engine routines. There are no raw writes to wanted components or recognition maps. The eight-slot result and `keep_tail` mailbox mode preserve streaming scratch `+0x90..+0xBF`.

## Verification and console test still required

The native test executes the exact generated adapter bytes with SysV trampolines. It checks reference width, stack alignment, setter/full-reset/observer/query sequencing, recursive locking, component ownership, changed player, retained records, and surviving tracked associations. The query mock deliberately dirties upper return-register bits to verify that only AL is consumed.

HTTP tests run the real Linux app against simulated ps5debug. They check correct recognition-key derivation, already-zero stars, scratch preservation, helper/pool/cave guards, retained appearance flags, report counts and tracked associations, recycled player control bits, and timeout/retry. These establish source integration and failure handling, not actual engine or HUD behavior.

Validation on 2026-11-30: `make test` passed all 47 JavaScript tests and all native adapter checks. All twelve helper signatures and 29 instruction excerpts were verified against the supplied SELF; the PS5 ELF hash remained unchanged.

After an explicitly requested ELF build, test **Player → Wanted level → 0 (None)** during an established pursuit. Record the appearance label and red/search state before and after. Without committing a new offense, allow rediscovery and check whether the old pursuit returns, both on foot and with a previously recognized vehicle. Preserve the reset log. A clear log with persistent HUD/pursuit would narrow the remaining issue to a different recognition source, UI binding or script-owned state; it must not be reported as a confirmed complete fix.
