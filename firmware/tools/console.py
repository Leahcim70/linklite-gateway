"""Send commands to the remote's USB console and print what it answers.

    ../.venv/bin/python tools/console.py "list" "scan" [--wait SECONDS] [--port PORT]

The ESP32-S3/C3 built-in USB treats the serial DTR/RTS lines as reset/boot-mode
controls, and macOS drops both lines when a port is closed, which leaves the
board in the bootloader ("waiting for download"). So this script:
  1. restarts the board into the firmware (esptool, watchdog reset),
  2. opens the port and disables "hang up on close" so closing changes nothing,
  3. waits for the firmware to come up, then sends the commands.
"""
import argparse
import glob
import subprocess
import sys
import termios
import time

import serial


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("commands", nargs="+")
    parser.add_argument("--wait", type=float, default=60, help="max seconds per command")
    parser.add_argument("--quiet", type=float, default=2.5, help="seconds of silence that end a command")
    parser.add_argument("--port")
    parser.add_argument("--no-reset", action="store_true", help="don't restart the board first")
    parser.add_argument("--json-out", help="save the first JSON line of the output (e.g. 'export') to this file")
    args = parser.parse_args()
    port = args.port or next(p for p in sorted(sum((glob.glob(g) for g in ("/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/cu.wchusbserial*", "/dev/cu.SLAB_USBtoUART", "/dev/ttyACM*", "/dev/ttyUSB*")), [])))

    if not args.no_reset:
        # A USB-line ("hard") reset lands this board back in the bootloader; the watchdog
        # reset restarts it into the firmware.
        subprocess.run([sys.executable, "-m", "esptool", "--port", port, "--after", "watchdog-reset" if "usbmodem" in port else "hard-reset", "chip-id"],
                       capture_output=True)

    ser = None
    start = time.time()
    while ser is None and time.time() - start < 10:  # the port re-appears after the reset
        try:
            ser = serial.Serial(port=None, baudrate=115200, timeout=0.2)
            ser.dtr = False
            ser.rts = False
            ser.port = port
            ser.open()
        except (serial.SerialException, OSError):
            time.sleep(0.2)
    if ser is None:
        sys.exit(f"could not open {port}")
    attrs = termios.tcgetattr(ser.fd)
    attrs[2] &= ~termios.HUPCL  # keep DTR/RTS as they are when the port closes
    termios.tcsetattr(ser.fd, termios.TCSANOW, attrs)

    start = time.time()
    while time.time() - start < 10:  # wait for the firmware's banner or heartbeat
        try:
            line = ser.readline().decode(errors="replace")
        except (serial.SerialException, OSError):
            time.sleep(0.2)
            continue
        if line:
            print(time.strftime("%H:%M:%S"), line.rstrip(), flush=True)
        if "Type 'help'" in line or "[alive]" in line:
            break

    json_saved = False
    for cmd in args.commands:
        ser.write((cmd + "\n").encode())
        start = last = time.time()
        while time.time() - start < args.wait and time.time() - last < args.quiet:
            text = ser.readline().decode(errors="replace").rstrip()
            if not text or text.startswith("[alive]"):  # heartbeat doesn't count as an answer
                continue
            last = time.time()
            print(time.strftime("%H:%M:%S"), text, flush=True)
            if args.json_out and not json_saved and text.startswith("{"):
                with open(args.json_out, "w") as f:
                    f.write(text + "\n")
                json_saved = True
                print(f"Saved to {args.json_out}", flush=True)
    ser.close()
    if args.json_out and not json_saved:
        sys.exit("No JSON received")


if __name__ == "__main__":
    main()
