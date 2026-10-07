# Development notes

## Layout

| Path | What |
|---|---|
| `firmware/` | the ESP32 firmware (PlatformIO, Arduino framework); see its README |
| `firmware/hwtest/` | a tiny sketch that checks the OLED and the four buttons (`pio run -e hwtest -t upload`) |
| `firmware/test/host/` | host tests: the firmware's mesh code against the Python reference, byte for byte (`make esp-test`) |
| `mac-tools/` | Python reference implementation and tools (CLI, web app, capture decoder) |
| `docs/` | protocol notes and these development notes |

## Build environments (`firmware/platformio.ini`)

| Environment | Board | Notes |
|---|---|---|
| `esp32s3_supermini` | ESP32-S3 Super Mini | always connected, never sleeps |
| `esp32s3_supermini_battery` | same | deep sleep after 5 s idle, no verification, no probes |
| `esp32c3` | ESP32-C3 with native USB | no screen configured (builds as a console-only remote) |
| `esp32c6` | ESP32-C6 | uses the pioarduino platform (the stock Arduino core 2.x has no C6); **untested on hardware** |
| `esp32s3`, `esp32` | DevKit boards | console-only; check pins before adding a screen |
| `hwtest` | S3 Super Mini | screen + button check |

Build flags (defaults in the code; set them in `build_flags`):

| Flag | Default | Meaning |
|---|---|---|
| `OLED_SDA`, `OLED_SCL`, `BTN1_PIN`...`BTN4_PIN` | S3 Super Mini wiring | enable the screen UI and set its pins |
| `OLED_SH1106` / `BUTTONS_ACTIVE_HIGH` | off | other controller / button polarity |
| `SCREEN_TIMEOUT_S` | 30 (5 in the supported envs) | screen off after this many idle seconds; 0 = always on |
| `SLEEP_AFTER_S` | 0 | deep sleep after this many idle seconds (0 = never); the battery env sets 5 |
| `VERIFY_SYNC` | 1 | check ~1.5 s after a change that the light followed; the battery env sets 0 |
| `CPU_MHZ`, `CPU_BOOST_MHZ`, `CPU_BOOST_MS`, `CPU_PAIR_MHZ` | 80, 160, 1500, 240 | idle speed, boost on a press, speed while pairing |
| `BLE_TX_DBM` | 0 | Bluetooth transmit power; raise it if a light shows `offline` |
| `BLE_CONN_MIN`, `BLE_CONN_MAX` | 24, 32 | connection interval in 1.25 ms units after setup |
| `OLED_CONTRAST` | 100 | 0-255 |
| `LED_PIN` | 48 on the S3 Super Mini | the board's RGB LED is switched off at boot and before sleep (a plain power LED cannot be switched off by software) |

## Console commands (USB, 115200 baud)

`help` lists them. The main ones: `list`, `scan`, `pair [N]`, `remove N` (forget on the remote only),
`reset N [force]` (send a reset to the light first), `on|off N|all`, `bright N|all 1-100`,
`temp N|all 2700-6500`, `status N|all`, `export` / `import {json}` (backup / restore), `newnetwork yes`.
Diagnostics: `fire on|off N` (like a button press, with timing), `reconnect` (stage timings of a connect),
`stats` (receive counters), `scanall`, `buttons` (raw levels + I2C probe).
Helper targets: `make esp-console CMD='"list" "status all"'`, `make esp-stats`, `make esp-backup`.

## Architecture

- **Mesh stack** (`mesh_core`, `mesh_prov`, `mesh_crypto`): network/transport layer, provisioning, AES-CCM / AES-CMAC,
  written for this project and verified byte for byte against `mac-tools/mesh.py` (host tests: key derivation,
  500 outgoing and 500 incoming messages including segmented ones, provisioning, ECDH).
- **`MeshController`**: pairing, configuration, control, state reads. All access goes through a mutex (`Guard`).
- **`Ui`**: screen + buttons. A **background worker task** is the only user of Bluetooth in normal operation;
  the UI thread records what the user wants (power, brightness, temperature) and the worker sends the latest
  value, so nothing on screen waits for a light.
- **Sync** is remote to light only: the remote's values are the master and are kept in flash. After a change the
  worker reads the light back ~1.5 s later and re-sends up to 3 times; it never copies the light's values onto
  the screen (except one initial read of a light it has never seen).
- **Battery build:** deep sleep after `SLEEP_AFTER_S`. On wake it connects straight to the remembered light
  address and writes the command to a remembered attribute handle (no discovery, no subscription).

## Measured (S3 Super Mini + KW-300B Pro)

| | Result |
|---|---|
| Connect, first version | about 9.5 s (5 s scan + 3.3 s subscribe + discovery) |
| Connect now, direct to the remembered address | about 0.7-1.2 s; about 0.2-0.5 s with the fast path |
| Fast path: command written to the remembered handle | 2 ms after the link is up; the light obeyed |
| Deep-sleep wake | link up about 0.8 s after boot; asleep again about 4.9 s later |
| Confirmed command over a full connection | 50-130 ms |

## Lessons learned

- **NimBLE:** `getServices(true)` / `getCharacteristics(true)` refresh and free every object found before them.
  Discover once, or ask for a single service by UUID. Walking all services cost 3.3 s per connection.
- **Scanning:** call `setDuplicateFilter(0)`, otherwise the controller drops the scan response that carries the
  service data. Scan in short slices and stop at the first match instead of waiting out the whole period.
- **Connection speed:** the light starts every link at 50 ms; pass the wanted interval in `setConnectionParams()` before
  `connect()`, not in an update afterwards.
- **Remembered address:** store it as text. Rebuilding it from the raw bytes came out byte-reversed.
- **Pairing windows are short:** scan and pair immediately. Pairing from a restarted board right after a flash
  can fail because the light still holds the old connection for a few seconds.
- **OLED over I2C:** the display keeps its power and can be left holding SDA low if the chip resets in the middle of
  a transfer. Clock SCL up to 16 times and send a STOP before `Wire.begin()`; check that the screen answers before
  each redraw and restart the bus if it does not.
- **Native USB boards (S3/C3):** closing the serial port on macOS drops DTR/RTS and can leave the board in the
  bootloader ("waiting for download"); the tools restart it with esptool's `watchdog-reset`. A board in deep sleep is
  off USB: flash it in download mode (hold BOOT, tap RESET).
- **Message counters** must never go backwards or the light ignores the controller. The counter is reserved in
  blocks of 256 in NVS.
- **Connectionless commands do not work** with this light (see `PROTOCOL.md`).
- **Battery:** the board's LEDs dominate the sleep current. An S3 Super Mini's red power LED and RGB LED draw about
  1 mA each, far more than the chip in deep sleep.

## Ideas

- Group / broadcast address so "All lights" is one message.
- Hub + remote split: a powered ESP32 keeps the Bluetooth connection; a battery remote sends it commands over
  ESP-NOW (encrypted, with a counter).
- ESP32-C6 deep-sleep port and a custom low-power PCB (module, low-quiescent regulator, no LEDs).
- Scenes, schedules, countdown (DP 7), colour modes.
