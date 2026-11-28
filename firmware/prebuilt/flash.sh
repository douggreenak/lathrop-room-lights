#!/bin/sh
# Flash the prebuilt firmware onto an ESP32. Usage: ./flash.sh [port]
# With no argument it finds the port itself. Sets up esptool on first run.
cd "$(dirname "$0")" || exit 1
PORT="$1"
[ -z "$PORT" ] && PORT=$(ls /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial* 2>/dev/null | head -1)
if [ -z "$PORT" ]; then
  echo "No ESP32 found. Plug it in with a DATA cable (and install the CP210x driver if it uses that chip), then run again."; exit 2
fi
if [ ! -x .venv/bin/esptool ]; then python3 -m venv .venv && .venv/bin/pip install -q esptool || exit 1; fi
echo "Flashing $PORT ..."
.venv/bin/esptool --chip esp32 --port "$PORT" --baud 460800 write-flash \
  --flash-mode dio --flash-freq 40m --flash-size 4MB \
  0x1000 bootloader.bin 0x8000 partitions.bin 0xe000 boot_app0.bin 0x10000 firmware.bin \
  && echo "DONE. Unplug and replug the ESP32, then open web/index.html in Chrome." \
  || echo "Flash failed. Try again, or hold the BOOT button while the script says 'Connecting...'. If it still fails, add --baud 115200 above."
