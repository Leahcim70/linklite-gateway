"""Set RGB primaries and a mixed color, independently read back, restore original color."""
import argparse
import re
import time
import serial
from check_power import command


def read_color(ser, light):
    result = command(ser, f"color {light}")
    match = re.search(rf"Light {light}: RGB (\d+) (\d+) (\d+)", result)
    assert match, "No RGB state received"
    return tuple(map(int, match.groups()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--light", type=int, default=1)
    args = parser.parse_args()
    ser = serial.Serial(port=None, baudrate=115200, timeout=0.2)
    ser.dtr = ser.rts = False
    ser.port = args.port
    ser.open()
    original = None
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if "Type 'help'" in ser.readline().decode(errors="replace"):
                break
        original = read_color(ser, args.light)
        for rgb in ((255, 0, 0), (0, 255, 0), (0, 0, 255), (120, 30, 200), (20, 180, 80), (210, 100, 30)):
            result = command(ser, f"rgb {args.light} {' '.join(map(str, rgb))}")
            assert "RGB (confirmed)" in result, "Color set unconfirmed"
            actual = read_color(ser, args.light)
            # The strip quantizes its independently read HSL state (e.g. hue in whole degrees).
            assert all(abs(a - b) <= 3 for a, b in zip(rgb, actual)), (rgb, actual)
        print("PASS: six colors confirmed and independently read back (max 3/255 tolerance)")
    finally:
        if original is not None:
            command(ser, f"rgb {args.light} {' '.join(map(str, original))}")
        ser.close()


if __name__ == "__main__":
    main()
