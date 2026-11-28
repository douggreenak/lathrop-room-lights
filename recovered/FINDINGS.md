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
- Outputs: pin 22 (set HIGH), and pairs 26/27, 32/33, 38/39, 44/45, 50/51.
- Inputs: pins 60, 62, 64 (A6, A8, A10), unused as far as seen.
- Seven pixel-strip objects in RAM (0x508, 0x51D, 0x532, 0x547, 0x55C, 0x571, 0x586), each with begin()/show()
  and setPixelColor(index, r, g, b) style calls. Pins used in pairs suggests a data+clock style pixel (UNCONFIRMED).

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
