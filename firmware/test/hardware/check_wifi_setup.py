"""Regression: change AP password and close/reopen AP repeatedly without a firmware panic.

Disconnects setup clients; leaves setup Wi-Fi enabled. Password is requested privately.
"""
import argparse
import getpass
import time
import serial
from check_power import command


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    password = getpass.getpass("Setup/gateway password to save: ")
    if not 8 <= len(password.encode()) <= 63:
        parser.error("Password must be 8-63 bytes")
    ser = serial.Serial(port=None, baudrate=115200, timeout=0.2)
    ser.dtr = ser.rts = False
    ser.port = args.port
    ser.open()
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if "Type 'help'" in ser.readline().decode(errors="replace"):
                break
        command(ser, "wifi setup")
        result = command(ser, "wifi password " + password)
        assert "Gateway password saved" in result
        for _ in range(5):
            assert "Setup closed" in command(ser, "wifi close")
            time.sleep(0.3)  # allow AP_STOP event to run
            assert "setup: off" in command(ser, "wifi")
            assert "Setup Wi-Fi enabled" in command(ser, "wifi setup")
            assert "setup: Linklite-" in command(ser, "wifi")
        print("PASS: password update and five AP stop/start cycles without reset")
    finally:
        ser.close()


if __name__ == "__main__":
    main()
