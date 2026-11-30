# Ped spawn and character-switch crash investigation

Static analysis of the supplied eboot found two concrete interface errors in the experimental ped path: the create handler consumes arguments beyond the five supplied by the menu, including the live streaming scratch record, and its return value is not the two-slot entity reference expected by the change-ped handler. These are stronger explanations than an unverified address or flag guess. The precise instruction that crashed the console remains unknown without a crash record.

This investigation did not enable ped spawning or alter the cash-redraw build. The subsequent implementation on `codex/experimental-peds` adds a guarded switch to an existing nearby ped; see [experimental-peds.md](experimental-peds.md). The old wrapper remains disabled. A later, separate raw-queue creation experiment is documented in [ped-model-creation.md](ped-model-creation.md). Daybreak is not required for this analysis.

## Artifact and method

- Source SELF SHA-256: `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c`.
- Ghidra 12.2, existing reconstructed ELF and relocated focused database; targeted disassembly and decompilation in read-only mode. No game execution.
- Module offsets below use image base zero; configured addresses add `0x400000`. An actual relocated module requires its actual load base.
- Critical instruction bytes were checked against the original SELF, independently of decompiler output. The existing REA Ghidra provider was unavailable for this 12.2 project; this evidence comes from direct Ghidra and Python, not a REA Evidence record.

| Entry | Module offset | Configured address | Observation |
|---|---|---|---|
| PLAYER_PED_ID handler | `0x6C7C1D0` | `0x707C1D0` | Writes a 16-byte reference |
| GET_ENTITY_COORDS handler | `0x6B5D2E0` | `0x6F5D2E0` | Takes that 16-byte reference and a flag; writes 16 packed bytes |
| Configured CREATE_PED handler | `0x6C3A540` | `0x703A540` | Reads arguments through slot 12; writes one qword return |
| Internal create routine | `0x2AC0790` | `0x2EC0790` | Uses optional pointer input and script VM destination machinery |
| CHANGE_PLAYER_PED handler | `0x6C7C7A0` | `0x707C7A0` | Takes player byte, 16-byte reference, three flags; returns bool |
| Internal character switch | `0x5E2A040` | `0x622A040` | Assumes character components exist after the handler's ped type test |

The native names are the repository/native database's labels, not recovered original symbols. The configured entries lead to real native wrappers in this eboot. Their bodies contradict the menu's simplified create signature.

## 1. CREATE_PED consumes live streaming scratch as arguments

`ps_run` supplies five 64-bit slots: model hash, two packed position slots, heading, and one boolean. `nc_call(..., keep_tail=1)` clears only the first ten argument slots because the streaming request occupies the remaining six.

The create wrapper unconditionally loads these inputs from its argument pointer:

| Byte offset / slot | Observed wrapper use | What the current menu provides |
|---|---|---|
| `+0x00` / 0 | Model hash into RDI | Model hash |
| `+0x08..+0x17` / 1–2 | 16 bytes into XMM0 | Packed position |
| `+0x18` / 3 | Float into XMM1 | Heading zero |
| `+0x20` / 4 | Boolean | Selected create flag |
| `+0x28` / 5 | Another boolean | Cleared, unspecified |
| `+0x38..+0x43` / 7–8 | 12 bytes copied to the internal call's stack | Cleared, unspecified |
| `+0x48` / 9 | Another boolean | Cleared, unspecified |
| `+0x50..+0x5F` / 10–11 | 16 bytes copied to internal stack arguments | Streaming request qword and model qword |
| `+0x60` / 12 | 32-bit script destination selector | First four bytes of the streaming auxiliary record |

The mapping follows the wrapper's actual register and stack moves; decompiler parameter numbering around vector arguments is imperfect.

In the internal routine, the low qword from `args+0x50` becomes R9 at image `0x2AC0BF8`. A reached branch tests R9 and then executes `mov eax,[r9+8]` at image **`0x2AC0E77`**, configured address **`0x2EC0E77`**. It subsequently reads `+0x10` and `+0x28` fields. An encoded streaming request is not a valid instance of this optional structure. A nonzero request can therefore become an invalid pointer on that branch.

This is a source-to-binary mismatch with an identifiable potential fault site. It is not proof that the historical console crashes stopped at that instruction; the branch depends on game/script state.

Increasing the supplied argument count alone also fails: `nc_call` deliberately rejects more than ten slots while `keep_tail` is enabled. Removing that protection would overwrite the live streaming request and break release/cleanup.

## 2. Create requires script VM output storage and returns a different object

The create wrapper reads a destination selector from `args+0x60`, forwards it to the internal routine, and stores only RAX in `ctx->ret[0]` at image `0x6C3A5F3`. It never writes the second result slot.

The internal routine calls image `0x6C77040` on empty/failure-result paths. That helper resolves script value storage using the destination selector, copies up to 16 bytes of result payload into that storage and returns a pointer to its value/header object. For nonnegative selectors it walks thread-local script VM activation state. Other selector bit patterns choose different storage tables. On the populated-result path, image `0x32DB970` resolves the same destination machinery and records its storage pointer in a local result wrapper; the create routine loads that pointer into R14 at image `0x2AC102F` and returns it through RAX at `0x2AC10E9`.

Consequences:

- Running inside a genuine script thread does not automatically give a fabricated call a valid output destination.
- A zero selector is not established as a safe default. The helper can look up missing storage and dereference it; the current streaming auxiliary bytes are not an intentionally selected script destination.
- The qword stored in the create return area is a script value object pointer, not the raw 16-byte reference expected by the next native. The menu clears its return buffer first, so its second requested result slot remains zero, creating the pair `{valueObjectPointer, 0}`.

There is no supported conversion from that pair to an entity reference in the current menu.

## 3. CHANGE_PLAYER_PED: layout matches, input and component assumptions do not

This wrapper reads exactly the menu's six-slot layout: low byte of slot 0, the two-slot reference at slots 1–2, and booleans at slots 3–5. Nonzero player byte is rejected. It resolves the reference with image `0x6CCC70`, checks a virtual type predicate using `0x94821659`, verifies a current player exists, then calls internal switch image `0x5E2A040`.

The create result described above is not the reference this resolver expects. A rejected reference may return false; a malformed reference is not established as safe.

Separately, the internal switch resolves several components of the old and new characters, then uses results without universal null checks. For example it calls the component resolver at image `0x226D0` for the new ped and later reads a byte at `+0x2B` from the returned component without a preceding null guard on that result. It also assumes an old-player component from image `0x11360` supports virtual calls through fields at `+0x650` and `+0x640`. The outer ped type test does not establish that every animal or ambient ped has all components required by the switch.

This explains why accepting arbitrary entries from the 610-model list for player switching is unsupported even after creation is corrected. The exact compatible model set and flag meanings remain unverified. The six-slot change-handler layout itself is not the mismatch found here.

## What was ruled out or remains uncertain

- The player reference and packed-coordinate widths used before creation agree with these wrappers: both are 16 bytes. They are not the observed mismatch.
- The current create and switch steps already use mailbox flag 5 and the script entry. Switching to that thread alone does not address the additional inputs or script VM destination.
- At the time of this investigation, the mock returned an invented two-slot ped result and accepted the five-slot create call. Those historical passing tests established the menu's own flow, not compatibility with this binary. The later existing-ped experiment removes that simulated creation success and makes any old create dispatch a test error.
- Exact original parameter names, valid auxiliary structures, destination allocation protocol, model eligibility and switch flags have not been recovered fully.
- No console crash PC, register capture, stack trace or successful ped creation was available. These findings identify concrete defects and plausible crash paths, not a runtime-verified repair.

## Requirements before a new console experiment

Recover a legitimate creation caller's complete argument construction and result-destination allocation. Use a separate argument/result area so all consumed inputs are initialized without corrupting the streaming request. Retrieve and validate the actual 16-byte entity payload through the script value lifecycle, or reconstruct the lower-level creation path with its required ownership and context. Verify creation independently before attempting a switch. Then establish the switch's required components and a compatible character model.

At the end of this historical investigation the model-creation feature remained disabled. The later raw-queue experiment is documented separately. There was no new experimental ped ELF in this investigation; the separately built manual cash-redraw ELF is unchanged.

## Saved evidence

`C:\Users\firmanjml\Desktop\eboot-analysis-20261130\focused-ped-trace` contains disassembly and recovered pseudocode for the four wrappers and six relevant helpers, Ghidra logs, and `verification.json` with source-bound byte checks and a synthetic mailbox-overlap reproduction. The reproduction uses illustrative request/model values, not captured console memory.

Reproduction scripts are in the sibling `scripts` directory: `PedTrace.java` and `verify-ped-evidence.py`. Ghidra was opened with `-readOnly -noanalysis`; the saved cash database was not modified.
