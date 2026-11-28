# Lathrop Room Lights, v2

Replaces the Raspberry Pi with an ESP32 that runs the bell schedule on its own. The existing Arduino Mega keeps driving the lights. A web page (Chrome, over USB) is used to set schedules and the clock.

```
 Computer (Chrome, only when changing things)
        | USB
     [ ESP32 + DS3231 clock ] --GPIO17 (TX) ---> Mega pin 0 (RX0) --> 7 pixel strips (unchanged)
                              --GND ------------> Mega GND
```

## Screenshots
The control page (Chrome, Web Serial), shown against a simulated controller. It follows your computer's light/dark setting and works on a phone-sized window.

| Light | Dark |
|---|---|
| ![Control, light](docs/screenshots/control-light.png) | ![Control, dark](docs/screenshots/control-dark.png) |
| ![Schedules, light](docs/screenshots/schedules-light.png) | ![Schedules, dark](docs/screenshots/schedules-dark.png) |
| ![Setup, light](docs/screenshots/setup-light.png) | ![Setup, dark](docs/screenshots/setup-dark.png) |

Narrow window: <br><img src="docs/screenshots/phone.png" width="260" alt="Phone-width layout">

The design is Material 3 Expressive (tonal palette, shape morphing, spring motion), with no external fonts or libraries, so it works offline on a restricted network.

## Parts
- ESP32 dev board (any with a USB port; update `board =` in `firmware/platformio.ini` to match)
- DS3231 RTC module (I2C: SDA GPIO21, SCL GPIO22 on a standard ESP32; 3.3 V)
- 3 jumper wires to the Mega (TX, GND; the third is spare)
- Optional later: wall buttons and status LEDs

## Wiring
| ESP32        | Goes to            |
|--------------|--------------------|
| GPIO17 (TX2) | Mega pin 0 (RX0)   |
| GND          | Mega GND           |
| GPIO21 / 22  | DS3231 SDA / SCL   |
| 3V3 / GND    | DS3231 VCC / GND   |

Notes:
- The Mega's pin 0 is shared with its USB port. Unplug the Mega's USB from any computer while the ESP32 is wired to it.
- Power the ESP32 from its own 5V USB wall adapter (leave its VIN/5V pin unconnected). Only GND and the serial wire go to the Mega.
- Plug both power supplies into the same power strip, so the ESP32 is never on while the Mega is off.
- To change a schedule, unplug the wall adapter, plug the ESP32 into the computer, then put the wall adapter back. The schedule and clock are kept on the device.
- 3.3 V from the ESP32 is read as HIGH by the Mega. No level shifter is needed in this direction.

## What the device does
- Reads the time from the DS3231 at boot. Keeps following the schedule with no computer and no network.
- Picks the day type from a weekly pattern (for example Mon/Fri = "MonFri"), or from a manual override.
- Sends the same one-letter commands the Pi did (`w e r t u ...`). Normal mode: purple for the first and last 10 minutes of class, yellow at 5 minutes left, red at 2 minutes left, rainbow when no class is in session.
- Daylight saving time is handled on the device (default Alaska rule, editable).

## Using the web page
1. Open `web/index.html` in Chrome or Edge (double-click the file, or open it from a USB stick).
2. Plug the ESP32 into the computer and press **Connect**. Pick the port.
3. The page sets the device clock from the computer's time every time it connects.
4. Edit schedules, then press **Send schedule to device**. Use **Save to file** to keep a backup.

If **Connect** does nothing, the school may have disabled Web Serial in Chrome. Test with <https://googlechromelabs.github.io/serial-terminal/>.

## Flashing the ESP32 (no build needed)
The compiled firmware is in `firmware/prebuilt/`. With the ESP32 plugged in (data cable; CP2102 boards need the Silicon Labs driver approved in System Settings):
```
cd firmware/prebuilt
./flash.sh
```
It finds the port, installs esptool on first run, and flashes. If it says "Connecting..." for a long time, hold the BOOT button on the board.
To rebuild from source instead: `pip install platformio && cd firmware && pio run -t upload` (the first build downloads about 1 GB).

## Tests (no hardware)
- Schedule logic: `c++ -std=c++17 -o /tmp/t firmware/test/test_core.cpp && /tmp/t`
- Web page against a simulated ESP32 in headless Chrome: `web/test/run.sh`

## Serial protocol (115200, newline-terminated)
`PING`, `STATUS`, `GET`, `SET <json>`, `TIME <unix-seconds>`, `MODE <letter>`, `DAY <name|auto>`.

## Recovered original Arduino program
`recovered/` holds the Mega's flash read-out and notes (`FINDINGS.md`):
- `mega_sketch_only.hex` is just the light program (23,372 bytes, no bootloader). Use this one to restore a Mega:
  `avrdude -p m2560 -c wiring -P <port> -b 115200 -D -U flash:w:mega_sketch_only.hex:i`
- `mega_flash.hex` is the complete raw read, bootloader included. Keep it as an archive; do not write it back through the bootloader.

## Still open
- Period times for each day type (the old Google Docs were not recoverable from the files).
- Animation modes in the Mega (rainbow, Lathrop, Christmas, snow, fire, rain) were not decoded; they keep working because the Mega is unchanged.
- Sound modes (k, l, m): unknown whether any hardware still uses them.
- Wall buttons: not yet built.

## Project layout
```
web/index.html        the control page (single file, no dependencies)
web/test/             simulated ESP32 + headless Chrome test (run.sh)
firmware/src/         ESP32 firmware (PlatformIO, Arduino framework)
firmware/test/        schedule-logic unit tests
firmware/prebuilt/    compiled firmware + flash.sh
recovered/            program read back from the original Arduino Mega
docs/screenshots/     images used above
```

## Status
Built and tested in simulation only. The firmware compiles and the schedule logic and web page pass their tests, but nothing has been run on real hardware yet (ESP32 flash, Mega serial link, DS3231).

## License
MIT
