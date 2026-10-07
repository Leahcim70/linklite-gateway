"""Reset the board and print its USB serial log for a while (non-interactive monitor).

    ../linklite-mac/.venv/bin/python tools/serial_log.py [PORT] [SECONDS]
"""
import glob
import subprocess
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else next(p for p in sorted(glob.glob("/dev/cu.usbmodem*")) if "4f1aac" not in p)
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 20

# Hard reset through the bootloader so we see the log from the start.
subprocess.run([sys.executable, "-m", "esptool", "--port", port, "--after", "hard-reset", "chip-id"],
               capture_output=True)
deadline = time.time() + seconds
ser = None
while ser is None and time.time() < deadline:  # native USB re-enumerates after reset
    try:
        ser = serial.Serial(port, 115200, timeout=0.5)
    except (serial.SerialException, OSError):
        time.sleep(0.2)
if ser is None:
    sys.exit(f"could not open {port}")
while time.time() < deadline:
    try:
        line = ser.readline()
    except (serial.SerialException, OSError):
        time.sleep(0.2)
        continue
    if line:
        print(time.strftime("%H:%M:%S"), line.decode(errors="replace").rstrip(), flush=True)
