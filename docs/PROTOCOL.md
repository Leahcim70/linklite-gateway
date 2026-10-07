# How the lights work

What was learned about Linklite / Tuya Bluetooth-mesh lights, found by observing the light and the
official app's Bluetooth traffic. Tested with one light, the **Tolifo Konway KW-300B Pro** (controlled by the Linklite app): Telink chip, Tuya product `hea3pfmm`, company id `0x07D0`.

## Network

- **Bluetooth SIG Mesh**, controlled through the **GATT proxy** (a phone or the remote connects to one light;
  lights relay for each other, so one connection reaches all of them).
- A light accepts **one Bluetooth connection at a time**.
- It does **not** act on mesh messages broadcast as plain advertisements (tested: to its address, its group
  and `0xFFFF`, 0.5-3 s at 20-25 ms), and it sends no mesh advertisements itself. A connection is required.
- A new connection starts at a 50 ms interval; a faster interval is honoured only if requested in the
  connection request itself.

## Pairing

1. Standard mesh **provisioning**, PB-GATT, no OOB: invite, capabilities, start, public keys (P-256), confirmation,
   random, data (network key, IV index, unicast address). The light then has an address and a device key.
2. **Tuya's configuration must follow on the same connection**, or the light un-pairs itself after about
   30 s: add the app key, read the composition, bind the app key to all 17 models, set the publication
   (OnOff to group `0xD000`, TTL 3), the network transmit, and a subscription (OnOff to group `0xC001`).
3. The light asks for the time with a vendor message (`0xCDD007`, command `0x02`); answer with `0xCAD007`.

## Control

Standard mesh Set messages are ignored. Control goes through **Tuya data points (DPs)** on the vendor model:

| Opcode | Meaning |
|---|---|
| `0xC9D007` | set DPs |
| `0xCCD007` | get DPs |
| `0xCDD007` | report (replies to a get/set, and changes made elsewhere) |

| DP | Type | Meaning |
|---|---|---|
| 1 | bool | power |
| 2 | enum | mode |
| 3 | value | brightness 1-100 (%) |
| 4 | value | colour temperature = kelvin / 100 (27 = 2700 K warm ... 65 = 6500 K cool); the app always follows it with DP 101 = 3 |
| 7 | value | countdown |
| 101 | enum | sent with DP 4 (value 3) |
| 113-115 | | unknown custom; changing DP 114 made the light blink |
| 116 | string | live preview while dragging a slider in the app |

Values are one byte; the light echoes the low byte. A report that omits a DP is normal.

## GATT

- Unprovisioned: provisioning service `0x1827` (data in `0x2ADB`, data out `0x2ADC`); the proxy characteristics
  (`0x2ADD` in, `0x2ADE` out) sit in a vendor service `0x7FDD`. Control uses `0x7FDD`.
- Subscribing to data-out and writing proxy PDUs (SAR segmentation, type `0x00` network) is all that is needed.
  Writing to a remembered data-in handle works right after connecting, without discovery or subscription;
  replies need the subscription (and a proxy filter message to receive anything).
- Message sequence numbers must always increase: the light drops anything not newer than the last it saw.

## Capturing the official app's traffic

On a rooted Android phone, enable the Bluetooth HCI snoop log, use the app, pull the log, and decode it with the
mesh keys from the app's storage using [`mac-tools/decode_snoop.py`](../mac-tools/decode_snoop.py). This is how the
DP table above was confirmed; guessing ranges by eye wasted a lot of time.
