# GTA VI Web Menu

A mod menu for **GTA VI story mode** on a jailbroken **PS5** that you use from your phone. It runs on the console as a payload and serves a web page: open `http://<PS5 IP>:8744` and you get a trainer-style menu with the [GTA VI Live Mods](https://github.com/0xOthmanGTA/GTA6-Live-Mods) options plus a **vehicle spawner**, a **weapons menu** and **ped models**. No PC stays in the loop.

| Main menu | Vehicle Spawner | Player | Weapons |
|---|---|---|---|
| ![Main menu](docs/menu-main.png) | ![Vehicle Spawner](docs/menu-vehicle-spawner.png) | ![Player options](docs/menu-player.png) | ![Weapons](docs/menu-weapons.png) |

Screenshots from a phone connected to a PS5 on firmware 10.60.

| | |
|---|---|
| Game | GTA VI, PS5 **PPSA38500 v01.002.001** only. Other versions are detected and every option is blocked |
| Console | Jailbroken PS5 with an ELF loader (port 9021) and **ps5debug** loaded first. Written for [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG) |
| Phone | Any current browser on the same network |

> **Status: v0.4.0.** Faster actions and a restructured engine; **not yet tested on a console.** v0.3.1 was reported
> working on a PS5 (firmware 10.60, ps5debug-NG 1.3.2): connecting, the vehicle spawner, six stars, wanted level
> None, ped spawn and weapons. The other options were checked against a simulated console only (see
> [What was tested](#what-was-tested)). Save first, and go back to v0.3.1 if something that worked there does not.

## Use it

1. Start GTA VI and load into story mode.
2. Send **ps5debug-NG** to the console and wait for its notification.
3. Send `gta6-web-menu.elf` to the ELF loader (port 9021). A notification shows the address.
4. Open `http://<PS5 IP>:8744` on your phone. The menu connects to ps5debug by itself; if the game was not running yet, open **Connection** and press **Connect**.

Connecting only reads. Nothing is written to the game until you pick an option.

The page is one menu panel: tap a row to open a submenu, toggle an option or run it; the footer describes the highlighted row. With a keyboard: Up/Down move, Enter selects, Backspace goes back.

Sending the payload again replaces the running copy.

## The menus

The main menu has six groups, plus **Connection** and **Log**. Changes live in the game's memory and reset when the game restarts, so turn options on again after a restart or after loading a save.

### Vehicle

| Option | What it does |
|---|---|
| **Vehicle Spawner** | Pick one of 254 vehicles (search by name) and press **Spawn**. The vehicle appears in front of you and can be left floating in the air; shoot it and it drops to the ground (see [Known issues](#known-issues)). Use it on foot, unpaused |
| **Fix vehicle** | Repairs the vehicle you are in |
| **Vehicle invincible** | On / Off. The vehicle you are in cannot be damaged |
| **Engine** | On / Off. Turns your vehicle's engine on or off |

The spawner shows the phase and a timer while the model loads (up to 6 s), then the result:

| Result | Meaning |
|---|---|
| Spawned … in front of you | The vehicle was created and moved 6 m in front of you |
| Spawned …, but it could not be moved to the ground | The vehicle exists but is still where the game put it, above you. Shoot it to bring it down. The log says why |
| Spawn call ran, but the game did not report a new vehicle | The call completed; look around you |
| … did not load within 6 s | Nothing spawned. Try again |
| This game build has no model for … | The model is not in the game's model table |
| No player found | Load into story mode first |
| The game did not run the call | The game is paused or in a menu. Unpause and retry |
| Game build check failed | The spawner refuses to run |

Only one action runs at a time. A second tap, or a second phone, gets "another action is still running" and nothing is queued.

### Player

| Option | What it does |
|---|---|
| **Health → Full health** | Restores full health |
| **Stamina → Fill** | Refills stamina once |
| **Invincible + stamina** | On / Off. You cannot die and stamina never runs out |
| **Enemies hold fire** | On / Off. Enemies aim at you but do not shoot (helicopters still do) |
| **Wanted level** | Sets your stars. **None** clears the wanted level and the game's search and recognition records, so the stars disappear and being seen again does not bring the pursuit back. **1 to 5** set that many stars. **★★★★★★** sets six stars. New offences still raise your level as normal |
| **Ped Models** | Lists 610 models, people and animals (search by name, model or group). **Spawn & become** creates the ped in front of you and switches you to it |
| **Become a nearby ped** | Switches you to the nearest person within 30 m. Peds that cannot be switched to are skipped |
| **Return to original character** | Goes back to the character you were before your first switch, as long as that ped still exists |

Notes:
- **Invincible + stamina** and **Enemies hold fire**: turn them on again after loading a save.
- **Six stars** raises the game's active star limit. A mission or a restart can lower it again.
- **Ped Models, Become a nearby ped, Return**: save first, be on foot and unpaused. If the result is "not confirmed", a ped that was queued late may still appear, so check the log before trying again. Some animals and unusual characters cannot be switched to; you stay as you were.

### Weapons

| Option | What it does |
|---|---|
| **Give weapon** | Pick one of 99 named weapons (search by name, item name or group) and the menu asks the game's inventory to add it |

- **43 of the 99** can be given. The other 56 answer **No standalone grant available** and nothing is changed.
- **Request accepted** means the inventory took the request. Check the weapon wheel; it does not say anything about ammunition or what is equipped.
- If it says **Inventory not ready**, wait a moment and try again.

### World

| Option | What it does |
|---|---|
| **Clock speed** | How fast in-game time passes: 1 game minute = 1 real minute, Slow (x0.5), Normal, Fast (x2), Very fast (x10) |
| **Freeze time** | Freezes the clock at the current time |
| **Set time** | Sets the clock to a time you type (like 08:30), or Morning 08:00, Noon 12:00, Evening 19:00, Midnight 00:00 |
| **Weather** | Changes the weather at once: Sunny, Clouds, Overcast, Overcast dark, Misty, Fog, Drizzle, Shower, Rain, Thunder, Thunderstorm, Hurricane, Sandstorm |

### Money

| Option | What it does |
|---|---|
| **Cash (wallet)** | Sets your cash to the amount you type (max 20,000) |
| **Home stash** | Sets the money in your home stash (max 20,000) |
| **Cash Update Hud (Experimental)** | Tries to refresh the on-screen balance after you set cash or stash. It does not work yet (see [Known issues](#known-issues)). Set the amount first, then run it unpaused and check the balance in the game. **Run** is the full refresh; **Event only** is the lighter variant that only sends the update event |

Cash and stash use a debugger breakpoint the first time. ps5debug then connects back to the menu on port 755, on the console itself.

### Connection and Log

**Connection** shows whether ps5debug and the game are reachable, the game version and the payload version, and has the **Connect** button. **Log** shows what the menu did and why an option failed. Attach it when you report a problem.

## Known issues

- **Spawned vehicles can float in the air.** Shoot the vehicle and it lands on the ground.
- **Cash Update Hud does not refresh the on-screen balance yet.** Cash and Home stash are written correctly, but the cash shown in the game can stay out of date. The option is experimental.
- **Weapons:** only 43 of the 99 weapons can be given. The other 56 answer **No standalone grant available** (see [Weapons](#weapons)).

## Notes

- **Story mode only.** Use at your own risk and save often. Changes live in the game's memory and reset when the game restarts.
- Live Mods v1.1 has no automatic online check, only the game-build check and this notice; that is unchanged here. Basic Menu's PSN-reachability lock runs inside the game process and could not be reproduced over ps5debug. Do not use this online.
- **Anyone on your network can open the page**, just as anyone on your network can already reach ps5debug. Do not forward the port to the internet.
- **"Add to Home Screen" gives you an icon, not a full install.** The page is plain HTTP on a LAN address, so browsers will not run its service worker or offer "Install app". Run the Linux build behind HTTPS (for example `tailscale serve 8744`) if you want a real installable PWA.
- A browser cannot talk to ps5debug directly (it speaks raw TCP), which is why the payload exists. Hosting the page on Vercel or similar cannot work for the same reason.

## How it works

The payload runs on the console and talks to the game through ps5debug. It reads the game's memory to check the game version, then writes a few small pieces of code into empty space after the game's own code. Each is only written if that space is empty, and is checked after writing. Options run as one short call on the game's script thread, through the game's own functions. Nothing is written to the game until you pick an option.

An option takes effect on the game's next frame. The page gets the result in the answer to the tap itself, so there is no polling delay, and the checks of the game's code, the hooks and the stubs are done once per connection instead of before every action. An option made of several calls (Full health is three) still takes one frame per call.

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

JavaScript is formatted with Prettier (`.prettierrc`). The stubs in `src/stubs/` are committed as machine code; `tools/stub/build.sh` rebuilds them and is only needed after changing a stub source.

| Path | Contents |
|---|---|
| `src/main.c` | Entry point (PS5 payload and Linux) |
| `src/http.c` | HTTP server and API |
| `src/app.c` | Session state, one-job-at-a-time worker, JSON for the page |
| `src/mods.c` | Mod engine: definition loader, memory-patch cards, state refresh, apply (started as Live Mods v1.1) |
| `src/nativecall.c` | Running code in the game: the two hooks, the command mailbox, the code stubs and their registry, the step runner |
| `src/game.c`, `src/game.h` | What the features share about the game's memory: entities, the player, the clock |
| `src/vehicle.c` | Vehicle spawner and model loading |
| `src/ped.c` | Ped models, become a nearby ped, return to original |
| `src/wanted.c` | Wanted level None and six stars |
| `src/weapon.c` | Give weapon |
| `src/money.c` | Cash, home stash and the cash HUD redraw |
| `src/stamina.c` | Unlimited stamina |
| `src/mods.h`, `src/engine.h` | The engine's public interface, and what its files share with each other |
| `src/ps5rpc.c` | ps5debug client from Live Mods, ported to BSD sockets |
| `src/json.c` | JSON parser from Live Mods |
| `defs/gta6_ppsa38500_0100.json` | The game build, the hook addresses and every card except the three with long lists below |
| `defs/vehicle_spawner.json` | Spawner card: offsets from Basic Menu, the 254 models |
| `defs/ped_spawner.json` | Ped model card: 610 model names from the native DB, created through the game's internal creation queue |
| `defs/weapons.json` | Weapons card: 99 named weapons, 43 with a verified grant |
| `web/` | The page (embedded in the executable) |
| `src/ped.h`, `src/wanted.h`, `src/weapon.h` | Addresses and result codes of the stubs, shared by the program and the stub sources |
| `src/stubs/` | The stubs as machine code, one generated header each |
| `tools/stub/` | Sources of the code stubs (batch, cash, cash bindings, ped switch, ped create, wanted clear, wanted six, weapon give) and `build.sh`, which compiles them into `src/stubs/` |
| `test/` | Simulated console (`mock_ps5.js`), end-to-end tests by feature and of the page script (`*.test.js`, sharing `rig.js`), native stub tests (`*_test.c`) |

## What was tested

`make test` runs 63 checks, all against a **simulated** console (`test/mock_ps5.js`: a ps5debug server in front of a model of the game's memory, the pad-read hook and the game functions the menu calls). They show the menu does what it is meant to do; they cannot show that the real game reacts the same way.

- Both stubs' exact bytes are executed natively on x86-64 (same calling convention as the PS5): all arguments arrive, the stack is aligned, results are stored and chained, the lock is taken and released.
- Placement: the vehicle ends up 6 m in front of the player with the lock held during the move; a missing pool, a missing handle or a paused game leave it alone and say so.
- Spawn: request, wait, spawn, release, in that order.
- Timeout, unknown model, paused game, pause in the middle of a load, menu program killed mid-spawn: nothing is spawned by mistake and no model request is left behind.
- Duplicate requests are refused; the page keeps answering during a slow load.
- Wrong game build, cheat-table mismatch, no player, stub area already in use: refused with nothing written.
- Live Mods cards of each type still work through the ported engine.
- Wanted level: 6 stars raises the ceiling only when the thresholds and the player check out, and fails cleanly on a missing player, a changed player, a paused game or an occupied code area. None checks that stars, points and recognition records are all empty before it reports success.
- Weapons: the 43 verified weapons resolve to the right grant; the others, bundles and changed targets are refused before any write; the inventory is checked as ready and registered to the player.
- Ped models: the created ped, not the nearest one, is the switch target; a failed create, an incompatible ped, a recycled original and a creation timeout all leave you as you were; the model request is always released.
- All 254 vehicle and 610 ped model hashes recompute from their names.
- The page script itself, in a stand-in for the browser: the menu draws, rows open submenus, a press reaches the game and its result is shown. How the page looks is not tested.
- Speed: a press is answered with the finished state in the same request; a long job reports the moment it changes; a repeated action writes only the call itself, and after a failed call or a reconnect the hooks and stubs are checked again.

Not tested by me: anything on a real PS5. Reported from one console (firmware 10.60): the payload, the page, connecting, the hook and call stub, the script-thread hook, model loading, the vehicle spawn, 6 stars, wanted None, ped spawn and weapon grants work. Still unreported: the cash/stash breakpoint on the console and most other options.

## Console test procedure

Save your game first. Keep a way to send payloads ready. Do each step only if the one before passed.

1. **Payload starts.** Game in story mode, ps5debug-NG loaded, send the ELF. Expect a notification with the address. Open the page. *Fail: no notification, or the page does not load.*
2. **Connect is read-only.** The header should say "Connected · game running · FW 10.xx" with no version warning. *Fail: "unsupported game version" (wrong build: stop here) or "ps5debug is running but the game is not".*
3. **A known-good card.** Press Health → Full health. This is plain Live Mods behaviour and proves the hook and mailbox work on your firmware. *Fail: game freezes or crashes. Stop; the spawner uses the same path.*
4. **First spawn.** On foot, in an open area, pick **Sanchez** and press Spawn. Expect "Spawned … next to you" within a few seconds and a bike near you.
5. **Repeat and release.** Spawn two more different vehicles. Each should load and appear; the earlier ones stay.
6. **Timeout path.** Open the pause menu, press Spawn. Expect "The game did not run the call". Unpause, spawn again: it should work.
7. **Double tap.** Tap Spawn twice quickly. Expect one vehicle.

If step 4 crashes the game, the cause is most likely the call stub's location or the scratch memory on real hardware. Please open an issue with the log from the page.

## Credits

This project is built on other people's work:

- **0x6162**: [GTA VI Live Mods](https://github.com/0xOthmanGTA/GTA6-Live-Mods) (X [@0x6162](https://x.com/0x6162) · GitHub [0xOthmanGTA](https://github.com/0xOthmanGTA)). The mod engine, the ps5debug client, the JSON parser and the card definitions other than the spawner, ped and weapons files, the wanted None and six-star options and the two ped switch cards come from Live Mods v1.1.
- **XeMo**: [basic-menu-src](https://github.com/insertwhatever/basic-menu-src) and its later version at [OnlyMoisties/basic-menu-src](https://github.com/OnlyMoisties/basic-menu-src). The spawner's model-loading sequence, its function and data offsets and the vehicle model list come from Basic Menu; the way a spawned vehicle is found and moved (vehicle pool, script lock, set-matrix, physics sync) comes from Basic Menu v1.1. Vehicle display names, ped model names and native information come from XeMo's [GTA VI native DB](https://github.com/OnlyMoisties/gta6-native-db).
- **ZiZc3**: [VI-Patch](https://github.com/ZiZc3/VI-Patch), whose approach of running code inside script native handlers Live Mods' script-thread hook follows.
- **The wanted level fixes (6 stars, None), the weapon grants and the ped spawn** are original work, based on the author's own analysis of the game's eboot. They use no code from the projects above. The 610 ped model names come from the native DB.
- The **ps4debug / ps5debug / ps5debug-NG** authors, for the debugger payload and its protocol documentation. ps5debug-NG is a separate payload and is not included here.
- **John Törnblom** and contributors: ps5-payload-sdk, used to build the payload.

## License

Same terms as the projects it builds on: give credit, keep it open source in a public repository, and do not sell it. See [LICENSE](LICENSE).

This is an unofficial fan project, not affiliated with or endorsed by Rockstar Games, Take-Two Interactive or Sony Interactive Entertainment. It contains no game code or assets. For use with a copy of the game you own, in offline story mode only.
