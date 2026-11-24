"""Configure the gateway over USB without putting the Wi-Fi password in shell history."""
import argparse
import getpass
import json
import time
import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    ssid = input("2.4 GHz Wi-Fi SSID: ")
    password = getpass.getpass("Wi-Fi password: ")
    if not 1 <= len(ssid.encode()) <= 32 or not 8 <= len(password.encode()) <= 63:
        parser.error("SSID must be 1-32 bytes, password 8-63 bytes")
    ser = serial.Serial(port=None, baudrate=115200, timeout=0.2)
    ser.dtr = ser.rts = False
    ser.port = args.port
    ser.open()
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if "Type 'help'" in ser.readline().decode(errors="replace"):
                break
        ser.write(("wifi set " + json.dumps({"ssid": ssid, "password": password}) + "\n").encode())
        deadline = time.monotonic() + 35
        connected = False
        while time.monotonic() < deadline:
            line = ser.readline().decode(errors="replace").strip()
            if line.startswith(("Wi-Fi", "Gateway:", "[wifi]")):
                print(line, flush=True)
            if "configuration failed" in line:
                raise SystemExit(1)
            if line.startswith("Gateway:"):
                connected = True
                break
        if not connected:
            raise SystemExit("Not connected yet. Check credentials/2.4 GHz coverage; use 'wifi setup' to recover.")
    finally:
        ser.close()


if __name__ == "__main__":
    main()
