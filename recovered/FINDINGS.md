# Recovered from the Arduino Mega (read 2026-11-24)

Board: Arduino Mega 2560 R3 (USB 2341:0042). Lock bits 0xCF = not read-protected. Flash read with avrdude; nothing was written.
Files: mega_flash.hex (full 256 KB image), mega_eeprom.hex (empty), lock.txt.
Sketch occupies the first 23,372 bytes (0x0000-0x5B4B); the stock bootloader sits at 0x3E000.
This is compiled code, NOT source. Everything below was read out of the disassembly.

## Serial protocol
Single character commands, `switch` on 'a'..'y' (jump table at flash 0xE4). Prints "Next Mode Activated" / "Received: <n>" on each byte.
Handled: a b d e f g h i j k l m o p q r s t u v w x y.  Unhandled: c n.  'd' and 'o' share a handler.
Every letter the old Pi program sent is handled. Extra letters d f h y were never used by the Java app.

## Hardware seen in setup()
- CORRECTED 2026-11-30 (the first reading below was wrong): the strips are Adafruit_NeoPixel, NEO_GRB + NEO_KHZ800
  (type 0x52), one data wire each, on Mega pins 2, 4, 6, 8, 9, 11, 13 (objects 0x586, 0x571, 0x55C, 0x547, 0x532,
  0x51D, 0x508). 120 pixels each, except the pin-11 strip with 119. Two more NeoPixel objects (0x4F3 pin 0, 0x4DE pin 4)
  are constructed but never begun or shown; the 120 in 0x4F5 is the length every effect uses.
- Outputs: pin 22 and pins 26, 27, 32, 33, 38, 39, 44, 45, 50, 51 are plain digital outputs written around each command
  (looks like power/indicator pairs, one HIGH and one LOW). Not strips.
- Inputs: pins 60, 62, 64 (A6, A8, A10): read by the sound-reactive modes k, l, m (floating-point smoothing).
- Serial: 9600 baud 8N1. The loop prints "Next Mode Activated", reads one byte, prints "Received: <n>", then switches.

## Colors decoded (0xRRGGBB)
| letter | old GUI name | color                                  |
|--------|--------------|----------------------------------------|
| q      | Off          | 0x000000 (all off)                     |
| a      | Red          | 0xFF0000                               |
| s      | Green        | 0x00FF00                               |
| p      | Blue         | 0x0000FF                               |
| i      | Purple       | 0xFF00B4                               |
| o (=d) | Yellow       | 0xFFFFFF  <-- WHITE, not yellow        |
| w      | Normal       | two-color call: 0xFF00B4 + accent 0x00FF00 (green) |
| e      | No Pass      | 0xFF00B4 + accent 0xFF0000 (red)       |
| r      | yellow warn  | 0xFFB400 + accent 0xFF0000             |
| t      | red warn     | 0xFF0000 + accent 0xFF0000             |
Looks like: purple main color, accent green = pass OK, red = no pass. The two-color function is at flash 0x0DA0.
Not yet decoded: u (rainbow), g (Lathrop), j (Christmas), k/l/m (sounds?), x/v/b (snow/fire/rain), f, h, y.

## Modes decoded 2026-11-30 (reconstructed in mega/lathrop_lights/lathrop_lights.ino)
Solid colors are a pixel-by-pixel wipe over all 7 strips. w/e/r/t fill with a 20-pixel band in the middle.
f = 4-block checkerboard magenta/yellow, h = 2-block magenta/gold, j = 3-block red/green (all hold until a byte arrives),
g = purple/gold stripes alternating by strip (lower half swapped), u = rainbow cycle (delay 20), y = rainbow sweep (delay 20),
b = blue streaks moving down (delay 1), x = white streaks moving down (delay 30), v = orange 0xFF3200 streaks moving up (delay 5).
Not reconstructed: k, l, m (sound reactive).
