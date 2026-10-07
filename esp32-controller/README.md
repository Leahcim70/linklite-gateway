# Linklite standalone remote (ESP32)

A standalone remote for the Linklite (Tuya SIG Mesh) lights. Everything lives on
the ESP32: its own mesh network, the lights (Light 1–100) and their keys. No Mac,
phone or cloud is needed after setup.

Needs an ESP32 **with Bluetooth**: ESP32-S3 (tested: S3 Super Mini), ESP32-C3 or
classic ESP32. The ESP32-S2 has no Bluetooth.

## Status (2026-10-07)

| | |
|---|---|
| Mesh code (crypto, messages, provisioning math) | ✅ matches `linklite-mac/mesh.py` byte for byte (host tests) |
| Builds | ✅ esp32s3_supermini, esp32c3, esp32s3, esp32 |
| S3 Super Mini: pairing, control, reading state | ✅ tested on hardware |
| 4 buttons + OLED UI (All lights, adjust, setup) | ✅ tested; see `../PROJECT_NOTES.md` for behaviour |

The previous firmware (BOOT toggles the lights of the Mac's network, keys compiled
in) is kept in `../esp32-controller-v1-boot-button/`. It **was** tested and worked.

## Using it (from the `apk/` folder)

```sh
make esp-flash        # compile + flash (ENV=esp32c3 for a C3 board)
make esp-pair         # put a light in pairing mode first; it becomes Light N
make esp-list         # lights on the remote
make esp-status       # read power/brightness/temperature from every light
make esp-console CMD='"on 1" "bright 1 40" "temp 1 3000"'
make esp-backup       # save network + lights to backups/ (keep private!)
make esp-restore FILE=backups/esp-mesh-....json
make esp-test         # host tests against mesh.py
make esp-reset        # board stuck in "waiting for download"? this restarts it
```

**BOOT button:** toggles all lights on/off.

### Console commands (USB)

| Command | |
|---|---|
| `list` | lights stored on the remote |
| `scan` | lights in pairing mode nearby |
| `pair [N]` | pair the N-th scanned light (default 1); named with the lowest free number |
| `remove N [force]` | reset Light N (back to pairing mode) and forget it; `force` forgets an unreachable light |
| `on/off N\|all` | power |
| `bright N\|all 1-100` | brightness % |
| `temp N\|all 2700-6500` | white temperature in kelvin (2700 warm, 6500 cool) |
| `status N\|all` | read the light's real state |
| `export` / `import {json}` | backup / restore (one line of JSON) |
| `newnetwork yes` | forget everything, new keys |

## How it works

- **Storage** (`store.*`): `/mesh.json` on LittleFS holds the network keys, the
  next free address and the lights (number, address, device key). The message
  sequence number is in NVS, reserved in blocks of 256 so it never repeats, even
  after a power cut. First boot creates a new network with random keys.
- **Naming**: a new light gets the lowest free number 1–100. Addresses
  (0x0100 up) are never reused, in case a removed light wasn't really reset.
- **Pairing** (`mesh_controller.cpp`): Bluetooth Mesh provisioning (P-256 ECDH, no
  OOB), then — on the same connection — Tuya's setup: add app key, read the model
  list, bind all models, publication, network transmit, subscription. The light
  un-pairs itself after ~30 s without this. The light also asks for the time; the
  remote answers (with 0: it has no clock).
- **Control**: Tuya DPs on the vendor model — DP1 power, DP3 brightness 1–100,
  DP4 temperature = kelvin/100 followed by DP101 = 3. The light's report confirms
  each command; `status` reads DP1/3/4.
- **Connection**: one Bluetooth connection to the nearest light; lights relay to
  each other. A light accepts only one connection: the phone app or the Mac can't
  be connected at the same time.

## Files

| File | |
|---|---|
| `src/main.cpp` | BOOT button, USB console |
| `src/mesh_controller.*` | pairing, configuring, removing, control, state |
| `src/mesh_link.*` | Bluetooth: scan, connect, proxy PDUs with SAR |
| `src/mesh_core.*` | network/transport layer: encrypt, decrypt, segments |
| `src/mesh_prov.*` | provisioning crypto (ECDH, confirmation, device key) |
| `src/mesh_crypto.*` | AES, AES-CCM, AES-CMAC (own; ESP32 mbedTLS lacks CMAC), k1–k4 |
| `src/store.*` | flash storage |
| `test/host/` | host tests vs `linklite-mac/mesh.py` (needs `brew install mbedtls@3`) |
| `tools/console.py`, `tools/serial_log.py` | USB console / log from the Mac |

## Gotcha: USB console on S3/C3 boards with built-in USB

The chip's USB treats the serial DTR/RTS lines as reset/boot controls, and macOS
drops them when a port closes, which leaves the board in the bootloader ("waiting
for download", nothing printed). The tools therefore restart the board with
esptool's **watchdog reset** (a normal "hard reset" lands in the bootloader again)
and open the port with "hang up on close" disabled. `make esp-reset` recovers a
stuck board. A remote running on its own (no computer attached) is not affected.
