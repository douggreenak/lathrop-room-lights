# Wiring

## ESP32 to Mega (matches `firmware/src/lights.h`)
| ESP32 | Mega | Note |
|-------|------|------|
| GPIO25 (TX) | Pin 0 (RX0) | Serial, 9600 baud. 3.3 V is read as HIGH by the Mega, no level shifter needed |
| GND | GND | Shared ground |

Unplug the Mega's USB from any computer while the ESP32 is wired to pin 0, because they share that pin.

The ESP32 gets the time from Wi-Fi (NTP). No clock module is needed.

## Mega to light strips (from the original program's code)
Adafruit NeoPixel strips, GRB, 800 kHz, one data wire each.

| Strip | Mega data pin | Pixels |
|-------|---------------|--------|
| 1 | 2 | 120 |
| 2 | 4 | 120 |
| 3 | 6 | 120 |
| 4 | 8 | 120 |
| 5 | 9 | 120 |
| 6 | 11 | 119 |
| 7 | 13 | 120 |

Read from the machine code, not from the physical wiring. Check that pins 2, 4, 6, 8, 9, 11 and 13 really go to the strips. How the strips are powered is not known from the code.

## Other Mega pins the original used
| Pins | Use |
|------|-----|
| 22, 26, 27, 32, 33, 38, 39, 44, 45, 50, 51 | Outputs, written HIGH/LOW around each command. Purpose unknown |
| A6, A8, A10 (60, 62, 64) | Inputs, read only by the sound modes k, l, m |

## Using an Arduino Uno instead of the Mega
Sketch: `uno/lathrop_lights_uno/lathrop_lights_uno.ino` (board: Arduino Uno, library: Adafruit NeoPixel).

```
ESP32 GPIO25 (TX) ---> Uno D0 (RX)
ESP32 GND ------------> Uno GND
Uno D2, D4, D6, D8, D9, D11, D13 ---> data in of strips 1..7
```

| ESP32 | Uno | Note |
|-------|-----|------|
| GPIO25 (TX) | D0 (RX) | Serial, 9600 baud. Unplug the Uno's USB while this is connected |
| GND | GND | Shared ground |

| Strip | Uno data pin | Pixels |
|-------|--------------|--------|
| 1 | D2 | 120 |
| 2 | D4 | 120 |
| 3 | D6 | 120 |
| 4 | D8 | 120 |
| 5 | D9 | 120 |
| 6 | D11 | 119 |
| 7 | D13 | 120 |

The strip pins are the same as on the Mega, so the strip wiring does not change.

Pins moved from the Mega to the Uno:

| Mega | Uno | Note |
|------|-----|------|
| A6 | A0 | Sound input (modes k, l, m, not rebuilt on either board) |
| A8 | A1 | Sound input |
| A10 | A2 | Sound input |
| D24 | D7 | Buzzer that sounds on each mode change. The Uno sketch gives a 50 ms, 2 kHz beep (`tone()`). The recovered Mega program never drives pin 24 (it pulses 22), so confirm which Mega pin the buzzer was on |

Not available on the Uno:
- Pins 22, 26, 27, 32, 33, 38, 39, 44, 45, 50, 51 (outputs of unknown purpose on the Mega). Anything wired to them will not work.

Limits: the Uno has 2 KB of RAM, so it keeps one pixel buffer and sends it to each strip in turn. The newest 40 per-light (`L`) settings are remembered; older ones revert. Color wipes add 4 pixels per step, so they finish in about 1 second.
