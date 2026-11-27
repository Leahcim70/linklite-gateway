# Linklite Gateway: common tasks. Run `make` or `make help` for the list.

PY      := .venv/bin/python
ESP     := firmware
ENV     ?= esp32s3_supermini#   firmware environment: esp32s3_supermini, esp32s3_supermini_battery, esp32c3, esp32c6, esp32s3, esp32
# First ESP32 serial port: built-in USB (usbmodem) or a USB-serial chip (CP2102/CH340).
PORT    ?= $(shell ls /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial* /dev/cu.SLAB_USBtoUART /dev/ttyACM* /dev/ttyUSB* 2>/dev/null | head -1)
# Boards with built-in USB need a watchdog reset to leave the bootloader; others a normal one.
RESET   := $(if $(findstring usbmodem,$(PORT))$(findstring ttyACM,$(PORT)),watchdog-reset,hard-reset)
BACKUPS := backups
CONSOLE := cd $(ESP) && ../$(PY) tools/console.py --port $(PORT)
NEED_BOARD = @test -n "$(PORT)" || (echo "No ESP32 found on USB (plug it in, or pass PORT=/dev/...)" && exit 1)

.PHONY: help setup mac-web mac-cli \
        esp-test esp-build esp-flash esp-reset esp-log esp-console \
        esp-list esp-scan esp-pair esp-status esp-stats esp-backup esp-restore esp-clean

help:
	@echo "Linklite Gateway -- make targets"
	@echo ""
	@echo "Setup"
	@echo "  setup                     Python virtualenv with the tools' dependencies (.venv)"
	@echo ""
	@echo "ESP32 firmware ($(ENV) on $(or $(PORT),<no board found>))"
	@echo "  esp-test                  Host tests: firmware mesh code vs mac-tools/mesh.py"
	@echo "  esp-build                 Compile the firmware"
	@echo "  esp-flash                 Compile + flash   (battery build: ENV=esp32s3_supermini_battery)"
	@echo "  esp-reset                 Restart the board into the firmware (e.g. out of 'waiting for download')"
	@echo "  esp-log [SECONDS=30]      Restart and show the board's log"
	@echo "  esp-console CMD=\"list\"    Send console commands (several: CMD='\"scan\" \"pair\"')"
	@echo "  esp-list | esp-scan | esp-status"
	@echo "  esp-stats                 Bluetooth receive counters of the running board (no reboot)"
	@echo "  esp-pair                  Scan and pair the first light in pairing mode"
	@echo "  esp-backup                Save the board's network + lights to $(BACKUPS)/ (contains keys: keep private)"
	@echo "  esp-restore FILE=...      Load a backup onto the board"
	@echo ""
	@echo "Mac tools (optional; the ESP32 remote is standalone)"
	@echo "  mac-web                   Web app on http://localhost:8765"
	@echo "  mac-cli ARGS=\"list\"       mac-tools/light.py"
	@echo ""
	@echo "Variables: ENV=$(ENV)  PORT=$(PORT)"

setup:
	python3 -m venv .venv && .venv/bin/pip install -q -r requirements.txt
	@command -v pio >/dev/null || echo "Install PlatformIO: https://platformio.org/install (e.g. brew install platformio)"
	@echo "Host tests also need mbedTLS 3 (macOS: brew install mbedtls@3)"

# ---------------------------------------------------------------- ESP32 ----

esp-test:
	cd $(ESP) && ../$(PY) test/host/run_test.py

esp-build:
	cd $(ESP) && pio run -e $(ENV)

esp-flash:
	$(NEED_BOARD)
	cd $(ESP) && pio run -e $(ENV) -t upload --upload-port $(PORT)

esp-reset:
	$(NEED_BOARD)
	$(PY) -m esptool --port $(PORT) --after $(RESET) chip-id >/dev/null && echo "Restarted into the firmware"

SECONDS ?= 30
esp-log:
	$(NEED_BOARD)
	cd $(ESP) && ../$(PY) tools/serial_log.py $(PORT) $(SECONDS)

CMD ?= "help"
esp-console:
	$(NEED_BOARD)
	$(CONSOLE) $(CMD)

esp-list:
	$(NEED_BOARD)
	$(CONSOLE) "list"

esp-scan:
	$(NEED_BOARD)
	$(CONSOLE) "scan" --quiet 8

esp-pair:
	$(NEED_BOARD)
	$(CONSOLE) "scan" "pair" "list" --quiet 8 --wait 120

esp-status:
	$(NEED_BOARD)
	$(CONSOLE) "status all" --quiet 5

esp-stats:
	$(NEED_BOARD)
	cd $(ESP) && ../$(PY) tools/console.py --port $(PORT) --no-reset "stats" --quiet 2

esp-backup:
	$(NEED_BOARD)
	@mkdir -p $(BACKUPS)
	$(CONSOLE) "export" --json-out ../$(BACKUPS)/esp-mesh-$$(date +%Y%m%d-%H%M%S).json
	@echo "Keep backups private: they contain the network keys."

esp-restore:
	$(NEED_BOARD)
	@test -n "$(FILE)" || (echo "Usage: make esp-restore FILE=backups/esp-mesh-....json" && exit 1)
	$(CONSOLE) "import $$(cat $(abspath $(FILE)))" --quiet 6

esp-clean:
	cd $(ESP) && pio run -t clean

# ------------------------------------------------------------------ Mac ----

mac-web:
	cd mac-tools && ../$(PY) server.py

ARGS ?= list
mac-cli:
	cd mac-tools && ../$(PY) light.py $(ARGS)
