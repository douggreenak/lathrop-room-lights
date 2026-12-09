# Lathrop Room Lights, v2

Replaces the Raspberry Pi with an ESP32 that runs the bell schedule on its own. The existing Arduino Mega keeps driving the lights. A web page (Chrome, over USB) is used to set schedules and the clock.

```
 Computer (Chrome, only when changing things)
        | USB
     [ ESP32 (time from Wi-Fi) ] --GPIO25 (TX) ---> Mega pin 0 (RX0) --> 7 pixel strips (unchanged)
                              --GND ------------> Mega GND
```

## Screenshots
The control page (Chrome, Web Serial), shown against a simulated controller. It follows your computer's light/dark setting and works on a phone-sized window.

| Light | Dark |
|---|---|
| ![Control, light](docs/screenshots/control-light.png) | ![Control, dark](docs/screenshots/control-dark.png) |
| ![Schedules, light](docs/screenshots/schedules-light.png) | ![Schedules, dark](docs/screenshots/schedules-dark.png) |
| ![Setup, light](docs/screenshots/setup-light.png) | ![Setup, dark](docs/screenshots/setup-dark.png) |

The **Room** tab shows a 3D model of the room, with each light placed where it hangs and mapped to an Arduino output:

| Light | Dark |
|---|---|
| ![Room, light](docs/screenshots/room-light.png) | ![Room, dark](docs/screenshots/room-dark.png) |

![Inside view](docs/screenshots/room-inside.png)

Narrow window: <br><img src="docs/screenshots/phone.png" width="260" alt="Phone-width layout">

The design is Material 3 Expressive (blue-teal tonal palette, shape morphing, spring motion). The page uses no pink or purple (`web/test/colorscan.py` checks this), with no external fonts or libraries, so it works offline on a restricted network.

## Parts
- ESP32 dev board (any with a USB port; update `board =` in `firmware/platformio.ini` to match)
- A Wi-Fi network the ESP32 can join (2.4 GHz). Set it in `firmware/src/secrets.h` (copy `secrets.example.h`). No clock module needed.
- 3 jumper wires to the Mega (TX, GND; the third is spare)
- Optional later: wall buttons and status LEDs

## Wiring
Wiring tables: [docs/wiring.md](docs/wiring.md)

| ESP32        | Goes to            |
|--------------|--------------------|
| GPIO25        | Mega pin 0 (RX0)   |
| GND          | Mega GND           |

Notes:
- The Mega's pin 0 is shared with its USB port. Unplug the Mega's USB from any computer while the ESP32 is wired to it.
- Power the ESP32 from its own 5V USB wall adapter (leave its VIN/5V pin unconnected). Only GND and the serial wire go to the Mega.
- Plug both power supplies into the same power strip, so the ESP32 is never on while the Mega is off.
- To change a schedule, unplug the wall adapter, plug the ESP32 into the computer, then put the wall adapter back. The schedule and clock are kept on the device.
- 3.3 V from the ESP32 is read as HIGH by the Mega. No level shifter is needed in this direction.

## What the device does
- Gets the time from the internet (NTP) over Wi-Fi. Until it has the time, the schedule stays idle; opening the web page also sets it.
- Picks the day type from a weekly pattern (for example Mon/Fri = "MonFri"), or from a manual override.
- Sends the same one-letter commands the Pi did (`w e r t u ...`). Normal mode: purple for the first and last 10 minutes of class, yellow at 5 minutes left, red at 2 minutes left, rainbow when no class is in session.
- Daylight saving time is handled on the device (default Alaska rule, editable).

## Using the web page
1. Open `web/index.html` in Chrome or Edge (double-click the file, or open it from a USB stick).
2. Plug the ESP32 into the computer. The first time only, click **Choose USB port** at the top and pick it. After that the page connects and reconnects by itself (over the controller's Wi-Fi there is nothing to click).
3. The page sets the device clock from the computer's time every time it connects.
4. Edit schedules, then press **Send schedule to device**. Use **Save to file** to keep a backup.

If **Choose USB port** does nothing, the school may have disabled Web Serial in Chrome. Test with <https://googlechromelabs.github.io/serial-terminal/>.

## 3D room and per-light mapping (Room tab)
1. **Make the model from a video (one time, on your Mac).** Film the room slowly with a phone: walk a loop along the walls, then a second loop nearer the middle, pointing at walls, floor and ceiling, with plenty of overlap, steady light, and no fast turns. One to three minutes. Then:
   ```
   xcode-select --install      # once: Swift compiler
   brew install ffmpeg         # once
   python3 tools/scan_room.py room.mp4 -o scan
   ```
   On a Mac it first reads about 8 frames a second, then Apple's Vision framework (feature prints, run on the Neural Engine) picks the 300 that give even view coverage, dropping blurry, blown-out and near-duplicate frames. Apple's Object Capture then builds a dense textured mesh (`scan/model.usdz`, opens in Quick Look), and samples 1.2 million colored points from it into `scan/room.ply`. Needs macOS 12+, Apple Silicon (or an Intel Mac with a 4 GB+ GPU) and about 16 GB of RAM at the default detail (`--detail medium` if it runs out). Expect 10 to 60 minutes. On other systems the script falls back to COLMAP, which gives a sparse cloud unless an NVIDIA GPU is present.
   **Better: capture with the iPhone app** (`tools/ios/RoomCapture`). It works on any ARKit iPhone and uses whatever sensors the phone has: every phone records camera frames with ARKit's gyro-fused, real-scale camera path, and Pro phones add LiDAR depth, which helps on blank walls. It shows which directions you have not filmed yet and warns when you move too fast. AirDrop the saved `.zip` to your Mac and run `python3 tools/scan_room.py Scan-....zip -o scan`. The model then comes out in meters, upright, with the floor at 0, so **Set floor** and **Set size** are usually not needed. Build the app once: `brew install xcodegen`, `cd tools/ios/RoomCapture && xcodegen`, open `RoomCapture.xcodeproj`, pick your Apple ID under Signing, and run it on your phone (a free Apple ID works; the app lapses after 7 days).
   **Live over a cable (optional).** Plug the iPhone into the Mac, unlock it and tap Trust, open Room Capture on the phone, and start **Room Live** (`tools/mac/RoomLive`: `xcodegen`, open the project, Run). Every keyframe streams across the cable as you film (the phone also keeps its own copy). The Mac window builds a colored point model as you move (each point takes its color from the photos, and gets firmer each time another frame sees it), plus the camera path and which directions you have filmed. Frames that come out blurry are marked in red where the phone was; **Next blurry spot** flies the view there so you can film that area again. **Color points by** Sharpness (red = seen only through blurry frames) or Confidence (red = thin, seen by few frames) shows what needs more passes. It also shows and every ~40 frames a quick Object Capture rebuild that reports **% of frames aligned** and **path drift in cm**. If drift climbs it tells you to walk back over a spot you already filmed. The live data (small preview photo, pose, depth, tracked points) goes first; the full-size photos follow in the background, and the window shows how many are still to come, so keep the cable plugged in until that finishes. On a LiDAR iPhone the Mac turns each frame's depth into a dense colored surface at once, and every minute or so Object Capture builds a textured model from a spread of the frames and shows it in place. **Add to scan** (phone app) reloads the room map ARKit saved when you stopped, waits until it recognises the room, then continues the same scan in the same coordinates; the Mac reopens that scan's folder and the phone sends only the frames the Mac lacks. Frames are saved in `~/Documents/RoomLive/Scan-.../`; when you are done, run `python3 tools/scan_room.py` on that folder as usual. No cable handy to test? `python3 tools/mock_phone.py Scan-....zip` plays a saved capture to the app (run the app with `-tcp 127.0.0.1:5760`).
2. **Open it** with **Open model…** (or try the sample room). The model is kept in this browser.
3. **Stand it up and to scale.** **Set floor**: click three spread-out spots on the floor. **Set size**: click the two ends of something you can measure and type its real length. Use **Inside view** to look around from the middle of the room (drag to turn, scroll to walk). **Save model…** writes the aligned model, so another computer can open the same one.
4. **Place lights.** Press **Place lights** and click where each light hangs. Drag a light to move it.
5. **Map each light to an output.** Pick the Arduino output (strip connector, by data pin), the first pixel, and how many pixels the light uses. Pins 26/27, 32/33, 38/39, 44/45 and 50/51 are filled in from the recovered Mega program (`recovered/FINDINGS.md`); they are unconfirmed, so check them against the wiring and edit under **Arduino outputs**.
6. **Send to controller.** The light positions and mapping are stored with the schedules on the ESP32. The 3D model itself is not.

Per-light control: **Test** turns one light on for two seconds. It only works when **Send per-light commands to the Mega** is on, and the Mega runs a program that understands the per-light line (`mega/lathrop_lights/lathrop_lights.ino`). The original Mega program would read those bytes as mode letters, so leave it off until the Mega has been reprogrammed. The ESP32 sends `L<dataPin> <firstPixel> <count> <RRGGBB>\n` at 9600 baud.

The light colors shown in the 3D view follow the current mode. The two-color modes (Normal, No Pass, Purple) show as warm white, because this page avoids pink and purple.

## Phone app: Wi-Fi with a Bluetooth backup
The Android app (`android/`) carries its own copy of the control page, so it opens even with no link. It talks to the controller over its Wi-Fi network (`LathropLights`) and also keeps a Bluetooth (BLE) link to it in the background. If Wi-Fi drops, the page moves to Bluetooth at once (the status pill reads **Connected · Bluetooth**), keeping unsaved edits; it moves back when Wi-Fi returns. The full-screen "Can't reach the controller" help appears only when neither link has worked for about 12 seconds.
- Bluetooth needs firmware with BLE (this version) and Bluetooth on in the phone. In kiosk mode the app grants itself the Bluetooth permissions and turns Bluetooth on; otherwise Android asks once.
- The BLE link has no PIN, like the Wi-Fi network. Only one phone can use it at a time.
- After the first Wi-Fi connection the app remembers the controller's Bluetooth address, so later it connects directly (on Android 11 and older that also avoids needing Location on).
- Build order: `android/build.sh` first (it bundles `web/index.html`), then the firmware (it embeds the APK).

## Flashing the ESP32 (no build needed)
The compiled firmware is in `firmware/prebuilt/`. With the ESP32 plugged in (data cable; CP2102 boards need the Silicon Labs driver approved in System Settings):
```
cd firmware/prebuilt
./flash.sh
```
It finds the port, installs esptool on first run, and flashes. If it says "Connecting..." for a long time, hold the BOOT button on the board.
It first reads the schedule off the controller and puts it back after flashing (kept as `schedule-backup-*.json`), because the Bluetooth firmware uses a different partition table (`min_spiffs`: 1.9 MB app, 128 KB for the schedule), which moves where the schedule is stored.
To rebuild from source instead: `pip install platformio && cd firmware && pio run -t upload` (the first build downloads about 1 GB).

## Tests (no hardware)
- Schedule logic and per-light frames: `c++ -std=c++17 -o /tmp/t firmware/test/test_core.cpp && /tmp/t`
- Web page against a simulated ESP32 in headless Chrome or Chromium (includes the Room tab and a pink/purple check): `web/test/run.sh`
- Video tool pieces that do not need COLMAP: `python3 tools/test_scan_room.py`

## Serial protocol (115200, newline-terminated)
Same commands over USB, the WebSocket (port 81) and Bluetooth (BLE service `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`, write lines to `…0002`, replies are notified on `…0003`; long lines go in pieces). `PING`, `STATUS`, `GET`, `SET <json>`, `TIME <unix-seconds>`, `MODE <letter>`, `DAY <name|auto>`, `LIGHT <id> <RRGGBB>` (firmware 2+, needs `room.perLight`). The config JSON has a `room` section: `perLight`, `units`, `outputs[{id,name,data,clock}]`, `lights[{id,name,x,y,z,out,start,count}]` (x, y, z in meters, y up).

## Recovered original Arduino program
`recovered/` holds the Mega's flash read-out and notes (`FINDINGS.md`):
- `mega_sketch_only.hex` is just the light program (23,372 bytes, no bootloader). Use this one to restore a Mega:
  `avrdude -p m2560 -c wiring -P <port> -b 115200 -D -U flash:w:mega_sketch_only.hex:i`
- `mega_flash.hex` is the complete raw read, bootloader included. Keep it as an archive; do not write it back through the bootloader.

## Still open
- Animation modes in the Mega (rainbow, Lathrop, Christmas, snow, fire, rain) were not decoded; they keep working because the Mega is unchanged.
- Sound modes (k, l, m): unknown whether any hardware still uses them.
- Wall buttons: not yet built.

## Project layout
```
web/index.html        the control page (single file, no dependencies)
web/test/             simulated ESP32 + headless Chrome test (run.sh), color check
tools/mac/RoomLive    Mac live view for the cable stream (USB via usbmuxd)
tools/ios/RoomCapture iPhone capture app (ARKit poses, LiDAR depth if present)
tools/scan_room.py    video or phone capture -> colored 3D model (Mac: Object Capture via tools/mac/roomscan; else COLMAP)
mega/lathrop_lights/  Mega program rebuilt from the original (all modes except the sound-reactive k, l, m) plus per-light control
firmware/src/         ESP32 firmware (PlatformIO, Arduino framework; ble_link.h = Bluetooth link)
android/              phone app: kiosk WebView + Bluetooth backup link (BleLink.java)
firmware/test/        schedule-logic unit tests
firmware/prebuilt/    compiled firmware + flash.sh
recovered/            program read back from the original Arduino Mega
docs/screenshots/     images used above
```

## Status
The Bluetooth backup link is built and tested in simulation only: the firmware compiles (Wi-Fi + BLE), the APK builds, and the page's Wi-Fi/Bluetooth switching passes its headless test against a simulated controller and app bridge. It has not yet run between a real phone and the ESP32.
Built and tested in simulation only. The video-to-3D step (the COLMAP fallback and the per-light Mega template have not been run. The Mac program `tools/mac/roomscan` (`main.swift`, `select.swift`) compiles and ran end to end on an Apple M5 with synthetic footage only: it has not been tried on a real room video. The iPhone app compiles for the simulator but has never run on a phone (ARKit and LiDAR need a real device), and its pose fit is only checked against synthetic data. The cable stream (phone listener, usbmuxd link, Room Live window) was tested only against `tools/mock_phone.py` replaying a real capture; the usbmuxd connect call has not run against a real phone, and it reports how many frames Object Capture aligned so you can tell a bad capture. The frame picking and PLY writing are tested. The prebuilt firmware in `firmware/prebuilt/` is from before per-light support; rebuild it (`pio run`) to get the `LIGHT` command. Until then the Room tab still works and saves its layout, but **Test** reports that the firmware is too old. The firmware compiles and the schedule logic and web page pass their tests, but the ESP32 has been flashed and answers over USB, but the Mega program is compiled only (never run on the Mega), and the Wi-Fi time sync has not connected yet.

## License
MIT
