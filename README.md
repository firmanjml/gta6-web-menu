# GTA VI Web Menu

A mod menu for **GTA VI story mode** on a jailbroken **PS5** that you use from your phone. It runs on the console as a payload and serves a web page: open `http://<PS5 IP>:8744` and you get a trainer-style menu with the [GTA VI Live Mods](https://github.com/0xOthmanGTA/GTA6-Live-Mods) options plus vehicle spawning, player actions and a weapon menu. No PC stays in the loop.

| Main menu | Vehicle Spawner | Player |
|---|---|---|
| ![Main menu](docs/menu-main.png) | ![Vehicle Spawner](docs/menu-vehicle-spawner.png) | ![Player options](docs/menu-player.png) |

Screenshots from a phone connected to a PS5 on firmware 10.60.

| | |
|---|---|
| Game | GTA VI, PS5 **PPSA38500 v01.002.001** only. Other versions are detected and every option is blocked |
| Console | Jailbroken PS5 with an ELF loader (port 9021) and **ps5debug** loaded first. Written for [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG) |
| Phone | Any current browser on the same network |

> **Status: early.** Console reports so far come from one PS5 on firmware 10.60 with ps5debug-NG 1.3.2:
> the menu loads, connects and confirms the game build, and the vehicle spawner spawns vehicles. The game
> left them hanging above the player; v0.3.0 moves them to the ground in front of you, which is **not yet
> confirmed on a console**. Most other options were checked against a simulated console only
> (see [What was tested](#what-was-tested)). Save first.

## Use it

1. Start GTA VI and load into story mode.
2. Send **ps5debug-NG** to the console and wait for its notification.
3. Send `gta6-web-menu.elf` to the ELF loader (port 9021). A notification shows the address.
4. Open `http://<PS5 IP>:8744` on your phone. The menu connects to ps5debug by itself; if the game was not running yet, open **Connection** and press **Connect**.

Connecting only reads. Nothing is written to the game until you pick an option.

The page is one menu panel: tap a row to open a submenu, toggle an option or run it; the footer describes the highlighted row. With a keyboard: Up/Down move, Enter selects, Backspace goes back.

Sending the payload again replaces the running copy.

## Vehicle spawner

Open **Vehicle Spawner**, pick one of 254 vehicles (search by name) and press **Spawn**. The footer shows the phase and a timer while the model loads, then one of:

| Result | Meaning |
|---|---|
| Spawned … in front of you | The game recorded a new vehicle and it was moved to the ground 6 m in front of you |
| Spawned …, but it could not be moved to the ground | The vehicle exists but is still where the game put it (in the air above you). The log says why |
| Spawn call ran, but the game did not report a new vehicle | The call completed; look around you |
| … did not load within 6 s | Nothing spawned, the model request was released. Try again |
| This game build has no model for … | The model is not in the game's model table |
| No player found | Load into story mode first |
| The game did not run the call | Paused or in a menu. Unpause and retry |
| Game build check failed | The spawner refuses to run |

Only one action runs at a time. A second tap, or a second phone, gets "another action is still running" and nothing is queued.

### How the spawn works

The model-loading sequence is the one in XeMo's Basic Menu (`src/Engine.cpp`):

1. Look the 64-bit model hash up in the game's model table (memory reads only).
2. `StreamRequest` the model.
3. Poll `StreamReadyA` and `StreamReadyB` every 100 ms, for at most 6 s.
4. When both pass: set the "last cheat vehicle" handle to none (so the previous vehicle stays), then call the game's own cheat spawn `SpawnVehicle(hash)`, which places the vehicle next to the player.
5. `StreamRelease` the request. This runs after a spawn, after a timeout, and after an error if the game still answers. If the menu program dies in between, the next spawn releases the leftover request first.
6. Move the vehicle. The cheat spawn leaves it hanging in the air above the player, so the menu looks the new vehicle up in the game's vehicle pool by its handle and sets its position to 6 m in front of the player, the way Basic Menu v1.1 moves entities (script lock, set-matrix call, vehicle physics sync). If anything about the vehicle or the player does not look as expected, nothing is called and the result says the vehicle is still in the air.

Before step 2 it repeats Basic Menu's own checks (cheat-table entries, player present), on top of Live Mods' game-build check.

### What Live Mods' game-call interface could not do

Live Mods calls game code through a mailbox serviced on the game's pad-read thread. That mailbox can only call **script-native handlers**: functions that take one pointer to `{args, result}`.

The spawn needs three things that have no such handler:

- **The spawn itself.** The native DB's only `CREATE_VEHICLE` candidate takes a script struct handle; a plain pointer does not work. Basic Menu uses the internal `SpawnVehicle(u64 hash)` instead, an ordinary function.
- **The release.** No release native is named in the DB. Basic Menu calls the internal `StreamRelease(u16*)`.
- **The request and ready checks**, as Basic Menu does them: ordinary functions, `StreamRequest` with 8 arguments (two on the stack).

What had to change: code stubs. It is 55 bytes, sits in the same zero padding after the game code that Live Mods already uses (between its two caves), and turns a mailbox call into an ordinary call: `args[0](args[1] … args[8])`. Live Mods does the same for one fixed function (its 120 Hz stub); this one is generic. The mailbox, the hook and the cave are unchanged. The stub is only written if its area is empty, and is verified after writing.

Moving the vehicle needs a second stub (182 bytes, `tools/stub/batch.c`): it takes the script lock, runs a short table of calls and releases the lock inside one game-thread visit, because a lock must not stay held between two separate mailbox calls. It goes into the padding Live Mods used for its FPS overlay, which this menu no longer uses.

## Player actions and cash redraw

The **Player** submenu contains **Ped Models**, **Become a nearby ped**, and **Return to original character**. The user reports that both nearby swapping and selected-model spawning work well on their console. **Cash Update Hud (Experimental)** is under **Money**; its HUD effect still needs confirmation.

Set wallet cash under **Money**, then choose **Money → Cash Update Hud (Experimental)** separately. Setting cash never triggers redraw automatically.

For nearby switching, unpause, leave vehicles and stand near a person. **Become a nearby ped** tries the nearest eight live ped candidates within 30 m. It checks helper entry signatures against the supplied eboot, pool generation and character components, constructs a real 16-byte reference and calls the switch on the script thread with flags `0 0 0`. It confirms success by reading the actual player pointer. Unsupported candidates are refused. No new model is spawned.

**Return to original character** uses the original pointer and pool handle remembered before the first attempted switch in this payload session. The original must still exist, and both characters must be on foot. This is a best-effort character switch, not save-game or crash recovery. Read the action's result and **Log** after each test. See [implementation and test details](docs/experimental-peds.md).

### Ped Models: spawn and become

**Player → Ped Models** contains the existing 610-model catalog. Search by display name, model name or group, select an entry, then press **Spawn & become**. **Return to original character** is available inside this picker and under Player. The nearby-ped action remains available separately.

The old five-slot `CREATE_PED` wrapper call is still removed. This implementation uses the internal asynchronous creation queue recovered from the supplied eboot, captures the created entity through an engine callback and passes that exact entity to the guarded switch already used by the working nearby action. It does not substitute another nearby ped. Model loading has a 6 s limit; creation callbacks have a separate 10 s limit. Only an observed player-pointer change reports success.

The user has confirmed selected-model spawning works on their console. Some models may create successfully but lack the components needed to become the player. A timed-out job can still create a ped later, and a created ped is not deleted if switching is refused. Read the log before retrying. See [the recovered interface, lifetime handling and test coverage](docs/ped-model-creation.md). The earlier crash investigation is preserved in [ped-crash-analysis.md](docs/ped-crash-analysis.md).

## Weapons

Open **Weapons → Give weapon**, search by name, item identifier or group, and tap a weapon to submit one request. The menu retains 99 named weapon specs. **43 have verified standalone grant-action mappings** in `0.3.0-weapons5`; the other 56 report **No standalone grant available** before game writes. This includes Molotov, Frag Grenade and Sticky Bomb: a multi-weapon bundle is not used to grant one selected weapon.

The Ghidra recheck and live capture found that the 569-row give table contains action IDs, which differ from both weapon specs and inventory aliases. The adapter uses verified action keys and rechecks the effective weapon target on the script thread. `weapons5` corrects the route that rejected the captured story inventory `C0000003`: it verifies inventory registration, then calls the engine's allocation, weapon operation and submission helpers. The user confirmed weapon granting works after restarting the game. **Request accepted** reports a queued inventory transaction; check the weapon wheel for each selected weapon. See [recovered interfaces, mappings and console retest](docs/weapon-menu.md).

[Weapon menu phone preview — simulated console](docs/menu-weapons.png).

## Known issues

- **Spawned vehicles floated above the player** up to v0.2.1. v0.3.0 moves them in front of you after the spawn; this is not yet confirmed on a console. The log shows where the vehicle was and where it ended up.
- **6 stars:** v0.3.1 fixes the active point ceiling of 17,010, which was below the sixth-star threshold of 17,011. The action reads the current thresholds, calls the engine's point-ceiling setter and wanted setter, then verifies six stars and sufficient points through readback. It preserves the configured default and larger active caps. Engine resets or mission overrides may later change the active cap. See [six-star evidence and verification](docs/wanted-six.md).
- **Wanted level → None and appearance recognition:** Ghidra tracing confirms that ordinary zero already clears local appearance snapshots; the additional observer cleanup deletes tracked recognition associations. The guarded source experiment now checks the engine's association lookup, six local profile flags, three witness-report banks, and zero stars/points. The visible “Appearance seen” behavior still needs console testing; the testing ELF includes this reset. See [the evidence and test limits](docs/wanted-clear-analysis.md).

## Options from Live Mods

Cash, home stash, clock speed, freeze time, set time, health, stamina, invincible + stamina, enemies hold fire, wanted level (0 to 6), fix vehicle, vehicle invincible, engine, weather. They behave as in Live Mods v1.1; see its README.

Live Mods' Visual options (frame rate, FPS counter, no vignette, no depth of field, no lens flare) are not included.

Cash and stash use a debugger breakpoint the first time. ps5debug then connects back to the menu on port 755, on the console itself.

Cash and stash writes update memory only. To test the HUD separately, set the amount first, then choose **Money → Cash Update Hud (Experimental) → Run** while the game is unpaused. The action reads the current balances and calls the cash-balance event emitter; it never changes inventory quantities. The log reports whether the call completed. **Visible HUD redraw is not yet confirmed on a console.** See [cash redraw implementation and test procedure](docs/cash-redraw.md).

## Notes

- **Story mode only.** Use at your own risk and save often. Changes live in the game's memory and reset when the game restarts.
- Live Mods v1.1 has no automatic online check, only the game-build check and this notice; that is unchanged here. Basic Menu's PSN-reachability lock runs inside the game process and could not be reproduced over ps5debug. Do not use this online.
- **Anyone on your network can open the page**, just as anyone on your network can already reach ps5debug. Do not forward the port to the internet.
- **"Add to Home Screen" gives you an icon, not a full install.** The page is plain HTTP on a LAN address, so browsers will not run its service worker or offer "Install app". Run the Linux build behind HTTPS (for example `tailscale serve 8744`) if you want a real installable PWA.
- A browser cannot talk to ps5debug directly (it speaks raw TCP), which is why the payload exists. Hosting the page on Vercel or similar cannot work for the same reason.

## Run it on a PC instead

The same program builds for Linux and relays from a PC, Raspberry Pi or NAS:

```sh
make linux
./dist/gta6-web-menu 192.168.1.20        # the PS5's IP; page on http://<this machine>:8744
```

Cash and stash need the console to reach this machine on TCP 755.

## Build

```sh
# PS5 payload: needs clang, lld and the ps5-payload-sdk (github.com/ps5-payload-dev/sdk, release zip)
make ps5 PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk       # -> dist/gta6-web-menu.elf
make send PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk PS5_HOST=192.168.1.20

make linux                                           # -> dist/gta6-web-menu
make test                                            # needs Node.js 20+
```

| Path | Contents |
|---|---|
| `src/main.c` | Entry point (PS5 payload and Linux) |
| `src/http.c` | HTTP server and API |
| `src/app.c` | Session state, one-job-at-a-time worker, JSON for the page |
| `src/mods.c` | Mod engine from Live Mods v1.1, ported to POSIX, plus the vehicle spawner (`vspawn`) |
| `src/ps5rpc.c` | ps5debug client from Live Mods, ported to BSD sockets |
| `src/json.c` | JSON parser from Live Mods (unchanged) |
| `defs/gta6_ppsa38500_0100.json` | Live Mods v1.1 card definitions, with the Visual cards removed |
| `defs/vehicle_spawner.json` | Spawner card: offsets from Basic Menu, the 254 models |
| `defs/ped_spawner.json` | Selected-model creation card: 610 model names from the native DB |
| `defs/player_actions.json` | Nearby-ped switch and return to original character |
| `defs/weapons.json` | 99 named weapon choices, with source IDs and guarded grant requests |
| `defs/extras.json` | Changes to Live Mods cards (6 stars, wanted level None) |
| `web/` | The page (embedded in the executable) |
| `tools/stub/` | Source and build script of the batch stub (`src/stub_batch.h` is generated from it) |
| `test/` | Simulated console, end-to-end tests, native stub tests |

## What was tested

`make test` runs 32 checks, all against a **simulated** console (`test/mock_ps5.js`: a ps5debug server in front of a model of the game's memory, pad-read hook and the five Basic Menu functions). They show the menu does what it is meant to do; they cannot show that the real game reacts the same way.

- Both stubs' exact bytes are executed natively on x86-64 (same calling convention as the PS5): all arguments arrive, the stack is aligned, results are stored and chained, the lock is taken and released.
- Placement: the vehicle ends up 6 m in front of the player with the lock held during the move; a missing pool, a missing handle or a paused game leave it alone and say so.
- Spawn: request, wait, spawn, release, in that order with Basic Menu's arguments.
- Timeout, unknown model, paused game, pause in the middle of a load, menu program killed mid-spawn: nothing is spawned by mistake and no model request is left behind.
- Duplicate requests are refused; the page keeps answering during a slow load.
- Wrong game build, cheat-table mismatch, no player, stub area already in use: refused with nothing written.
- Live Mods cards of each type still work through the ported engine.
- Existing-ped switch: exact generated stub bytes execute in native tests; HTTP tests cover nearby selection, original-character return, stale handles, helper mismatch, refused components and script timeout. Selected-model creation has separate native ABI/lifetime tests and HTTP tests for exact callback-target switching, allocation/queue failures and timeouts.
- All 254 vehicle and 610 ped model hashes recompute from their names.

Not tested by me: anything on a real PS5. Reported from one console (firmware 10.60): the payload, the page, connecting, the hook and call stub, the script-thread hook, model loading and the vehicle spawn work. Still unreported: the cash/stash breakpoint on the console and most other options.

## Console test procedure

Save your game first. Keep a way to send payloads ready. Do each step only if the one before passed.

1. **Payload starts.** Game in story mode, ps5debug-NG loaded, send the ELF. Expect a notification with the address. Open the page. *Fail: no notification, or the page does not load.*
2. **Connect is read-only.** The header should say "Connected · game running · FW 10.xx" with no version warning. *Fail: "unsupported game version" (wrong build: stop here) or "ps5debug is running but the game is not".*
3. **A known-good card.** Press Wanted level ★, then None. The star options use the existing native path; None now uses the separately guarded recognition reset described above. Read its log and test appearance recognition separately. *Fail: game freezes or crashes. Stop; the spawner uses the same path.*
4. **First spawn.** On foot, in an open area, pick **Sanchez** (one of Basic Menu's quick spawns) and press Spawn. Expect "Spawned … next to you" within a few seconds and a bike near you.
5. **Repeat and release.** Spawn two more different vehicles. Each should load and appear; the earlier ones stay.
6. **Timeout path.** Open the pause menu, press Spawn. Expect "The game did not run the call". Unpause, spawn again: it should work.
7. **Double tap.** Tap Spawn twice quickly. Expect one vehicle.

If step 4 crashes the game, the cause is most likely the call stub's location or the scratch memory on real hardware. Please open an issue with the log from the page.

## Credits

This project is built on other people's work:

- **0x6162**: [GTA VI Live Mods](https://github.com/0xOthmanGTA/GTA6-Live-Mods) (X [@0x6162](https://x.com/0x6162) · GitHub [0xOthmanGTA](https://github.com/0xOthmanGTA)). The mod engine, the ps5debug client, the JSON parser and the card definitions other than the spawner, ped and extras files come from Live Mods v1.1.
- **XeMo**: [basic-menu-src](https://github.com/insertwhatever/basic-menu-src) and its later version at [OnlyMoisties/basic-menu-src](https://github.com/OnlyMoisties/basic-menu-src). The spawner's model-loading sequence, its function and data offsets and the vehicle model list come from Basic Menu; the way a spawned vehicle is found and moved (vehicle pool, script lock, set-matrix, physics sync) comes from Basic Menu v1.1. Vehicle display names, ped model names and native information come from XeMo's [GTA VI native DB](https://github.com/OnlyMoisties/gta6-native-db).
- **ZiZc3**: [VI-Patch](https://github.com/ZiZc3/VI-Patch), whose approach of running code inside script native handlers Live Mods' script-thread hook follows.
- The **ps4debug / ps5debug / ps5debug-NG** authors, for the debugger payload and its protocol documentation. ps5debug-NG is a separate payload and is not included here.
- **John Törnblom** and contributors: ps5-payload-sdk, used to build the payload.

## License

Same terms as the projects it builds on: give credit, keep it open source in a public repository, and do not sell it. See [LICENSE](LICENSE).

This is an unofficial fan project, not affiliated with or endorsed by Rockstar Games, Take-Two Interactive or Sony Interactive Entertainment. It contains no game code or assets. For use with a copy of the game you own, in offline story mode only.
