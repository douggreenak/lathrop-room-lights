# Wiring

## ESP32 to Mega (matches `firmware/src/lights.h`)
| ESP32 | Mega | Note |
|-------|------|------|
| GPIO25 (TX) | Pin 0 (RX0) | Serial, 9600 baud. 3.3 V is read as HIGH by the Mega, no level shifter needed |
| GND | GND | Shared ground |

Unplug the Mega's USB from any computer while the ESP32 is wired to pin 0, because they share that pin.

## ESP32 to clock
| ESP32 | DS3231 |
|-------|--------|
| GPIO21 | SDA |
| GPIO22 | SCL |
| 3V3 | VCC |
| GND | GND |

## Mega to light strips
Pins read from the Mega's old program (`recovered/FINDINGS.md`). **Not checked against the real wiring.**

| Mega pins | Goes to |
|-----------|---------|
| 26 / 27 | Strip (data pin / clock pin?) |
| 32 / 33 | Strip (data pin / clock pin?) |
| 38 / 39 | Strip (data pin / clock pin?) |
| 44 / 45 | Strip (data pin / clock pin?) |
| 50 / 51 | Strip (data pin / clock pin?) |
| 22 | Set HIGH by the old program. Purpose unknown |

Unknowns:
- Which pin of each pair is data and which is clock. `mega/per_light/per_light.ino` assumes the first is data.
- Whether the strips have a clock wire at all (APA102/DotStar) or only one signal wire (WS2812/NeoPixel).
- The old program has seven strips but only five pin pairs. How the other two are connected is unknown.
- How the strips are powered. Check the real wiring before connecting anything new.
