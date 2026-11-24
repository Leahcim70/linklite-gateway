"""Exercise a paired light over USB: ON/OFF/ON, each with confirmation and a state read.

Leaves the light ON. Requires pyserial; does not provision or reset any light.
    python test/hardware/check_power.py --port /dev/cu.usbserial-1120 --light 1
"""
import argparse
import re
import time

import serial


def command(ser, text):
    echo = text
    for prefix in ("wifi password ", "wifi set "):
        if text.startswith(prefix):
            echo = prefix + "[redacted]"
    ser.write((text + "\n").encode())
    lines = []
    started = False
    deadline = time.monotonic() + 35
    while time.monotonic() < deadline:
        line = ser.readline().decode(errors="replace").strip()
        if line == "> " + echo:
            started = True
        if not started:
            continue
        lines.append(line)
        if line and not line.startswith("[DEBUG-"):
            print(line, flush=True)
        if re.fullmatch(r"\(\d+ ms\)", line):
            return "\n".join(lines)
    raise AssertionError(f"Command did not finish: {echo}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--light", type=int, default=1)
    args = parser.parse_args()
    ser = serial.Serial(port=None, baudrate=115200, timeout=0.2)
    ser.dtr = False
    ser.rts = False
    ser.port = args.port
    ser.open()
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            line = ser.readline().decode(errors="replace")
            if "Type 'help'" in line or "[alive]" in line:
                break
        listing = command(ser, "list")
        assert f"Light {args.light}  (address " in listing, "Light is not stored"
        for action in ("on", "off", "on"):
            result = command(ser, f"{action} {args.light}")
            assert f"Light {args.light}: {action.upper()} (confirmed)" in result, "Set was not confirmed"
            result = command(ser, f"status {args.light}")
            assert re.search(rf"^Light {args.light}: {action.upper()}(?:,|$)", result, re.MULTILINE), "State read disagrees"
        print("PASS: ON/OFF/ON confirmed and independently read back")
    finally:
        ser.close()


if __name__ == "__main__":
    main()
