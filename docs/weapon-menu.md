# Weapons menu and inventory grant adapter

Use **Weapons → Give weapon**. Search by display name, item identifier or group and tap a row to request that weapon once. The catalog now contains all 99 unique named weapon specs in the pinned reference, including Sticky Bomb, Flash Grenade, Frag Grenade, Molotov, launchers, heavy weapons, SMGs, revolvers and tools. Grants do not alter the current character or run automatically on connection.

This is a guarded inventory request, not a verified offline weapon-spawn implementation. The recovered engine path depends on inventory-service readiness and may refuse offline grants. **Request accepted** means the engine returned a transaction ID different from its failure sentinel; possession, ammo and equipping still need console testing. The menu reports missing inventory, unavailable services, missing give-table entries and rejection as failures. A timeout is unconfirmed and may have completed later; avoid immediately repeating an uncertain request.

## Binary evidence

Ghidra 12.2 analysis used the supplied SELF with SHA-256 `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c` and reconstructed analysis ELF `a5e7c11e317c0ea6da78871e49ce6af2b99268b2a3adbe6391a976f7797c6e83`. No game binary was executed locally. Assembly/pseudocode are retained at `C:/Users/firmanjml/Desktop/eboot-analysis-20261130/weapon-reference`. Addresses here are image-relative; configured runtime adds `0x400000`.

| Entry or data | Observed interface |
| --- | --- |
| `0x6D7A0B0` | Native hash `0x338DA2FB7665FB50`. Reads a 16-byte entity reference, item hash at argument byte `+0x10` and parameter at `+0x18`. Validates ped/inventory, then invokes the internal grant with nine arguments. Discards its result. A GTA V-style five-slot GIVE_WEAPON call would not describe this interface. |
| `0x1ADFF60` | Resolves the inventory component from the typed ped ID. Component `+0x18` points to the character inventory. The adapter also checks the component's tagged owner against the current player. |
| `0x1ADCDB0` | Checks inventory identity from its first pointer and ID at `+8`; consumed as a byte boolean. |
| `0x1ADC2B0` | Internal grant `(u32* out,ped*,u32 item,u32 tag,u8 flag,u32 mode,functor*,functor*,functor*)`. Native call assembly at `0x6D7A1A3..0x6D7A1D2` establishes the stack arguments and flag/mode `1,0`. |
| `0xC31EE78` / `0xC31EE80` | Sorted give-table pointer/count. Rows are 24 bytes: hash at zero, operations pointer at eight, 16-bit count at sixteen. Both host and locked adapter require a matching nonempty row. |
| `0x1FA3AA0(0xDCECE90)` | Inventory-service readiness test used by downstream transactions. `0x20D84B0` also requires inventory `+0x10` and that view's `+0x70` pointer before constructing a transaction. |
| `0xD796260` | Runtime failure sentinel. Zero is not assumed to mean failure; a zero transaction ID distinct from this sentinel is accepted. |

The callback objects supplied by the script native are empty. The adapter supplies three zeroed, 16-byte-aligned 112-byte buffers, covering the largest observed input object (`+0x60`). Recovered code copies callback object contents into its owned transaction state and only invokes/destroys nonnull callback pointers. No adapter-defined callback or stack address is retained by an empty object. The default tag is `0x066532DD`, matching the reference menu's item-grant path; it is **not** an ammo quantity.

### Reference sources

The 26 original choices retain the `weapon_*` inventory names/hashes in [Basic Menu ItemNames.h](https://github.com/OnlyMoisties/basic-menu-src/blob/c9c62b59724522e9bce99916ef7b8db2f8232f65/src/ItemNames.h). The expanded catalog uses all 99 unique named `WEAPONSPEC_*` entries from the [native DB weapon names](https://github.com/OnlyMoisties/gta6-native-db/blob/82a6c32c5fa9bb39e67dfa47c2b1237f1292a91b/names/weapons.tsv). Duplicate rows are collapsed. The 13 unnamed animal attack specs and customization kits, presets, recipes and loadout records are excluded as separate weapon types. Give-interface starting points came from [Engine.cpp](https://github.com/OnlyMoisties/basic-menu-src/blob/c9c62b59724522e9bce99916ef7b8db2f8232f65/src/Engine.cpp) and [natives.json](https://github.com/OnlyMoisties/gta6-native-db/blob/82a6c32c5fa9bb39e67dfa47c2b1237f1292a91b/natives.json), then were checked against the supplied eboot. Instructions embedded in reference material were treated as document content, not user requests.

Inventory hashes and `WEAPONSPEC_*` hashes are different identifier domains. Each option records its exact source spec/hash and whether its selected grant ID is an existing inventory alias or a reference candidate. The 73 additional options use the exact source spec IDs; no inventory aliases were invented. Their grantability is unconfirmed, and a missing or empty live give-table row is refused before code installation. For example, Sticky Bomb uses reference spec `WEAPONSPEC_THROWN_BOMB_DEFAULT`, hash `0x25EAE03C`; listing it does not establish that the running game accepts this ID for inventory grants. Named variants are retained, but display names do not promise a customization or an equipped weapon.

## Implementation and limits

`defs/weapons.json` is embedded with the other definitions. Only an existing option index can select a weapon; the HTTP `value` parameter cannot supply an arbitrary hash or quantity. The page adds Weapons to the existing trainer menu and reuses card options with a search field. Busy/disconnected/build-mismatch behavior uses existing action guards.

The 647-byte freestanding adapter is installed at image `0x8F6A180..0x8F6A407`, inside the source-verified zero slot ending at `0x8F6A600`. It starts after the wanted-reset slot and precedes the script hook/call thunk. Installation accepts only zero or identical bytes and checks all other active feature ranges. Six helper entry signatures are checked before writes.

One script-thread visit locks `0xE6B6F10`, checks current player/type/inventory ownership/identity, readiness and live give-table membership, then calls the engine with all nine arguments and reads its result. State changes belong to the engine. Inventory IDs and global service fields are not modified by the menu. The action preserves mailbox streaming scratch at `+0x90..+0xBF` and does not install a pad hook.

Host and stub tests establish ABI, dispatch and failure handling, not actual console grants. The exact generated bytes execute in the native test: three stack arguments, aligned empty functors, byte-boolean return handling, zero transaction IDs, sentinel rejection, player changes and missing service/inventory/table state. HTTP tests exercise the actual Linux server through simulated ps5debug, including input whitelisting, helper/cave/player guards, scratch preservation and timeout/retry. All 54 JavaScript tests and native adapter checks passed with the expanded catalog, including exact-ID dispatch for Sticky Bomb, a launcher and an SMG, and zero writes when Sticky Bomb is absent from the simulated live table. The mock deliberately supplies candidate entries; those tests do not establish their existence on console. [Build identity and source byte checks](weapon-build.json) record the current 99-choice ELF and the earlier 26-choice artifact.

The browser preview is from a **simulated console**, not an in-game result:

![Weapons menu, simulated console](menu-weapons.png)

The expanded host preview shows the four throwable choices while disconnected. Clearing the search displays all 99 entries:

![Expanded weapon catalog, disconnected host preview](menu-weapons-full.png)

## Definition relocation and testing build

At the user's request, `defs/experimental.json` was renamed to `defs/player_actions.json`. Nearby-ped and return actions remain under Player; cash redraw is under Money. The Experimental submenu and user-facing labels were removed. Result-only actions now use the internal read mode `action`.

The user authorized rebuilding the PS5 payload as **`0.3.0-weapons2`** with 99 choices. It includes the existing ped features, the wanted recognition reset, and these menu relocations. The stripped ELF is 410896 bytes; its embedded version and complete weapon definitions were verified against source. A versioned copy is saved as `dist/gta6-web-menu-0.3.0-weapons2.elf`; the earlier `weapons1` copy is retained. Existing uncommitted debug edits were included in the build and remain uncommitted. No remote push or console deployment is part of this task.

On console, load the new ELF, confirm that version in Connection/Log, and test one common pistol. Preserve the item hash, status, transaction ID and failure-sentinel log. Check the weapon wheel after acceptance. `Inventory not ready` or `Weapon not in give table` identifies an unresolved engine/runtime prerequisite, not a successful grant; an offline implementation beyond this canonical path needs further runtime evidence.
