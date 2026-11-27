# Linklite Gateway

An **ESP32 Wi-Fi gateway and standalone remote** for Linklite / Tuya **Bluetooth-mesh lights**: no phone, no cloud,
no account. It runs its own mesh network and pairs lights.

- **Gateway:** an always-on classic ESP32 with a local web page, an HTTP API and a Home Assistant package
  (usable from Alexa). Tested with three **MegaLight USB RGB strips** on a TTGO T-Display.
- **Remote:** controls power, brightness and colour temperature from four buttons and a small OLED
  (tested with the Tolifo Konway KW-300B Pro). A battery build sleeps between presses and reacts in about a second.

> Unofficial and not affiliated with Tuya or Linklite. See [Disclaimer](#disclaimer).

> **This is a fork** of [known0known/linklite-remote](https://github.com/known0known/linklite-remote), which did all the
> reverse engineering and the original remote. The fork, renamed to Linklite Gateway, adds a
> [Wi-Fi gateway with web page and HTTP API](firmware/README.md#esp32-wi-fi-gateway), a
> [TTGO T-Display build](firmware/README.md#ttgo-t-display-gateway), RGB strip support,
> [phone presence](firmware/README.md#phone-presence-gateway-builds) and a
> [Home Assistant package](firmware/README.md#home-assistant) (usable from Alexa).

## Why this exists

The light came with **no remote**: brightness and colour temperature can only be changed from a phone app, so every
adjustment meant unlocking the phone, opening the app and **waiting for it to connect**. This project replaces that
with a physical remote that reacts immediately. It was built by reverse engineering how the app talks to the light,
by recording and decoding the app's own Bluetooth traffic on a rooted phone, then optimising the connection from about
9.5 s to about 1 s so a battery remote can sleep between presses.
**Read the whole story: [docs/STORY.md](docs/STORY.md).**

## Features

- **Pairs and removes lights** on its own Bluetooth SIG mesh network, from the screen or a USB console.
- **Power, brightness (1-100 %) and colour temperature (2700-6500 K)** for one light or **All lights**.
- **Instant response:** commands are sent immediately; a background task owns all Bluetooth traffic,
  so the screen and buttons never wait for it.
- **One-way sync:** the remote's values are the master. After a change it checks that the light followed
  and re-sends if not. Shows `sync`, `offline`, `no BT` and `All n/m online`.
- **Battery build:** deep sleep after 5 s, any button wakes it, the light reacts about 1 s after the press.
- **Everything stays local:** keys, lights and state live in the ESP32's flash; backup/restore over USB.
- Mac tools (CLI, web app, Bluetooth-capture decoder) in [`mac-tools/`](mac-tools/) as a reference implementation.

Added in this fork (gateway builds `esp32` and `ttgo_tdisplay`, details in [firmware/README.md](firmware/README.md)):

- **RGB strips:** power, colour and brightness for the MegaLight USB RGB strip through the standard
  Generic OnOff and Light HSL models, each change confirmed by the strip.
- **Wi-Fi gateway:** a web page (power, colour picker, brightness, pairing and removal, one band or all bands)
  and a JSON HTTP API with Digest login. Wi-Fi is set up through the gateway's own setup network or over USB.
- **TTGO T-Display build:** the screen shows power, reachability, WLAN and IP; two buttons select a band
  (or all bands) and toggle it.
- **Home Assistant package:** one light per band plus a group for all bands, with power, RGB and brightness;
  Emulated Hue exposes the group to Alexa (on/off and brightness).
- **Phone presence:** switches all lights on when a paired phone comes near.
  **Not yet tested with a real phone**; only the address resolution has a host test.

## Hardware

Tested with:

| Part | Notes |
|---|---|
| **ESP32-S3 Super Mini** | any ESP32 with Bluetooth LE works (S3, C3, classic ESP32; C6 builds but is untested; **not** the ESP32-S2) |
| **0.96" 128x64 I2C OLED (SSD1306) with 4 buttons** | 8 pins: VCC, GND, SDA, SCL, K1-K4 |
| **Tolifo Konway KW-300B Pro** light (Linklite app, Tuya Bluetooth mesh) | tested by the original project (Telink chip, Tuya product `hea3pfmm`) |
| **MegaLight USB RGB strip** (Tuya Bluetooth mesh) | fork: three strips on one gateway; power, RGB and brightness |
| **TTGO T-Display** (classic ESP32, ST7789 135x240, 2 buttons) | fork: gateway with screen; not the T-Display S3 |
| **ESP32-CAM** with USB-serial adapter | fork: gateway without screen (`esp32` environment) |

Wiring (change the pins in [`firmware/platformio.ini`](firmware/platformio.ini) if you wire differently):

| OLED + buttons board | ESP32-S3 Super Mini |
|---|---|
| VCC / GND | 3V3 / GND |
| SDA / SCL | GPIO 8 / GPIO 9 |
| K1 (UP) / K2 (DOWN) | GPIO 4 / GPIO 5 |
| K3 (`#`) / K4 (`*`) | GPIO 6 / GPIO 7 |

Buttons connect the pin to GND when pressed (the firmware uses the internal pull-ups).
`pio run -e hwtest -t upload` in `firmware/` flashes a small sketch that checks the screen and buttons alone.

## Quick start

You need [PlatformIO](https://platformio.org/install) and Python 3.

```sh
make setup                 # Python virtualenv for the helper tools
make esp-flash             # compile + flash the always-connected build
```

1. Put a light into **pairing mode** (switch it on/off about three times until it blinks).
2. On the remote press `*` three times to reach **SETUP**, then `#` on *Add light*
   (or run `make esp-pair`). Pairing takes about 20 s; the light becomes **Light 1**.
3. **Run `make esp-backup`.** The network keys exist only on the board; without a backup a lost board
   means resetting and re-pairing every light.

A light accepts **one Bluetooth connection at a time**: close the phone app while using the remote.

## Using the remote

| Button | Press | Long press |
|---|---|---|
| **UP** (K1) | previous light / more | repeats |
| **DOWN** (K2) | next light / less | repeats |
| **#** (K3) | power on/off (All lights: toggles every light) | all lights |
| **\*** (K4) | mode: Light, Brightness, Temp, Setup | back to Light |

The list starts with **All lights**. In Setup, UP/DOWN choose *Add light* / *Remove light*, `#` starts
adding, and a long `#` removes (it only forgets the light on the remote; reset the light by hand to pair it again).

## Builds

| Environment | Use |
|---|---|
| `esp32s3_supermini` | always connected, never sleeps; for USB power and development |
| `esp32s3_supermini_battery` | deep sleep after 5 s; flash it with `make esp-flash ENV=esp32s3_supermini_battery` |
| `esp32c3`, `esp32c6`, `esp32s3` | other boards (check pins and button wiring first) |
| `esp32` | classic ESP32 as Wi-Fi gateway without screen (e.g. ESP32-CAM) |
| `ttgo_tdisplay` | TTGO T-Display as Wi-Fi gateway with screen and two buttons |

The gateway builds stay awake, use their own partition layout without an OTA slot and are updated over USB:
`pio run -e ttgo_tdisplay -t upload --upload-port PORT` in `firmware/`.

Useful build settings (`build_flags` in `platformio.ini`): `SCREEN_TIMEOUT_S`, `SLEEP_AFTER_S`, `VERIFY_SYNC`,
`CPU_MHZ`, `BLE_TX_DBM`, `OLED_CONTRAST`, `LED_PIN`. Details in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

The battery build is asleep (off USB) almost all the time: to flash it, hold **BOOT**, tap **RESET**, then flash.

## Documentation

- [docs/STORY.md](docs/STORY.md): why this exists, how it was reverse engineered, the battery plan, what is left to do.
- [docs/PROTOCOL.md](docs/PROTOCOL.md): how the lights speak (mesh provisioning, Tuya commands, GATT quirks).
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md): architecture, console commands, measurements, lessons learned, ideas.
- [firmware/README.md](firmware/README.md): firmware internals and USB console; RGB strip, Wi-Fi gateway and HTTP API,
  Home Assistant and Alexa, phone presence, TTGO T-Display.
- [mac-tools/README.md](mac-tools/README.md): the Python reference tools.

## Security

- Keys, lights and the message counter are stored **unencrypted** in the ESP32's flash. Anyone with the
  board and a USB cable can read them (the console command `export` prints them). Keep backups private.
- The link to the light uses Bluetooth mesh encryption (AES-CCM with network/app keys, replay protection
  by sequence number). There is no pairing PIN: a light in pairing mode accepts any nearby provisioner.
- Gateway builds: the web page and API need a login (Digest), but HTTP is **not encrypted**. Use the gateway
  only on a trusted local network and do not forward its port. The gateway password, the WLAN password and a
  paired phone's identity key are also stored unencrypted in flash.

## Limitations

- Tested with two models only, the **Tolifo Konway KW-300B Pro** and the **MegaLight USB RGB strip**; other Tuya Bluetooth-mesh lights may use different commands.
- The gateway (web page, HTTP API, Home Assistant) controls power and RGB only. Brightness and colour
  temperature of the KW-300B Pro stay on the OLED remote and the USB console, and the OLED remote has no colour control.
- Phone presence is untested with a real phone.
- "All lights" sends one message per light (no group address yet).
- Commands sent as connectionless Bluetooth advertisements are **not** accepted by these lights, so the
  battery build reconnects on every wake (about 0.3 s with the remembered address).
- Not implemented: scenes, schedules, countdown.

## Disclaimer

This is an independent, community project, **not affiliated with, endorsed by, or connected to Tuya or Linklite**.
All product names and trademarks belong to their owners. It was developed for interoperability, by observing the
Bluetooth traffic of the author's own lights; it contains **no code, keys or data from any vendor app**.
Use it at your own risk: it comes with no warranty (see the license), and a firmware bug could leave a light
unpaired or unresponsive.

## License

[MIT](LICENSE). The firmware downloads these libraries at build time (they are not included here and keep their own licenses):
[NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino), [ArduinoJson](https://arduinojson.org),
[U8g2](https://github.com/olikraus/u8g2), the
[Adafruit ST7735 and ST7789 Library](https://github.com/adafruit/Adafruit-ST7735-Library) (TTGO build only)
and the [Arduino-ESP32](https://github.com/espressif/arduino-esp32) core.
