# Existing-ped switch

This branch adds **Experimental** to the index page's main menu, containing cash redraw and two character actions. It implements the user's alternative of changing player to a ped: it switches to an existing nearby ped. This original nearby action does not create models. The subsequent separate **Ped Models** picker uses a raw creation queue and then this same guarded swap; see [ped-model-creation.md](ped-model-creation.md). The user has since confirmed that the nearby swap and selected-model spawning work well on their console. In `0.3.0-exp-pedmodels2`, both ped actions and original-character return are under **Player**; **Money** now contains cash redraw. The definitions are in `defs/player_actions.json`; the Experimental menu was removed at the user's request.

The eboot identity and detailed creation defects are recorded in [ped-crash-analysis.md](ped-crash-analysis.md). The old five-slot CREATE_PED path is disabled even if a caller loads its historical definitions manually.

## Dispatch and validation

`ped_switch` in `src/mods.c` requires a positively verified build. Before any hook/stub write it compares ten helper entry signatures, each 24 bytes, to this exact supplied SELF. A mismatch blocks the ped action without blocking unrelated menu features. `src/ped_signatures.h` records those bytes.

The host scans the current ped pool at image offset `0xDCECE80`, bounds capacity to 8192 and stride to `0xA0..0x10000`, and validates active flags, slot generation, type byte 3 and the object's component ID. Position uses the same packed-sector decoder as vehicle placement. Only the nearest eight candidates within 30 m are tried. Empty or malformed pools cause no writes. The remembered original character is selected directly by its saved pointer and pool-generation handle for return.

The generated 1107-byte stub occupies image `0x8F69B00..0x8F69F53`, within the existing unused code-padding region ending at `0x8F6A180`. Installation requires empty or identical bytes and refuses overlap with cash, hooks and the vehicle stubs. No extra bss scratch is allocated. Four input slots and six output slots use the existing mailbox, leaving streaming-request scratch intact.

The stub runs on the script entry (flag 5), takes the game's recursive native lock and revalidates current player identity and both pool generations. For both characters it requires:

- Type component at helper `0x226D0`, including non-null data at `+0x18`.
- Player component at `0x11360`, with non-null virtual dispatch fields at `+0x640`/`+0x650` and a non-null object vtable behind the latter.
- Task component at `0x62F170` and appearance component at `0x8DB50`.
- Vehicle component at `0x113B0` and no vehicle handle (`+0x984 == 0x1FFFF`).

These guards address observed assumptions of the internal switch; they do not prove that every ped passing them supports all player behavior.

It builds a real 16-byte reference with ordinary SysV helper image `0x8962F0(ped, out, 2)` and verifies that resolver `0x6CCC70` resolves it back to the same object. It then calls native wrapper `0x6C7C7A0` with a separate local context and six initialized slots `{0, ref[0], ref[1], 0, 0, 0}`. The native wrapper provides its own type predicate. The stub always releases its outer native lock on normal return and reports success only if the player global now equals the target. The host reads that global again before reporting success.

Flags `0 0 0` are an explicit experimental choice; their semantic names and a preferred combination are not established. The host tries another candidate only for stale handles, missing components or vehicle-state refusals. It does not retry a native rejection or an uncertain timeout.

The original pointer, handle and PID are remembered before first dispatch, including an attempt whose completion becomes uncertain. Return performs the same validation and refuses a despawned or recycled original. Records live only in the payload session; restarting the payload loses them. Repeated switches retain the first original.

## Results and limits

The action row retains a readable result, including `Player changed`, `Original character restored`, missing target/components, helper mismatch or incomplete call. Detailed status codes are logged: 1 success, 2 changed current player, 3 missing pool, 4 stale identity, 5 component refusal, 6 invalid reference, 7 native rejection, 8 vehicle refusal. Component refusal detail identifies which check failed (1–5 current player, 9–13 target).

The game may still crash or behave incorrectly after a successful switch: mission state, ownership, cameras, inventory, actor roles and other deeper model assumptions are not fully recovered. Native-lock protection and pool checks reduce specific risks; they are not a claim of console safety. No game process was executed during development.

## Console report and pool-handle correction, 2026-11-30

The first console test repeatedly reported `No nearby ped within 30 m`, before any ped stub dispatch, and therefore `No original character saved` on return. That report does not establish whether the test area contained eligible NPCs, but source comparison exposed a definite filter bug: the original implementation compared the upper bits of the typed component ID at entity `+0x9C` with the pool's generation bits. These are different handle domains.

Direct Ghidra evidence in the supplied eboot: component resolver image `0x226D0` requires type bits `(id & 0x3E0000) == 0x60000`; pool consumer image `0x278F40` validates a generation handle against pool state and only then reads entity `+0x9C` to call a component helper. Slot iterator image `0x162500` likewise reads the component ID after active-slot validation. The corrected scanner constructs `(state & 0x7FE0000) | slot` as the pool handle, validates the component ID's type and slot separately, and passes that component ID to component helpers inside the stub. Return bookkeeping saves the pool handle, preserving generation checks.

Tests deliberately use component IDs `0x60000/0x60001` and independent pool handles `0xA0000/0xA0001`; these are illustrative test values, not console captures. Tests require component helpers to receive the former, the pool validator to use the latter, and a recycled pool generation to be rejected. The HTTP mock also uses differing handle domains so the old scanner would fail its happy-path test.

Every attempt now logs pool capacity, stride, active mask, both current-player handle forms, player position, and counts for active other slots, unreadable objects, wrong type/ID, invalid positions and distance rejection. This distinguishes a filter failure from an empty area in the next console test. If an older ped stub was installed, restart the game before testing the changed stub; it intentionally will not overwrite different installed code.

The pool fix first identified itself as `0.3.0-exp-pool2`. The combined diagnostic ELF was `0.3.0-exp-diag3`; the cash-binding experiment is `0.3.0-exp-cash4`. The version is shown in `/api/state`, the Connection page's Menu row, and a startup `Build:` log line. Both contain the same ped handle correction and scan details. An attempt that reaches `No nearby ped within 30 m` in either build necessarily logs the pool and scan detail lines first. A log without those lines matches an older implementation; confirm the loaded payload version before interpreting another empty scan. Reloading only the browser does not load a different ELF into the console.

## Verification and build

`test/ped_stub_test.c` executes the exact emitted x86-64 bytes with real SysV trampoline functions and a bounded fake game image. It checks stack alignment, lock/unlock, reference width, all six initialized switch slots, success confirmation, both characters' missing components, stale pool generations, invalid reference, vehicle states, missing player/pool and native rejection. HTTP tests exercise the real Linux app, selection/return bookkeeping, script routing, refusal of the old creation-wrapper dispatch, signature mismatch and timeout behavior against simulated ps5debug. These do not establish console compatibility.

```sh
bash tools/stub/build-ped.sh
make test
make ps5 PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
```

For console testing: save first, start supported story mode, connect, stand on foot near a person, run **Player → Become a nearby ped**, inspect the result and Log, then try **Return to original character** while the original still exists. Test cash independently by writing under Money then pressing **Money → Cash redraw**. Do not infer HUD behavior from mailbox completion alone.
