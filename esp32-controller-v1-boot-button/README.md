# Linklite ESP32 controller

Standalone controller for the Linklite (Tuya SIG Mesh) lights. MVP: the **BOOT
button toggles all lights on/off**. Planned: matrix key pad and OLED screen.

Needs an ESP32 **with Bluetooth**: ESP32-S3 (recommended), ESP32-C3 or classic
ESP32. The ESP32-S2 has no Bluetooth and cannot be used.

## How it works

- The lights form one Bluetooth mesh network. The ESP32 connects to the nearest
  light (the lights relay for each other) and sends each light the same Tuya DP
  command the Linklite app uses (DP1 = power).
- It uses the network keys and light list from the Mac project
  (`../linklite-mac/mesh_state.json`), compiled into the firmware.
- It has its own mesh address, **0x0003** (Mac 0x0002, phone app 0x6001).
  Lights track message counters per sender, so controllers must not share one.
- Its message counter is kept in flash and never repeats, even after a power cut.
- Only one controller can be connected to a light at a time. If the phone app or
  the Mac web server is connected, the ESP32 can't find the light.

## Setup

```sh
# 1. Generate the config from the Mac's light list (re-run after pairing/renaming lights)
../linklite-mac/.venv/bin/python tools/gen_config.py

# 2. Build, flash and watch the log (pick your board: esp32s3, esp32c3 or esp32)
pio run -e esp32s3 -t upload
pio device monitor
```

Press BOOT: the first press turns all lights **off**, the next one **on**, and so on.

## Files

| File | Purpose |
|---|---|
| `src/main.cpp` | Button handling, all-lights on/off |
| `src/mesh_proxy.*` | Bluetooth: find a light, connect, send mesh messages |
| `src/mesh_packet.*` | Encrypted mesh packet building (no Bluetooth code) |
| `tools/gen_config.py` | `mesh_state.json` → `include/mesh_config.h` |
| `include/mesh_config.h` | Generated; **contains the network keys, do not share or commit** |
| `test/host/run_test.py` | Checks packets byte-for-byte against `linklite-mac/mesh.py` |

## Tests

```sh
brew install mbedtls@3
../linklite-mac/.venv/bin/python test/host/run_test.py
```
