"""Reset the board and print its USB serial log for a while (non-interactive monitor).

    ../.venv/bin/python tools/serial_log.py [PORT] [SECONDS]
"""
import glob
import subprocess
import sys
import termios
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else next(p for p in sorted(sum((glob.glob(g) for g in ("/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/cu.wchusbserial*", "/dev/cu.SLAB_USBtoUART", "/dev/ttyACM*", "/dev/ttyUSB*")), [])))
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 20

# Restart into the firmware so we see the log from the start (a USB-line "hard" reset
# leaves boards with built-in USB in the bootloader; the watchdog reset doesn't).
subprocess.run([sys.executable, "-m", "esptool", "--port", port, "--after", "watchdog-reset" if "usbmodem" in port else "hard-reset", "chip-id"],
               capture_output=True)
deadline = time.time() + seconds
ser = None
while ser is None and time.time() < deadline:  # native USB re-enumerates after reset
    try:
        ser = serial.Serial(port=None, baudrate=115200, timeout=0.5)
        ser.dtr = False
        ser.rts = False
        ser.port = port
        ser.open()
        attrs = termios.tcgetattr(ser.fd)
        attrs[2] &= ~termios.HUPCL  # closing the port must not reset the board into the bootloader
        termios.tcsetattr(ser.fd, termios.TCSANOW, attrs)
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
