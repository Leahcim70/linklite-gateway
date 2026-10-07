# Linklite lights: project notes

Status as of 2026-10-07. Goal: control the Linklite Bluetooth lights without the
phone app: first from the Mac, then from a **standalone ESP32 remote** with 4
buttons and an OLED screen.

Run `make` in this folder for the list of common tasks.

## Folders

| Folder / file | What it is |
|---|---|
| `Makefile` | Common tasks: ESP32 build/flash/pair/backup, host tests, Mac tools |
| `esp32-controller/` | **Current work**: standalone ESP32 remote firmware (see its README) |
| `esp32-controller-v1-boot-button/` | Earlier firmware: BOOT toggles the Mac network's lights (tested, worked) |
| `linklite-mac/` | Mac tools in Python (CLI, web app, mesh code). Reference now |
| `Linklite_jadx/`, `Linklite_1.0.0_APKPure*` | Original APK, apktool decode, jadx Java decompile. Reference only |
| `backups/` | Created by `make esp-backup`. Contains network keys: keep private |

## What we learned about the lights

- **Bluetooth SIG Mesh**, Telink chip, Tuya product `hea3pfmm`. Only one light so far.
- Linklite is a **Tuya OEM app**: the APK had almost no custom code; its value was
  the protocol.
- **Pairing**: standard mesh provisioning, no OOB. Tuya's full setup must follow on
  the **same connection** (app key, bind all 17 models, publication, network
  transmit, subscription) or the light un-pairs itself after ~30 s. The light asks
  for the time (Tuya vendor message) and is answered.
- **Control only through Tuya DP commands** on the vendor model (opcode C9D007 set,
  CCD007 get, reports CDD007). Standard mesh "set" commands are ignored.
- Confirmed from the real app's Bluetooth traffic (rooted Galaxy S5, HCI snoop log
  decrypted with `linklite-mac/decode_snoop.py`):

  | Feature | Command |
  |---|---|
  | Power | DP1 = true/false |
  | Brightness | DP3 = 1–100 (%) |
  | Temperature | DP4 = kelvin ÷ 100 (27 = 2700K warm … 65 = 6500K cool), then DP101 = 3 |
  | Live preview while dragging | DP116 (string), optional |

- A light accepts **one Bluetooth connection** at a time (phone app, Mac or ESP32).
  Lights relay mesh messages for each other, so one connection reaches all of them.

## Done

1. **APK recovery**: decompiled; Tuya OEM app identified.
2. **Mac tools** (`linklite-mac/`): CLI (`light.py`), web app (`server.py`,
   http://localhost:8765) with several lights, pairing, rename, remove; state in
   `mesh_state.json`. Shared the phone app's network using keys from the rooted phone.
3. **Protocol confirmed** from the phone app's decrypted Bluetooth traffic.
4. **ESP32 v1** (`esp32-controller-v1-boot-button/`): BOOT toggles all lights, keys
   compiled in from the Mac. **Tested on the S3 Super Mini: worked.**
5. **ESP32 standalone remote** (`esp32-controller/`), chosen as the way forward:
   - all data on the ESP (own network keys, lights, reset keys, message counter);
     fresh start (new network, lights paired on the ESP);
   - pairing, removing (reset), power, brightness, temperature, reading real
     state, backup/restore — over a USB console for now; BOOT toggles all lights;
   - naming: lowest free number, Light 1–100; addresses never reused;
   - mesh code verified byte for byte against `mesh.py` (host tests: keys,
     500 outgoing + 500 incoming messages incl. segmented, provisioning, ECDH);
   - compiles for S3 Super Mini, C3, S3, classic ESP32;
   - on the S3 Super Mini: boots, creates its network, console works.
6. **Makefile** for all common tasks.

## Standalone remote: current state (2026-10-07)

Works on the S3 Super Mini + 0.96" SSD1306 OLED + 4 buttons (UP, DOWN, `#`, `*`):
paired on hardware, controlled from the screen, tested.

- **Wiring**: SDA=GPIO8, SCL=GPIO9, K1..K4=GPIO4..7 (to GND when pressed), 3V3, GND.
  `esp32-controller/hwtest/` + `pio run -e hwtest -t upload` checks screen and buttons alone.
- **Buttons**: UP/DOWN = previous/next light (or more/less when adjusting); `#` = power
  (long: all lights); `*` = mode Light > Brightness > Temp > Setup (long: back to Light).
  First entry in the list is **All lights** (default): changes go to every light.
- **Screen** turns off after `SCREEN_TIMEOUT_S` (platformio.ini, now 5 s); Bluetooth stays
  connected, `#` still reacts at once. No deep sleep (it would drop the connection and make wake slow).
- **Threading**: a background task owns all Bluetooth traffic; the UI never waits for it.
  Commands are fired immediately, unconfirmed.
- **Sync is remote -> light only**: the remote's values are the master (kept in flash). After a
  change it verifies ~1.5 s later and re-sends up to 3 times; it never copies the light's values
  back (except one initial read of a light it has never seen). Shows `sync`, `no BT`, `offline`,
  and `All n/m online` (reachability probes every 20 s).
- **Remove** (Setup) only forgets the light on the remote; the light must be reset by hand
  (power on/off ~3 times) to be paired again. Console: `remove N` (forget), `reset N` (send reset first).
- **Self-recovery**: 3 silent reads in a row -> reconnect from scratch (max once a minute).
  `make esp-stats` shows receive counters without rebooting the board.

### Lessons (pairing on hardware)

- NimBLE: `getServices(true)` / `getCharacteristics(true)` **refresh and free** the objects found
  before; discover once after connecting, then use `getServices(false)`.
- Set `setDuplicateFilter(0)` when scanning: otherwise the controller drops the scan response
  that carries the pairing service data.
- A pairing window on the light is short; scan and pair immediately.
- **Commands as Bluetooth advertisements do NOT work with this light** (tested 2026-10-07): the ESP
  broadcast the encrypted network PDU as AD type 0x2A (verified transmitting: the Mac saw a test
  advertisement from it), 0.5-3 s at 20-25 ms intervals, with no connection, to the light's address,
  to its group 0xC001 and to 0xFFFF: the light never acted (state read back unchanged). The light
  also sends no mesh advertisements of its own (0 beacon/message AD types in 8 s of scanning).
  It seems to use only the connected GATT proxy. Console: `advmode on|off [ms]`, `advpower HEX on|off`,
  `advscan`, `advtest` (diagnostics; advmode is off by default and never used by the UI).
  => a battery version must connect each time (direct connect to the remembered address, then
  deep sleep after a few idle seconds).
- **Connect time** (measured, S3 Super Mini + this light): was ~9.5 s per connection; now ~0.7-1.2 s
  with a direct connect to the remembered address (~1.5 s from boot, ~1.5 s via a scan). What mattered:
  the scan always waited its full 5 s (now stops at the first sighting, 0.3 s); `getServices(true)`
  plus a walk over every service (3.3 s subscribing) replaced by asking for just the service 0x7FDD
  (falls back to full discovery); the light starts links at 50 ms and honours a fast interval only
  if asked for in the connection request itself (`setConnectionParams` before `connect`); the saved
  address must be stored as text (the byte array came out reversed). `reconnect` console command
  prints the stage timings.
- **Fast path for deep sleep** (measured 2026-10-07): after one full connect the remote remembers the
  light's data-in attribute handle. Next time it connects without MTU exchange, discovery or
  subscription (~0.2-0.5 s) and writes the command straight to that handle (2 ms): the light obeyed
  (verified by reading its state afterwards). Replies (state reads, verification) need the full setup,
  done lazily by `ensureReady()` (~1.7 s). The battery build therefore sets `-DVERIFY_SYNC=0` and does
  no connect-time probes. `fire on|off N` console command = a button press, with timing.
- **Deep sleep wake, measured** (battery build, 5 s): fast connect done ~0.83 s after boot, back asleep
  ~4.9 s later. A restart from the flasher/console is NOT representative: the light still holds the old
  link, so the remote spends ~8 s failing to reconnect before it may sleep. The OLED can be left holding
  SDA low after a reset in the middle of a transfer (665 `i2c_master_transmit failed` errors per wake,
  screen unusable): clock SCL 9+ times and send a STOP before `Wire.begin`. With a 5 s sleep the board is
  asleep (off USB) almost always: to flash, hold BOOT + tap RESET (download mode), or use the normal
  build (`esp32s3_supermini`, no sleep) for development.
- One unexplained outage (light ignored all commands until both devices were power-cycled).

## Not done yet / limitations

- Commands to several lights go out one by one (no group/broadcast address yet).
- Sending by advertisement does not work with this light (see lessons); battery needs connect-per-use + deep sleep.
- Not implemented: DP7 countdown, DP113-115, DP116 live preview, scenes, schedules, groups.
- USB console quirk on boards with built-in USB (see ESP README); `make esp-reset` recovers.
- The S3 Super Mini sometimes drops off USB after flashing/console use: replug (hold BOOT if needed).
- LilyGO ESP32-S2 can't be used (no Bluetooth).
- **ESP32-C6**: builds (`pio run -e esp32c6`, uses the pioarduino platform because the stock Arduino core
  2.x has no C6); not yet run on hardware. Single core, built-in USB like the C3.

## Planned

1. **Battery** (optional): not CR2032 (can't supply Bluetooth peaks); 2x AAA/AA lithium, LiFePO4 14500
   or CR123A. Needs deep sleep + a fast direct reconnect on wake (the advertisement bearer does not work).
2. Remove the debug `[boot]`/`[alive]` console lines.
3. Maybe: group/broadcast address for "All lights", countdown timer.

## Keep safe

- The remote's network lives only on the ESP: **run `make esp-backup` after
  pairing lights.** Without it, a lost/broken board means resetting and re-pairing
  every light.
- Backups, `linklite-mac/mesh_state.json` contain network keys: don't share or commit.
- Message counters must never go backwards (lights would ignore the controller);
  the firmware and `import` handle this.
