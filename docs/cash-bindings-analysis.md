# Cash property trace from the supplied eboot

Source SELF SHA-256: `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c`. Inspected with Ghidra 12.2, with entry and call behavior checked against source bytes. Addresses below are image-relative; add `0x400000` for the configured process VA. Analyst descriptions are not recovered original symbol names.

The earlier event emitter returning did not establish delivery. The user confirmed that repeated calls left the display stale. This follow-up traces beyond the emitter and implements a separate synchronous binding experiment; it does not establish the final HUD widget or claim a tested fix.

## Recovered chain

| Image offset | Observed role |
|---|---|
| `0x3BA9540` | Allocates a four-amount event and tail-jumps into the event queue helper |
| `0x1AD44D0` | Can reject and destroy the event based on bridge, manager and queue conditions |
| `0x3BC1D90` | Constructs a listener with vtable `0xA1D94D0`; registers callback `0x6EE5CA0` for event `0x9A` |
| `0x3BC0A30` | Builds nested routing vectors beneath manager `+0x4F0 + event*0x10` |
| `0x6EE5CA0` | Reads event amounts at `+0x10/+0x18/+0x20/+0x28`, then dispatches four listener bindings |
| `0x1A4EFF0` | Dispatches a key/scope to existing current property-table entries and applicable scopes |
| `0x6ED0690` | Looks up each property, checks compatibility with type 8 or 10, and calls the normal setter using type 8 and flags 1; sets a supplied byte when accepted |
| `0x1C73700` | Looks up the property from a key/scope pair; returns null if storage/table/key is unavailable |
| `0x1C72110` | Writes through virtual `+0x18` when needed, sets dirty state and notifies dependent state through the normal path |

Setter evidence: image `0x1C7241C` checks flags against the bridge gate; `0x1C72464` checks property-storage activity. `0x1C724B9` checks type, `0x1C724D7` compares the existing value and `0x1C724F1` invokes the value writer. The normal changed-value path reaches dirty-state handling at `0x1C72539`, virtual `+0x108`, and dependent records. Its successful return also covers values already equal, so acceptance is not a visual-change counter.

## Listener bindings and routing layout

| Amount | Live key | Scope | Generation | Constructor default key |
|---|---|---|---|---|
| Combined | owner `+0xC8` | `+0xD0` | `+0xD4` | `0x00000000FAC57990` |
| Wallet | `+0xD8` | `+0xE0` | `+0xE4` | `0x000000006CD9E9F2` |
| Stash | `+0xE8` | `+0xF0` | `+0xF4` | `0x00000000B2B08393` |
| Other | `+0xF8` | `+0x100` | `+0x104` | `0x00000000F910BC27` |

The constructor's defaults come from 32-byte blocks at `0x9C7F9C0`, `0x9C87660` and `0x9C8E6E0`. Defaults are evidence about initial state, not proof of live values. The experiment reads live keys and scopes instead of hardcoding these hashes.

Manager global: `0xDCECD10`. Root routing vector for cash: manager `+0xE90`. A vector contains capacity/count as two u32s, then an eight-byte item pointer. Each 48-byte node contains key `+0`, owner `+8`, callback `+0x10`, flags `+0x18`, and a child vector at `+0x20`. Registration stores nested scope keys on branch records, and owner/target/callback on listener records. A root route count is not a widget count.

Bridge byte `0xC354F30` gates both event acceptance and listener updates. Normal setter flags 1 also require storage byte `0xC354D30 == 1`. Initialization `0x3BB5CF0` enables the latter; teardown `0x6EC54B0` disables it and clears properties. These guards must not be changed merely to force an experiment through unloaded state.

## Calling-convention detail

`0x1A4EFF0` takes manager, 64-bit key, scope, callback context and callback in ordinary SysV integer registers. It internally moves the key into XMM0 before its availability helper `0x1A4F1B0`. Some Ghidra pseudocode for that helper and tail-merged callers incorrectly presents the key as an ordinary integer-register argument. Calling that internal availability helper from a standard C declaration would be unsafe. The experiment calls the outer dispatcher, which prepares this ABI itself, and uses the original typed callback.

The callback context is four qwords: manager, amount, original setter flags `1`, pointer to an acceptance byte. No new native argument layout is guessed. It invokes neither the transaction-context routine `0x1ADD780` nor raw inventory mutations.

## Retained artifacts and limits

Focused pseudocode, disassembly and reference scans are saved in `C:/Users/firmanjml/Desktop/eboot-analysis-20261130/focused-cash-trace`. In particular: `1a4eff0`, `6ed0690`, `1c72110`, `1c73700`, `3bc0a30`, `3bc1d90`, `6ee5ca0`, `3bb5cf0` and `6ec54b0`, each with `.c` and `.asm` files. `cash-bindings-reference-scan.json` and `currency-item-code-refs.json` retain source-byte searches. Those searches are focused pattern scans, not complete whole-program xref coverage.

This establishes the normal cash-event-to-property-write chain. It does not establish which live gate, route, type or dependent UI state caused the user's previous failure. It also does not identify a verified universal HUD redraw function. The new console experiment can distinguish rejected/absent bindings from accepted property writes, after which the user can observe whether the cash display changes.
