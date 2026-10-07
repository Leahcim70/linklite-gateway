# The story behind this project

## The problem

The light (a Tolifo Konway KW-300B Pro) came with **no remote and no switch for anything but power**. Brightness and
colour temperature can only be changed from a phone app, Linklite. And every time you want to adjust the light you have to:

1. take out the phone and unlock it,
2. open the app,
3. **wait for it to find and connect to the light** (several seconds, sometimes it fails and you start again),
4. finally drag a slider.

For something you touch many times a day, that is absurd. A light should respond the moment you press a button.
So the goal became: **a small physical remote, no phone, no cloud, no account**, that reacts immediately, and
that can run on a battery.

## Step 1: what does the app actually do?

The official app is a Tuya OEM build. Decompiling the Android package (apktool, jadx) showed that it contains almost no
custom code: it is a generic Tuya shell around a Bluetooth mesh library. So the APK told us *who* it was, but not *how
to talk to the light*. The protocol had to come from the light itself.

## Step 2: talking to the light from a computer

A Mac with Python (`bleak`) could see the light: an unprovisioned mesh node advertises service `0x1827`, a paired one `0x1828`.
Standard Bluetooth mesh could be implemented from the specification, and that part worked: provisioning (P-256 key
exchange), network keys, encrypted network and transport layers. But:

- Standard mesh "set" messages were **ignored** by the light; it only reads state.
- A freshly paired light **un-paired itself after about 30 seconds** unless a long Tuya-specific configuration sequence
  followed on the same connection.
- Control only works through **Tuya data points (DPs)** carried by a vendor model, and we did not know which
  numbers meant what. Guessing ranges by trial and eye (is this value 27 or 2700? does the light blink at 114?)
  cost many rounds and several wrong conclusions.

## Step 3: stop guessing, watch the real app

The turning point was to capture **ground truth from the phone itself**:

1. Use an **old Android phone with root** and install the official app on it.
2. Turn on Android's **Bluetooth HCI snoop log**, which records every packet between the phone and the light.
3. Read the **mesh keys from the app's private storage** (only possible with root).
4. Use the app normally (move the brightness slider, change the temperature), then pull the log with `adb`.
5. **Decode the log offline**: with the network and app keys, the encrypted mesh messages can be decrypted and the Tuya
   commands read in plain text ([`mac-tools/decode_snoop.py`](../mac-tools/decode_snoop.py)).

Within minutes we had the exact commands the app sends (power = DP 1, brightness = DP 3 in percent, temperature = DP 4 in
hundreds of kelvin followed by DP 101 = 3), and the Tuya setup sequence. The Mac could then join the phone's mesh and
control the lights, and the lesson stuck: **capture what the phone sends; do not guess**.
Details: [PROTOCOL.md](PROTOCOL.md).

## Step 4: from the Mac to a standalone remote

1. A first ESP32 firmware: the BOOT button toggles the lights, with the keys compiled in from the Mac.
2. Then the real thing: the ESP32 creates **its own mesh network**, pairs lights itself, and stores everything in
   flash. The mesh code was ported from the Python reference and checked **byte for byte** against it with host tests.
3. A 0.96" OLED with four buttons gave it a proper interface: previous/next light, power, brightness,
   temperature, an *All lights* entry, add/remove lights from the screen.
4. A background task owns Bluetooth so the screen never waits; commands are fired immediately, and the remote then checks
   in the background that the light followed (remote to light only: the remote is the master).

## Step 5: the battery plan

A remote that is always connected draws tens of milliamps: roughly a day on 2 AAA cells. The plan for a battery remote:

- **Deep sleep** between presses (microamps), wake on any button, **reconnect, send, sleep again** after 5 seconds.
- That only works if reconnecting is *fast*. At first a connection took about **9.5 seconds**, hopeless for a button.

### How the connection got fast

We measured every stage of a connect instead of guessing:

| Stage | Before | After | What fixed it |
|---|---|---|---|
| Find the light (scan) | 5.0 s, always the full wait | 0.3 s, or skipped | stop at the first sighting; remember the light's address and connect directly |
| Discover and subscribe | 0.6 s + 3.3 s | about 0.6 s | ask for the one service we need instead of walking all services (each refresh also freed objects we still used) |
| Slow setup round trips | each ~150 ms at the light's default 50 ms interval | 15 ms | request the fast interval *in the connection request itself* |
| **Total** | **about 9.5 s** | **about 0.7-1.2 s** | |

Then the **fast path**: after one full connection the remote remembers the attribute handle it writes commands to. On the
next wake it connects and writes the command to that handle directly, with no MTU exchange, no discovery and no
subscription. The command is on the air **2 ms after the link is up**, and the light obeys (verified by reading its state
back). A deep-sleep wake has the link up about **0.8 s after boot**, and the board is asleep again about 5 s later.

Things that did **not** work, so you do not have to try them: sending commands as connectionless Bluetooth advertisements
(the light ignores them; it needs a real connection), and keeping the connection across deep sleep (the radio is off).

Other lessons are written down in [DEVELOPMENT.md](DEVELOPMENT.md): the OLED's I2C bus getting stuck, the USB quirks of
native-USB ESP32 boards, NimBLE pitfalls.

### Power budget (estimates, not yet measured)

With an 18650 cell and the battery build, a use costs about 0.1-0.15 mAh. The board's two LEDs (the red power LED and an
RGB LED, about 1 mA each even when "off") dominate: as sold, roughly six weeks; with both LEDs removed, roughly
eleven months at 20 uses a day. A bare ESP32-C6 module on a custom board should do similar or better.

## What is not done yet

- **Real battery measurements** (USB power meter): the figures above are estimates.
- **Group control:** "All lights" sends one message per light. A group address would make it one message
  (not verified to be accepted by these lights).
- **Hub + remote split:** a powered ESP32 keeps the connection and a battery remote sends it encrypted ESP-NOW packets;
  that would make the remote react in well under a second and last much longer.
- **ESP32-C6** (builds, untested on hardware) and a **custom low-power PCB**.
- **Other light models:** only the KW-300B Pro was tested; other Tuya Bluetooth-mesh lights may differ.
- **Not implemented:** scenes, schedules, the countdown timer (DP 7), colour modes, DP 113-116.
- **Unexplained:** one outage where the light ignored all commands until both devices were power-cycled, and the odd
  unresponsive first press right after flashing. Both went away; the cause is unknown.
- **Tooling:** the helper scripts are macOS-first; Linux and Windows are untested. There is no automated CI.

Contributions, test reports with other lights, and ideas are welcome.
