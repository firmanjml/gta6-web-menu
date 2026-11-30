# Weapons menu: verified standalone grant actions

`0.3.1` retains the 99 named weapon choices and the **43 verified standalone action mappings** introduced in `0.3.0-weapons5`. The user confirmed weapon granting works after restarting the game. The other 56 choices return **No standalone grant available** before code installation or game writes. A mapping establishes the requested target; it does not prove every choice was tested. **Request accepted** still means only that the inventory engine returned a non-failure transaction ID; check the weapon wheel.

## Inventory identity failure in weapons4

The reported Hillinger Boomer and Aluminum Bat requests resolved their action keys, then returned status 5 before calling the grant engine. The retained read-only capture `weapon-identity/live-identity.json` records inventory ID `C0000003`. The complete assembly for `0x1ADCDB0` shows that it accepts special IDs `C0000001`, `C0000006`, `C0000007` and `C0000008`, but returns zero for the captured `C0000003`, including when that ID appears in the active collection. It is an eligibility filter for the old grant path, not a general inventory-registration check. Removing the adapter's check alone would still fail inside `0x1ADC2B0`, which calls the same filter.

Fresh focused Ghidra exports in `C:/Users/firmanjml/Desktop/eboot-analysis-20261130/weapon-local-route` establish an alternative engine path: allocate a transaction with `0x20D84B0(inventory,0,tag,0)`, call the verified singleton weapon operation `0x2E39410(operation,player,NULL,state32,transaction,0,tag)`, then submit with `0x1EC3B50(out,inventory,&transaction)`. The submission helper releases empty/rejected transactions. These helpers do not call the old eligibility filter. The weapon operation retains its own registry/service/limit checks and constructs engine-owned operations and callbacks.

The adapter now requires `0x1C681D0(*0xDCDBCA8,inventory.id) == inventory`, which checks the full ID against its registered object. It also retains the player/component-owner, readiness, action and target checks. It never changes inventory IDs, collection mappings, services or grant tables. The new diagnostic includes the inventory ID and local transaction route. The prior native mock used always-accepted ID `C0000001`; the regression now uses captured ID `C0000003`, rejects an incorrect registered pointer, and verifies allocation/add/submission arguments and failure cleanup.

REA opened and verified the analysis ELF identity, but native decompilation returned `provider_unavailable`: its connected Windows provider is unconfigured and excludes ELF targets. The existing Ghidra 12.2 project was therefore queried directly, read-only, with changes discarded. The exports are ordinary Ghidra evidence, not REA Evidence records. [The identity investigation record](weapon-inventory-identity.json) records sources, checks and remaining unknowns. The user subsequently confirmed weapon granting works after restarting the game.

## Console failure and Ghidra recheck

The original count-width bug is fixed: the engine loads a 16-bit count at image `0xC31EE80`. The new console log showed a readable table with **569 rows**, followed by **Weapon not in give table**. Read-only capture confirmed that none of the previous 99 selected IDs, including the 26 inventory aliases, was a key in that table.

Fresh Ghidra 12.2 exports from the supplied eboot establish why: this is a table of **grant actions**, not weapon types. An action can add one weapon, several weapons, or other inventory operations. Weapon-spec, inventory-alias, preset, and grant-action IDs are different domains. `weapons3` incorrectly used a spec or inventory alias directly as an action key. Its mock supplied those incorrect keys, so its passing tests did not detect the domain error.

The source SELF has SHA-256 `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c`; the reconstructed analysis ELF has SHA-256 `a5e7c11e317c0ea6da78871e49ce6af2b99268b2a3adbe6391a976f7797c6e83`. Ghidra opened the durable `focused-cash-trace/ghidra-project/CashRelocated` project read-only, without rerunning whole-program analysis. The older broad project has no imported program. Fresh assembly, pseudocode, live table/registry captures and resolved action rows are under `C:/Users/firmanjml/Desktop/eboot-analysis-20261130/weapon-recheck`; the original eboot was not executed locally.

| Selected weapon | Weapon spec | Verified standalone action |
| --- | --- | --- |
| AdB M350 | `D1882243` | `50D7BED9` |
| Goodwin LMG 6 | `F2FB85F4` | `2D58B65E` |
| Girardi ES9 | `362C337E` | `6B1FA28F` |
| Vom Feuer VF5 | `9B877501` | `33268E11` |

The captured spec registry contains 98 of the 99 catalog specs; `Ayo! Security!` is absent. Molotov and Frag Grenade exist as weapon specs but have no resolved grant action in this capture. Sticky Bomb appears in action `B1A12B5E`, which has six weapon operations. That bundle is excluded because selecting Sticky Bomb should not give five additional weapons. Overall, 67 catalog specs occur in resolved actions, and 43 have an unconditional single-operation action of the verified weapon-add type. These are observations from one loaded story session, not a claim that the other weapons cannot be created by another engine path.

## Recovered interfaces

Addresses below are image-relative; the configured runtime adds `0x400000`.

| Address | Evidence |
| --- | --- |
| `0x32F8110`, `0x32F8770` | Load/merge grant-action records and sort their 24-byte rows. |
| `0xC31EE78`, `0xC31EE80` | Sorted action table pointer and **u16** count. Each row contains action hash at zero, operation pointer array at eight, and u16 operation count at sixteen. The neighboring u16 at `+0x82` is capacity. |
| `0x1ADC2B0` | Internal grant `(u32* out,ped*,u32 action,u32 tag,u8 flag,u32 mode,functor*,functor*,functor*)`. Searches the action key, allocates a transaction, dispatches the row's operations and submits it. |
| `0x6D7A0B0` | Native wrapper for that grant interface, hash `0x338DA2FB7665FB50`. Uses a 16-byte entity reference and discards the transaction result. It is not a conventional five-slot GIVE_WEAPON wrapper. |
| `0xA32FA80` | Vtable of the captured 48-byte weapon-add operation. Predicate pointer at `+0x10`; direct spec, preset and kit IDs at `+0x18/+0x1C/+0x20`; engine quantity at `+0x24`; flags at `+0x28`. |
| `0x2E39410` | Weapon-add operation's virtual method at vtable `+0x28`. Resolves the target spec and appends engine-owned transaction operations. |
| `0x1AD8CB0` | Target resolver: preset ID through registry `0xD827428`, then kit through `0xC150210`, then direct spec through `0xD827420`, with the engine's legacy-item fallback. The returned spec's hash is at `+0x1C`. |
| `0x1ADFF60` | Inventory component lookup. Component `+0x18` is the character inventory; its tagged owner must match the player. |
| `0x1ADCDB0` | Old grant-path eligibility filter; rejects the captured story inventory ID `C0000003`. Not used by weapons5. |
| `0x1C681D0`, `0xDCDBCA8` | Inventory lookup by full ID, and manager pointer. The registered object must equal the player's inventory. |
| `0x20D84B0`, `0x1FA3AA0` | Transaction allocation and service readiness. Inventory view `+0x70` and four service records participate in readiness. |
| `0x1EC3B50`, `0x1EC3C60` | Submit engine-owned operations; the former releases empty/rejected transactions. Neither applies the old eligibility filter. |
| `0xD796260` | Runtime failure sentinel. Zero is not assumed to mean failure. |

The read-only service capture contains four local `story000:/data/itemdatabase/catalog*` records, nonnull service pointers, service state 3 and a nonnull inventory view. This does not establish a successful readiness call or grant, but it does not justify forcing online-service fields. No service or inventory-identity patches were added.

A separate inventory create-transaction path was also decompiled (`0x6BE3B90`, `0x6BE8EB0`, `0x6BE1F00`, `0x56C32D0`, `0x6C03F60`, `0x6C043C0`, `0x56C4F00`). Its script typed objects, descriptor construction, ownership and completion behavior are not yet established sufficiently for a weapon adapter. It is not used as a fallback.

## Implementation and checks

[The mapping evidence](weapon-grant-actions.json) records the 43 selected actions, target spec and exact operation fields. `src/weapon_grants.h` holds the corresponding allowlist. Source spec IDs now select requests; the 26 old inventory aliases remain search/provenance data only.

Before installation, the host verifies the build and nine helper signatures, finds the selected action, requires exactly one operation, checks its vtable, absent predicate and exact direct/preset/kit/quantity/flag fields. One locked script-thread visit repeats row and operation checks, calls the recovered target resolver, and requires its result to equal the selected weapon spec before allocating, adding and submitting a local transaction. It also repeats player, owner, inventory registration and service checks. A changed target returns **Grant target not verified**. Engine-defined quantities and flags are preserved; no invented grant rows or global table edits are used.

The adapter no longer supplies the old wrapper's three callback objects. The verified weapon operation constructs its own engine callbacks. A zeroed 32-byte operation result has singleton index zero, matching the original caller. The default tag is `0x066532DD`, not an ammo quantity. An accepted transaction does not establish possession, ammunition or equipping. A timeout remains unconfirmed and may have completed later.

The generated adapter is **857 bytes**, occupying image `[0x8F6A180, 0x8F6A4D9)` inside the source-verified zero slot ending at `0x8F6A600`. Installation permits zero or identical bytes only and checks active feature overlaps. Mailbox streaming scratch at `+0x90..+0xBF` is preserved; no pad hook is installed by this action.

The native test executes the exact generated bytes and checks action/spec separation, allocation/add/submission ABI, zeroed operation state, failure cleanup, allocation failure, byte readiness, both zero and nonzero failure sentinels, u16 count, singleton row, predicate/vtable/operation fields, target resolution, player and registration guards. HTTP tests use distinct spec/action keys and cover Hillinger Boomer, Aluminum Bat, heavy weapons, launcher, SMG, unsupported throwables, missing rows, bundles, conditional/changed operations, target mismatch, input whitelisting, scratch preservation and timeout/retry. Simulated tests do not establish console grants.

## Console retest

Load `dist/gta6-web-menu-0.3.0-weapons5.elf` and confirm **0.3.0-weapons5** in Connection/Log. Restart the game first if an older weapon adapter was installed: different code in the slot is deliberately not overwritten. Try **Hillinger Boomer** or **Aluminum Bat** once, unpaused. Retain the spec/action line, inventory ID, engine status, transaction ID and failure sentinel, then check the weapon wheel. `Inventory not ready`, `Inventory identity invalid`, a rejected transaction or no visible weapon remain distinct unresolved results.

The 99-choice UI and previous builds are retained. Earlier version identities and [the current build record](weapon-build.json) distinguish the count fix from this action-domain correction. The existing uncommitted cash-debug changes remain intact.
