# Pin assignment

Board: **AZ-Delivery ESP32 Dev Kit C V4** (ESP32-WROOM-32D), 3.3 V logic.

Sources used: `docs/ESP-32_DevKit_C_V4_Datenblatt_*.pdf` and
`docs/ESP32_DevKit_C_V4_Pinout.pdf`.

## Pin map

| Function | GPIO | Mode | Notes |
|----------|------|------|-------|
| NeoPixel data | 32 | output (RMT) | Single NeoPixel; same pin as RemoteButton |
| Simple LED | 33 | output | Optional, one-color LED |
| DHT22 #1 data | 4 | input + pullup | Indoor sensor; 4.7–10 kΩ pullup to 3.3 V |
| DHT22 #2 data | 22 | input + pullup | Outdoor sensor; 4.7–10 kΩ pullup to 3.3 V |
| DHT22 power reset | 16 | output | Switches DHT22 power for the watchdog reset |

All pins are used with 3.3 V levels. Do not apply 5 V to any GPIO.

## Constraints considered

From the Dev Kit C V4 datasheet:

| Rule | GPIOs | Effect on this design |
|------|-------|-----------------------|
| Input-only | 34, 35, 36, 39 | Cannot be outputs → not used |
| Flash SPI | 6–11 | Reserved for the onboard flash → not used |
| Strapping pins | 0, 2, 4, 5, 12, 15 | Must be at the right level at boot → avoided for outputs |
| HIGH/PWM at boot | 1, 3, 5, 14, 15 | Would glitch an output during boot/reset → avoided for outputs |

Notes:

- GPIO4 and GPIO22 are the same DHT22 pins used in `pi_sensor`, so the wiring
  is familiar. GPIO4 appears in the AZ datasheet's strapping list; the DHT22
  data line idles HIGH through the pullup, which satisfies that requirement.
  If boot trouble ever appears, GPIO16/17 are the fallback data pins.
- GPIO32/33 are touch/ADC-capable but are used here as plain digital outputs;
  that is fine and matches RemoteButton.

## DHT22 power reset (GPIO16)

The DHT22 occasionally locks up and only a power cycle recovers it (see the
`pi_sensor` notes). GPIO16 is reserved as the power-cycle line.

Recommended circuit — logic-level N-MOSFET as a low-side switch on the DHT22
GND:

```
DHT22 VCC  ── 3.3 V
DHT22 DATA ── GPIO4 / GPIO22  + 4.7–10 kΩ pullup to 3.3 V
DHT22 GND  ── MOSFET drain
MOSFET source ── board GND
MOSFET gate ── GPIO16  + 10 kΩ pulldown to GND
```

Polarity:

- GPIO16 **HIGH** = DHT22 powered on.
- GPIO16 **LOW** = DHT22 powered off.

The 10 kΩ gate pulldown guarantees the sensor is **off during boot/reset**
until the firmware drives the pin high.

Alternative: reuse the pi_sensor relay board (active-low: 0 = on, 1 = off).
In that case invert the polarity in firmware and keep the boot state = off.

## Firmware usage

- On boot: drive GPIO16 HIGH after setup to power the sensors.
- After N failed DHT22 reads: drive GPIO16 LOW, wait a few seconds, drive HIGH,
  wait for the sensor to settle, then retry.
- Never leave the reset line floating; the gate pulldown handles the unconfigured
  boot state.

## Current / power

- One NeoPixel can draw up to ~60 mA at full brightness; WiFi TX adds short
  current peaks.
- Two DHT22 sensors draw a few mA.
- The Dev Kit's USB 5 V regulator is normally sufficient for this load; verify
  if the board is powered from a different source.
