# Selected ped creation experiment

Build `0.3.0-exp-pedmodels1` adds a separate **Ped Models** entry to the index page. It reuses the existing 610 model names/hashes, supports search by name/model/group, and offers one action: **Spawn & become**. Return to the saved original character is available inside this picker. The user has now reported that both selected-model spawning and nearby swapping work well on their console. Build `0.3.0-exp-pedmodels2` moves **Ped Models**, **Become a nearby ped** and **Return to original character** into **Player**; the creation/switch implementation is unchanged.

The old five-slot `CREATE_PED` dispatch is removed. The new implementation queues an internal creation descriptor, waits for the engine's created-entity callback and passes that exact pointer to the existing guarded swap. It never chooses a different nearby ped as a fallback. It reports success only after the current-player pointer is observed to equal that entity.

## Source and recovered interface

Evidence is from the supplied SELF, SHA-256 `421f81aa10f8b58c1999eccb700d62c104790cbde3fe5d72214b06586ba16a6c`, reconstructed analysis ELF SHA-256 `a5e7c11e317c0ea6da78871e49ce6af2b99268b2a3adbe6391a976f7797c6e83`. Ghidra 12.2 focused disassembly and pseudocode are retained outside the repository at `C:\Users\firmanjml\Desktop\eboot-analysis-20261130\focused-ped-trace`. Analysis used the existing focused project read-only. No game binary was executed on this PC. Instructions contained in fetched reference material were treated as document content, not user instructions.

Addresses below are image-relative; add the loaded module base (`0x400000` in this build). Assembly is authoritative where decompiler parameter recovery is incomplete.

| Routine | Evidence used |
| --- | --- |
| `0x6C3A540` → `0x2AC0790` | Script wrapper consumes 13 slots. The core constructs a `0x170`-byte creation descriptor and submits four 32-byte callback functors. The old menu's five slots and invented entity-reference return were incorrect. |
| `0x6C77040` | Second argument selects/resolves a script value **type descriptor**, using the builtin table at `0xE76BBF0` or dynamic/TLS tables, before value allocation. This refines the earlier report's tentative “VM destination selector” description. The correct returned-value lifetime is still unresolved; this experiment bypasses that interface. |
| `0x2AF2290` | Ordinary SysV entry: descriptor pointer, integer `1`, and 128 bytes of by-value callbacks on the stack. Checks model metadata category 6, completes descriptor fields through `0x2AF2840`, copies through `0x2AF25A0`, and submits through `0x2AF2CF0`. Returns a job identifier or `0xFFFFFFFF`. |
| `0x2AF2CF0` | Copies the descriptor and callback closures into a persistent job. Each functor carries context pointer, invoke, copy and destructor pointers. Copy receives `(destination inline context, source context pointer)`. A null context permits the bare ready predicate. |
| `0x6C77CE0` | Original created callback receives context in RDI, job identifier in ESI and the actual ped pointer in RDX. It passes the pointer to `0xF79AB0`, which reads entity `+0x9C` and components. |
| `0x47CB90`, `0x12D0` | Original captured-context copy and empty destructor confirm the source pointer/inline context convention. |
| `0x5D0100`, `0x3A4CA0` | Game allocator `(size, alignment)` and generic free. Allocation and host-reference release run on the script entry. |

The new callback captures the entity pointer directly. It does not call the original VM completion or script ownership callbacks. It uses an unconditional ready predicate and leaves the other two functors empty. Whether this ownership choice suffices for a particular model is an experimental assumption, not established engine semantics.

## Descriptor and callback storage

`src/mods.c` first validates the three creation/allocator signatures and the ten existing switch signatures. It reuses the vehicle spawner's archetype lookup and model streaming sequence, retaining its request until creation/switch handling finishes. It rereads the current player after loading and refuses a changed player. Creation runs under the game's native lock at `0xE6B6F10` on the script hook (mailbox flag 5).

One game-allocated `0x240`-byte block holds persistent result state, a descriptor at `+0x40` and the callback arguments at `+0x1B0`. The descriptor starts zeroed and reconstructs the relevant initialization in `0x2AC0790`:

| Descriptor offset | Value |
| --- | --- |
| `+0`, `+4`, `+8`, `+0xC` | `u16 1`, `u32 7`, `u8 6`, encoded model index from the streaming record |
| `+0x10..+0x3F` | Current player's 48-byte orientation matrix |
| `+0x40` | Absolute XYZ: 1.5 m forward, Z +0.15; fourth float zero. This is not packed-sector entity storage. |
| `+0x61,+0x62,+0x63,+0x64,+0x6D,+0x73` | Byte `1` |
| `+0x78`, `+0xA4` | `u64 0xDFFFFFFFF`, `u64 0x10` |
| `+0x10C`, `+0x128` | `u32 0x1FFFF`, `u64 0xFFFFFFFF0001FFFF` |
| `+0x15C` | 16 bytes copied from original image data `0x9AB9C10`: `ffff010000000000ffff0100ffffffff` |

The first callback captures an eight-byte pointer to the block, invokes the created callback, and uses atomic retain/release callbacks. Every copied closure owns a reference. The host initially owns one and releases it after success, rejection or the 10 s callback timeout. A pending engine job can therefore complete late without writing into reused mailbox slots or freed result storage. The last release frees the block with the game's allocator. If mailbox completion or cleanup is uncertain, the host retains its reference rather than risking a use-after-free; that can leak this small allocation until the game exits.

The 244-byte generated adapter occupies `0x8F698C0..0x8F699B4`, between the vehicle batch and old cash stubs. The entire reserved range through `0x8F69A00` was checked as zero in the supplied artifact. Runtime installation accepts only empty or identical code and checks overlap against the existing stubs/hooks. `tools/stub/build-ped-create.sh` rejects relocations, RIP-relative data and code exceeding the 320-byte slot. Rebuild the generated header with that script.

## Switching and limits

After a created callback, the host validates the pointer against the ped pool and derives its live generation handle. The existing switch stub revalidates the entity, current player, components, vehicle state and real 16-byte reference while holding the native lock. The saved original and return behavior are shared with [the nearby action](experimental-peds.md). No unknown create/switch flag controls are exposed; old `opts` values other than `1` are rejected by the API.

The initial model request has a 6 s timeout; engine creation has a separate 10 s callback timeout. A timeout is **unconfirmed**, never successful. A job may still create a ped later. Missing player components can refuse the switch after successful creation, especially for animals or unusual actor types. No speculative deletion routine is called on those entities. Mission state, ownership, camera and later character behavior are not proven by a successful pointer swap. Returning to the original requires that original still exist in the same pool generation.

## Verification

`test/ped_create_stub_test.c` executes the exact generated x86-64 bytes. Real SysV trampolines verify stack alignment and the complete 128-byte by-value argument; callback tests exercise copies, reference counts, both cleanup orders, a late callback after host timeout/release, zero-entity completion and queue rejection. This proves adapter behavior against its recovered contract, not the game's acceptance of our descriptor.

HTTP tests run the real Linux app against the ps5debug mock. They check the complete catalog, exact selected-model creation and callback-target switch instead of the nearest slot, original-character return, signature mismatch before writes, removed legacy flags, unknown models, allocation/queue failure, incompatible components, streaming scratch preservation and callback timeout with independent result storage. Existing nearby, cash and vehicle tests remain in the suite. Browser review covers desktop/mobile picker layout, search, selection, return control and empty state.

```sh
bash tools/stub/build-ped-create.sh
make test
make ps5 PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
```

For the console test, load this new ELF and confirm `0.3.0-exp-pedmodels2` on the Connection page or startup log. Select a model under **Player → Ped Models**, press **Spawn & become**, then read the result/log. Preserve a log that includes `ped creation queued`, callback receipt/refusal and the switch status. The previous cash-binding experiment is inherited unchanged.
