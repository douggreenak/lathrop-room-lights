#!/bin/sh
# Flash the prebuilt firmware onto an ESP32. Usage: ./flash.sh [port]
# With no argument it finds the port itself. Sets up esptool on first run.
# The schedule is read off the controller first and sent back afterwards, because this firmware's
# partition table (room for Bluetooth) moves the area where the schedule is stored.
cd "$(dirname "$0")" || exit 1
PORT="$1"
[ -z "$PORT" ] && PORT=$(ls /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial* 2>/dev/null | head -1)
if [ -z "$PORT" ]; then
  echo "No ESP32 found. Plug it in with a DATA cable (and install the CP210x driver if it uses that chip), then run again."; exit 2
fi
if [ ! -x .venv/bin/esptool ]; then python3 -m venv .venv && .venv/bin/pip install -q esptool || exit 1; fi

BACKUP="schedule-backup-$(date +%Y%m%d-%H%M%S).json"
echo "Reading the schedule from $PORT ..."
if .venv/bin/python config_backup.py save "$PORT" "$BACKUP"; then HAVE_BACKUP=1; else HAVE_BACKUP=0; rm -f "$BACKUP"; fi

echo "Flashing $PORT ..."
if .venv/bin/esptool --chip esp32 --port "$PORT" --baud 460800 write-flash \
  --flash-mode dio --flash-freq 40m --flash-size 4MB \
  0x1000 bootloader.bin 0x8000 partitions.bin 0xe000 boot_app0.bin 0x10000 firmware.bin; then
  if [ "$HAVE_BACKUP" = 1 ]; then
    echo "Putting the schedule back ..."
    sleep 2
    .venv/bin/python config_backup.py restore "$PORT" "$BACKUP" || echo "The backup is in $(pwd)/$BACKUP"
  fi
  echo "DONE. The controller is running the new firmware."
else
  echo "Flash failed. Try again, or hold the BOOT button while the script says 'Connecting...'. If it still fails, add --baud 115200 above."
  [ "$HAVE_BACKUP" = 1 ] && echo "The schedule backup is in $(pwd)/$BACKUP"
  exit 1
fi
