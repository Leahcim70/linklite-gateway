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
  the time; the remote answers with 0 (it has no clock). If the device disconnects while changing to its proxy
  service, setup reconnects once. The device key is saved immediately after successful provisioning; `configure N`
  retries incomplete setup. `list` marks incomplete entries.
- **Control:** Tuya DPs on the vendor model: DP1 power, DP3 brightness 1-100, DP4 temperature = kelvin / 100
  followed by DP101 = 3. See [`../docs/PROTOCOL.md`](../docs/PROTOCOL.md).
- **Connection:** one connection to the nearest light; the others are reached through the mesh.
  Scanning recognizes both Network ID and authenticated Node Identity advertisements for saved lights.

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
| `src/gateway.*`, `src/gateway_server.h`, `src/gateway_page.h` | Wi-Fi gateway: HTTP API, login, embedded web page |
| `src/tdisplay_ui.*`, `src/button.h`, `src/display_idle.h` | TTGO T-Display screen, two buttons, screen timeout |
| `src/presence.*`, `src/rpa.h` | phone presence, resolving a phone's changing Bluetooth address |
| `src/color.h` | RGB to Light HSL conversion |
| `homeassistant/linklite.yaml` | Home Assistant package |
| `hwtest/hwtest.cpp` | screen + button check |
| `test/host/` | host tests against `../mac-tools/mesh.py` (`make esp-test` from the root) |
| `tools/console.py`, `tools/serial_log.py` | USB console / log helpers |

## USB console on boards with built-in USB (S3/C3)

The chip's USB treats the serial DTR/RTS lines as reset/boot controls, and macOS drops them when a port closes,
which can leave the board in the bootloader (nothing printed, "waiting for download"). The tools restart the board with
esptool's watchdog reset and open the port with "hang up on close" disabled; `make esp-reset` recovers a stuck board.
A remote running on its own (no computer attached) is not affected.

For an ESP32-CAM with a USB-serial adapter, both serial helpers set DTR and RTS to `False` **before opening**
the port. Use `--no-reset` with `tools/console.py` to skip the explicit esptool reset.

## MegaLight USB RGB strip / ESP32-CAM

Use the `esp32` environment. The MegaLight exposes Generic OnOff (`0x1000`), Light HSL (`0x1307`), and
Tuya vendor (`0x07D0:0x0004`) models. If a confirmed `on`/`off` command or a state read receives no Linklite DP1 response,
the firmware tries standard Generic OnOff and remembers that choice after a valid response.
For such a light, `status` reads its standard OnOff state. `rgb N R G B` accepts channels 0–255,
converts RGB to the standard Light HSL model and waits for confirmation. `color N` independently reads
the current color. Setting a nonblack color also turns the strip on; black turns it off through the
lightness binding. The strip quantizes its color on readback (observed differences up to 2/255).
The older `bright`/`temp` vendor commands are not verified for this strip.

Commands from this directory (Python needs `pyserial`, or use `uv run --no-project --with pyserial python`):

```sh
python tools/console.py --port /dev/cu.usbserial-1120 --no-reset --quiet 10 "on 1" "status 1" "off 1"
python tools/console.py --port /dev/cu.usbserial-1120 --no-reset --quiet 10 "configure 1"
python test/hardware/check_power.py --port /dev/cu.usbserial-1120 --light 1
python tools/console.py --port /dev/cu.usbserial-1120 --no-reset --quiet 10 "rgb 1 0 0 255" "color 1"
python test/hardware/check_color.py --port /dev/cu.usbserial-1120 --light 1
```

The hardware test leaves the strip ON after checking ON/OFF/ON with acknowledgements and separate state reads.
Keep a private `export` backup after pairing; it contains the keys needed to recover the network.

The original AppKey timeout was reproduced with this strip: an empty proxy reject list was acknowledged,
but unicast configuration replies never arrived. An explicit allowlist fixes this: controller address,
All Nodes (`0xFFFF`), publication group (`0xD000`) and subscription group (`0xC001`). The strip also switches
from vendor proxy service `0x7FDD` to standard service `0x1828` during configuration, requiring a reconnect.
Large GATT writes were not the cause of the provisioning failure. After a fast reconnect, MTU exchange is
completed before proxy setup; the scanner also handles the strip's Node Identity advertisements.

## ESP32 Wi-Fi gateway

The `esp32` and `ttgo_tdisplay` environments include a local web interface and JSON HTTP API.
Other environments keep their existing USB/button behavior. Gateway mode stays awake; pairing keys are unchanged.
`partitions_gateway.csv` merges the two app slots for BLE + Wi-Fi while preserving NVS and LittleFS
at their existing offsets. Update over USB; this layout has no OTA slot. Do not erase flash or upload
a filesystem image when updating an already paired gateway.

First boot starts a WPA2-protected `Linklite-xxxxxx` setup network. In the USB console:

```text
wifi          # connection status / IP
wifi access   # generated gateway password, user admin, setup SSID
wifi setup    # reopen setup Wi-Fi if credentials need changing
wifi close    # close setup Wi-Fi
wifi password VALUE  # change setup + gateway login password (8-63 bytes), USB only
```

Connect a phone/computer to that network using the displayed gateway password, then open
`http://192.168.4.1`. Log in as `admin` with the same password. Enter the 2.4 GHz WLAN's SSID and
WPA password on the setup page. The password is stored in NVS, never echoed to USB or returned
through the API. Setup closes 60 seconds after a successful connection. Rejoin your normal WLAN
and open `http://linklite.local` (or the IP shown by `wifi`). Wi-Fi reconnects automatically.
If setup fails, check the credentials and 2.4 GHz coverage; `wifi setup` remains available over USB.
The gateway password persists across restarts and is separate from your home Wi-Fi password.
The installed Arduino core 3.3.12 can dispatch `AP_STOP` after destroying the AP event group.
The gateway therefore changes the AP password in place and closes setup via the IDF mode switch,
keeping the event resources alive. `test/hardware/check_wifi_setup.py --port PORT` exercises password
updates and five AP stop/start cycles; it disconnects setup clients and leaves setup enabled.

Alternatively, enter home WLAN credentials privately via USB:

```sh
uv run --no-project --with pyserial python tools/wifi_setup.py --port /dev/cu.usbserial-1120
```

The responsive web interface offers power, a color picker, a 1–100% brightness slider and state readback. HTTP routes require authentication
(Digest challenge; curl supports `--digest -u admin` and asks for the password). Mutations require
`X-Linklite: 1`; no cross-origin access is enabled. Responses never contain mesh keys or WLAN credentials.
Use on a trusted local network: HTTP payloads are not TLS encrypted; do not port-forward the gateway.

The band selector starts with `Alle Bänder` (selected on opening): power, color and brightness go to every band
one after another; a band that does not confirm is named and does not stop the others. Its state shows how many
bands are on; color and brightness are read from the first band that reports a color.
The browser loads the selected band's actual power and color on opening the page, on selection changes,
after commands, and every 15 seconds while idle. Unknown/offline color is hidden instead of replaced by
a default. Polling pauses while editing or using a dialog, so it cannot overwrite an unsent color.
Brightness is the largest returned RGB channel, expressed as a percentage. The picker edits the
normalized color; the slider scales all channels proportionally through the existing `/api/rgb` route.
Changing color preserves brightness. Click `Änderungen übernehmen` to send both; readback then updates
the controls and preview. MegaLight clamps a zero RGB command to RGB 1,1,1 and fails exact confirmation,
so the slider starts at 1%; use the separate power control to switch off. If another model reports black,
RGB contains no hue: the UI explains that raising brightness uses white
unless a color is selected. Power remains a separate control. The Wi-Fi status includes the connected SSID. Idle polling keeps the selector and controls in place;
it does not clear the last reading or temporarily disable the controls. Edits made during an in-flight
read are preserved, and commands wait for that read to finish.

`Band koppeln` opens a scan/selection dialog. Put the new band in pairing mode, scan, then select its
Bluetooth address. A partial provisioning retains its keys and offers `Einrichtung fortsetzen`.
`Band entkoppeln` asks for confirmation, sends a real Mesh Node Reset and removes the saved record only
after acknowledgement. An unreachable band stays registered; the web interface has no force-forget action.

Digest challenges are shared for one hour instead of being replaced by every client's 401 response.
Expired challenges include `stale=true`, allowing the browser to retry without asking for the password
again. This fixes the reproduced conflict between a browser and another browser/Home Assistant.
Changing the password invalidates the challenge; authentication still uses the installed WebServer verifier.

| Method / path | Body / result |
| --- | --- |
| `GET /api/info` | WLAN connection, IP, setup mode |
| `GET /api/lights` | Stored light numbers and configuration status |
| `GET /api/state?light=1` | Actual `on` and `rgb` (null if color read fails) |
| `POST /api/power` | `{"light":1,"on":true}` |
| `POST /api/rgb` | `{"light":1,"r":255,"g":0,"b":0}` |
| `POST /api/wifi` | `{"ssid":"…","password":"…"}`; setup network only |
| `POST /api/scan` | `{}`; start a scan for unprovisioned bands |
| `POST /api/pair` | `{"address":"aa:bb:cc:dd:ee:ff"}`; address from the latest scan |
| `POST /api/configure` | `{"light":1}`; finish a saved incomplete setup |
| `POST /api/remove` | `{"light":1,"confirm":true}`; acknowledged reset and removal |
| `GET /api/job` | Most recent management job and its result |

Management POSTs return HTTP 202 with `{"id":N,"state":"running"}`. Poll `/api/job` until the same ID
has `state:"done"`; inspect `ok` and, on failure, `error`. Scan results are in `devices`, each with
`address` and `rssi`. Pair/configure results also include `light`. Only one management job runs at a time;
overlapping jobs or Bluetooth commands return 409. `/api/info` and `/api/job` remain available while
the worker owns Bluetooth. Browser refresh can rejoin an ongoing job. New jobs replace the previous result.

Control returns `{"confirmed":true}` only after a Bluetooth response. Invalid input returns 400,
unknown lights 404, missing confirmation 502. Commands run sequentially; allow about 15 seconds
when a Bluetooth reconnect/scan is needed. Read state after an uncertain timeout before retrying.

```sh
curl --digest -u admin -H 'Content-Type: application/json' -H 'X-Linklite: 1' \
  -d '{"light":1,"r":0,"g":0,"b":255}' http://linklite.local/api/rgb
python test/hardware/check_gateway.py http://linklite.local
c++ -std=c++17 test/host/color_test.cpp -o /tmp/linklite-color-test
/tmp/linklite-color-test
```

The HTTP test checks authentication, invalid input, power/RGB and independent readback, then restores
the initial state. The USB color test restores the initial color (run it while the strip is on).
Protocol reference: [Bluetooth Mesh Model, Light HSL](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/MMDL_v1.1/out/en/index-en.html).

Gateway implementation and tests:

- `src/gateway.cpp`: routes, Wi-Fi lifecycle and one background worker for management operations.
- `src/gateway_server.h`: the isolated Digest challenge fix; existing API clients still use Digest/Basic.
- `src/gateway_page.h`: readable HTML/CSS/JavaScript, embedded in flash without a frontend build chain.
- `test/hardware/check_auth.py URL`: competing clients, stale nonce retry, wrong password rejection.
- `test/hardware/check_jobs.py URL [--configure N]`: validation, asynchronous scan, responsive HTTP,
  optional configuration recovery. Does not reset or pair a band.
- `test/host/gateway_ui_test.py [--browser PATH]`: Chromium tests of the actual page with controlled API
  responses, including missing/offline state, edits, pairing recovery and removal confirmation.
- `test/hardware/check_browser.py URL [--browser PATH]`: read-only browser test on the ESP32,
  comparing the displayed state with the API and checking that another client cannot trigger a new login.
- `test/hardware/check_brightness.py URL [--browser PATH]`: drives the real browser slider through
  25/70/1/40%, checks independent readback and color/brightness independence, then restores the band.

Use `uv run --no-project --with requests python` for the two additional hardware tests and
`uv run --no-project --with playwright python` for the browser test. A Playwright Chromium installation
or an explicit Chromium executable path is required. Real provisioning/reset needs an additional test
band; the browser fixture alone does not verify its Bluetooth behavior.
The live browser test requires both `--with playwright` and `--with requests`.

## Home Assistant

`homeassistant/linklite.yaml` is a ready-to-copy package using the modern Template Light configuration
documented for Home Assistant 2026.11. It exposes `light.megalight_alle_bander` (all bands together; use this one in dashboards and automations)
and `light.megalight_band`, `light.megalight_band_2`, `light.megalight_band_3`, each with power, RGB and brightness
(brightness scales RGB channels; it does not use the unverified Tuya brightness DP).
The actual state is polled every 30 seconds and refreshed immediately after each successful command.
Commands are queued, and HTTP errors are reported instead of assuming success.

1. Replace the example address `192.168.1.50` in the four URLs of the package with the TTGO's address, and reserve that address in the router.
2. Copy the package to `/config/packages/megalight.yaml` on Home Assistant. Replace the existing
   MegaLight package; do not load both versions.
3. In `/config/secrets.yaml`, add `linklite_password: "YOUR_GATEWAY_PASSWORD"` using the current
   gateway login password (not the home WLAN password).
4. Merge this into the existing `homeassistant:` section of `/config/configuration.yaml`:

   ```yaml
   homeassistant:
     packages: !include_dir_named packages
   ```

   If packages are already enabled, use the existing folder. Do not add a second `homeassistant:` key.
5. Check the Home Assistant configuration and reload REST, Template entities and Scripts (or restart).
   Restart Home Assistant once for the new light group. Add `light.megalight_alle_bander` to your dashboard
   and point existing automations at it; hide the single-band lights if they are not needed.
   Existing Band 1 entity IDs remain unchanged. All bands share the command queue and retain their own color and brightness.
   Existing calls to `script.megalight_band_befehl` still target Band 1; pass `light: 2` for Band 2.
   Brightness zero turns the selected band off.
   The group shows on while any band is on.
   Alexa: the package also enables Emulated Hue on port 80 and exposes only the group as "Lichtband"
   (on/off and brightness, no color). After the restart say "Alexa, discover devices".

The ESP32 must be reachable from the Home Assistant host at port 80. No MQTT broker is required.
Installed as `packages/megalight.yaml` on HA 2026.11.1 on 2026-11-12. HA configuration check and
live power, RGB, brightness, zero/off and independent-band tests passed; original light values restored.
The previous package is backed up as `megalight.yaml.before-ttgo-20261112` beside the deployed file.
For older Home Assistant versions, check support for modern `template: - light:` and REST command
Digest authentication before copying it unchanged.

References: [Template Light](https://www.home-assistant.io/integrations/template/#light),
[REST sensor](https://www.home-assistant.io/integrations/sensor.rest/),
[REST commands](https://www.home-assistant.io/integrations/rest_command/),
[packages](https://www.home-assistant.io/docs/configuration/packages/).

## Phone presence (gateway builds)

When the paired phone comes near after being away, all lights switch on. Nothing switches off.
Phones change their Bluetooth address every few minutes; pairing once gives the gateway the phone's
identity key (IRK), which recognizes every new address (`src/rpa.h`, `src/presence.cpp`).

```text
presence pair          # 2 minutes: phone Bluetooth settings -> "Linklite" -> pair
presence               # present/away, last signal in dBm
presence rssi -75      # "near" threshold (default -80); raise it if the lights go on too early
presence forget
```

iPhone: if "Linklite" is not listed in Settings, connect with nRF Connect/LightBlue and accept the pairing
request. iPhones advertise on their own; most Android phones only advertise while an app does
(e.g. the Home Assistant app's BLE transmitter). Away = not seen near for 10 minutes (`-DPRESENCE_AWAY_S`).
The first 2 minutes after boot only note presence, so a power cut at night does not switch everything on.
The gateway scans 3 s out of every 8 s; during a scan HTTP commands wait (up to 5 s) instead of returning 409.
`presence pair` briefly drops the light connection (the GATT server can only start without connections).
Host test: `c++ -std=c++17 test/host/rpa_test.cpp -o /tmp/rpa_test && /tmp/rpa_test` (macOS).

## TTGO T-Display gateway

`pio run -e ttgo_tdisplay -t upload --upload-port PORT` builds the classic ESP32 T-Display
(ST7789, 135x240). This is not the T-Display S3 or an OLED board. The environment uses 115200 baud
because this particular CP2104 connection corrupts transfers at 460800.

- IO35 rotates through "Alle Baender", Band 1, Band 2, ...; "Alle Baender" comes first and is selected after start.
- IO0 toggles the selected band after reading its current power state; holding it does not repeat.
  On "Alle Baender": if any band is on, all switch off, otherwise all switch on. The display shows "2 von 3 an".
- The screen shows confirmed power, reachability, WLAN/SSID and IP; unknown state is shown as `--`.
- A worker refreshes the selected band every 10 seconds and executes button commands. Display drawing
  and debouncing stay on the main loop, so a missing Bluetooth response does not freeze the buttons.
- After 60 seconds idle, the screen is cleared and the panel and backlight switch off. The first press
  of either button only wakes the display; release and press again to toggle or select a band.
  WLAN, Bluetooth and Home Assistant remain active. Brightness/RGB and pairing remain in the web UI.
- Hostname: `linklite-display.local`. Setup: the displayed `Linklite-…` network and `http://192.168.4.1`.
- SPI pins: SCLK18, MOSI19, CS5, DC16, RESET23, backlight4; button35 uses the board's external pull-up.
  Pin mapping follows [LilyGO's T-Display documentation](https://github.com/Xinyuan-LilyGO/TTGO-T-Display).

When replacing another controller, keep the band paired and import its mesh keys with an unused
controller source address. Do not clone a live controller's address/sequence counter. Power off the old
gateway before using the replacement; the strip may only accept one proxy connection. Its DHCP address
can change: update Home Assistant's gateway URL or the router reservation after joining Wi-Fi.

`src/tdisplay_ui.*` contains the TFT/two-button UI; `src/ui.*` retains the original OLED UI.
`test/host/button_test.cpp` covers contact bounce, holding, repressing and timer rollover.
`test/host/display_idle_test.cpp` checks the 60-second timeout and wake-only presses for both buttons.
