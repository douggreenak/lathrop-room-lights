# Wiring

![Wiring diagram](wiring.svg)

## What is confirmed and what is assumed

| Part | Status |
|------|--------|
| ESP32 GPIO25 to Mega pin 0 (RX0), shared GND | Matches the firmware (`firmware/src/lights.h`) |
| Mega output pins 26/27, 32/33, 38/39, 44/45, 50/51 | Read out of the Mega's old program (`recovered/FINDINGS.md`) |
| The strips are data + clock (APA102 / DotStar) | **Not confirmed.** Pairs of pins suggest it. If the strips have only one signal wire (WS2812 / NeoPixel), use the data pin only and switch `mega/per_light/per_light.ino` to Adafruit_NeoPixel |
| Mega pin 22 is set HIGH by the old program | Purpose unknown. Not drawn; check whether anything is connected to it |
| Number of strips | The old program has seven strip objects but only five pin pairs. Some strips may share a pair, or the old wiring may use more. Check the real wiring before trusting the count of five |

## Power rules
- Power the strips from their own 5 V supply, never from the Mega's 5 V pin.
- Join the supply's GND, the Mega's GND, the ESP32's GND and every strip's GND.
- Unplug the Mega's USB from any computer while the ESP32 is wired to pin 0, because they share that pin.
- The ESP32's 3.3 V signal is read as HIGH by the Mega, so no level shifter is needed in that direction.
