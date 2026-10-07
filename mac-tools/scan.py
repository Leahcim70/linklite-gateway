"""Scan for nearby BLE devices and flag ones that look like Tuya lights."""
import asyncio

from bleak import BleakScanner

# Tuya BLE single-point: 0xFD50 (newer) / 0xA201 (older) service data
# Bluetooth SIG Mesh: 0x1827 (provisioning) / 0x1828 (proxy)
TUYA_HINTS = {
    "0000fd50-0000-1000-8000-00805f9b34fb": "Tuya BLE",
    "0000a201-0000-1000-8000-00805f9b34fb": "Tuya BLE (legacy)",
    "00001910-0000-1000-8000-00805f9b34fb": "Tuya BLE GATT",
    "00001827-0000-1000-8000-00805f9b34fb": "SIG Mesh (unprovisioned)",
    "00001828-0000-1000-8000-00805f9b34fb": "SIG Mesh (proxy)",
}
TUYA_COMPANY_ID = 0x07D0


async def main():
    found = await BleakScanner.discover(timeout=10.0, return_adv=True)
    for address, (device, adv) in sorted(found.items(), key=lambda x: -x[1][1].rssi):
        uuids = set(adv.service_uuids) | set(adv.service_data)
        tags = [TUYA_HINTS[u] for u in uuids if u in TUYA_HINTS]
        if TUYA_COMPANY_ID in adv.manufacturer_data:
            tags.append("Tuya manufacturer data")
        mark = "  <-- " + ", ".join(tags) if tags else ""
        print(f"{address}  rssi={adv.rssi:4}  name={adv.local_name!r}{mark}")
        if tags:
            print(f"    service_uuids={adv.service_uuids}")
            print(f"    service_data={ {k: v.hex() for k, v in adv.service_data.items()} }")
            print(f"    manufacturer_data={ {hex(k): v.hex() for k, v in adv.manufacturer_data.items()} }")


asyncio.run(main())
