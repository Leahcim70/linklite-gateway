# Firmware

ESP32 firmware for the Linklite Remote. Overview, wiring and quick start are in the [top-level README](../README.md);
build settings and notes in [`../docs/DEVELOPMENT.md`](../docs/DEVELOPMENT.md).

```sh
pio run -e esp32s3_supermini -t upload                 # or: make esp-flash   (from the repository root)
pio run -e esp32s3_supermini_battery -t upload         # deep-sleep build
```

## How it works

- **Storage** (`store.*`): `/mesh.json` on LittleFS holds the network keys, the next free address and the lights
  (number, address, device key). The message sequence number is in NVS, reserved in blocks of 256 so it never
  repeats, even after a power cut. The first boot creates a new network with random keys.
- **Naming:** a new light gets the lowest free number, 1-100. Addresses (0x0100 up) are never reused.
- **Pairing** (`mesh_controller.cpp`): Bluetooth Mesh provisioning (P-256 ECDH, no OOB), then, on the same connection,
  Tuya's setup (app key, bind all models, publication, network transmit, subscription). The light also asks for
  the time; the remote answers with 0 (it has no clock).
- **Control:** Tuya DPs on the vendor model: DP1 power, DP3 brightness 1-100, DP4 temperature = kelvin / 100
  followed by DP101 = 3. See [`../docs/PROTOCOL.md`](../docs/PROTOCOL.md).
- **Connection:** one connection to the nearest light; the others are reached through the mesh.

## Files

| File | |
|---|---|
| `src/main.cpp` | setup, USB console, BOOT button |
| `src/ui.*` | screen, buttons, background worker, sync, sleep |
| `src/mesh_controller.*` | pairing, configuring, removing, control, state |
| `src/mesh_link.*` | Bluetooth: scan, connect, proxy PDUs with SAR, fast path |
| `src/mesh_core.*` | network/transport layer: encrypt, decrypt, segments |
| `src/mesh_prov.*` | provisioning crypto (ECDH, confirmation, device key) |
| `src/mesh_crypto.*` | AES, AES-CCM, AES-CMAC (own implementation; the ESP32 mbedTLS build lacks CMAC), k1-k4 |
| `src/store.*` | flash storage |
| `hwtest/hwtest.cpp` | screen + button check |
| `test/host/` | host tests against `../mac-tools/mesh.py` (`make esp-test` from the root) |
| `tools/console.py`, `tools/serial_log.py` | USB console / log helpers |

## USB console on boards with built-in USB (S3/C3)

The chip's USB treats the serial DTR/RTS lines as reset/boot controls, and macOS drops them when a port closes,
which can leave the board in the bootloader (nothing printed, "waiting for download"). The tools restart the board with
esptool's watchdog reset and open the port with "hang up on close" disabled; `make esp-reset` recovers a stuck board.
A remote running on its own (no computer attached) is not affected.
