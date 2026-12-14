# Pin assignment

Board: **AZ-Delivery ESP32 Dev Kit C V4** (ESP32-WROOM-32D), 3.3 V logic.

Sources used: `docs/ESP-32_DevKit_C_V4_Datenblatt_*.pdf` and
`docs/ESP32_DevKit_C_V4_Pinout.pdf`.

## Pin map

| Function | GPIO | Mode | Notes |
|----------|------|------|-------|
| NeoPixel data | 32 | output (RMT) | Single NeoPixel; same pin as RemoteButton |
| Simple LED (green) | 33 | output | Optional status LED, 220 Ω series resistor to GND |
| DHT22 #1 data | 4 | input + pullup | Indoor sensor; 4.7–10 kΩ pullup to 3.3 V |
| DHT22 #2 data | 23 | input + pullup | Outdoor sensor; 4.7–10 kΩ pullup to 3.3 V |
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

- GPIO4 is the same indoor DHT22 pin used in `pi_sensor`, so the wiring is
  familiar. GPIO4 appears in the AZ datasheet's strapping list; the DHT22 data
  line idles HIGH through the pullup, which satisfies that requirement. If boot
  trouble ever appears, GPIO16/17 are the fallback data pins.
- GPIO23 is the default VSPI MOSI pin. The VSPI bus is not used in this project
  (the NeoPixel is driven over RMT), so GPIO23 is free as a plain digital input.
  It is not a strapping pin and not HIGH at boot, so it is safe for the second
  sensor.
- GPIO22 (the second DHT22 pin on the Raspberry Pi) was replaced by GPIO23
  because of the board layout; the firmware pin is `PIN_DHT22_1` in
  `Sensor/SensorConfig.h`.
- GPIO32/33 are touch/ADC-capable but are used here as plain digital outputs;
  that is fine and matches RemoteButton.

## Simple LED (GPIO33, green)

A plain green 3 mm/5 mm LED mirrors the NeoPixel state. The firmware drives
GPIO33 HIGH to switch it on.

```
GPIO33 ── 220 Ω ── LED anode
                   LED cathode ── GND
```

Resistor choice:

- Green LED, Vf ≈ 2.1 V at 3.3 V: `R = (3.3 − 2.1) / I`.
- **220 Ω ≈ 5.5 mA** — the recommended value, well below the 40 mA absolute
  maximum per GPIO from the datasheet.
- 330 Ω ≈ 3.6 mA also works and is dimmer but even safer.
- Do not go below 150 Ω (≈ 8 mA); the pin does not need to work that hard for
  a status LED.

The LED is sourced from the pin (current flows GPIO → resistor → LED → GND).
Any green LED works; the firmware only needs on/off, no PWM.

## NeoPixel (GPIO32)

The WS2812/WS2812B pixel contains its own current limiting, so it gets **no**
series resistor in the supply line:

```
GPIO32 ── 330 Ω ── DIN
VDD    ── 3.3 V (+ 100 µF electrolytic to GND near the pixel)
VSS    ── GND
```

- The 330 Ω sits in the **data** line to damp ringing/EMI.
- The 100 µF capacitor buffers the current peaks; with one pixel it is cheap
  insurance, with several it is mandatory.
- Do not supply the pixel from a 5 V-only source while its data comes from a
  3.3 V GPIO without checking the pixel's VIH — most WS2812B tolerate 3.3 V
  data at 3.3 V supply.

## DHT22 power reset (GPIO16)

The DHT22 occasionally locks up and only a power cycle recovers it (see the
`pi_sensor` notes). GPIO16 is reserved as the power-cycle line.

Available part: **BC337-xBK** (`docs/BC337BK_DIO.pdf`, Diotec) — an NPN
Si-epitaxial planar transistor in a TO-92 case, not a MOSFET. It works fine as
a low-side switch. Note the **C-B-E** pin order of this part.

### Circuit (BC337 low-side switch)

```
DHT22 #1 VCC  ── 3.3 V
DHT22 #2 VCC  ── 3.3 V
DHT22 DATA 0  ── GPIO4   + 4.7–10 kΩ pullup to 3.3 V (mandatory)
DHT22 DATA 1  ── GPIO23  + 4.7–10 kΩ pullup to 3.3 V (mandatory)
DHT22 GND     ── BC337 collector
BC337 emitter ── board GND
BC337 base    ── 1 kΩ ── GPIO16,  plus 10 kΩ from base to GND
```

Polarity (unchanged, no inversion in firmware):

- GPIO16 **HIGH** = transistor conducts = DHT22 **powered on**.
- GPIO16 **LOW** = transistor blocks = DHT22 **powered off**.

### Component values

| Part | Value | Why |
|------|-------|-----|
| Base resistor | **1 kΩ** | I_B = (3.3 V − V_BE≈0.8 V) / 1 kΩ ≈ 2.4 mA. With h_FE ≥ 100 the transistor can sink ~240 mA; the DHT22 needs < 10 mA, so it is deep in saturation. 4.7 kΩ also works (I_B ≈ 0.45 mA). |
| Base pulldown | **10 kΩ** | Keeps the transistor off while GPIO16 is high-Z during boot/reset, so the sensors stay unpowered until the firmware drives the pin. Costs only ~0.08 mA of base current. |

Relevant BC337 limits from the datasheet: V_CEO 45 V, I_C 800 mA, P_tot 625 mW,
V_CEsat ≤ 0.7 V, V_BE ≤ 1.2 V, h_FE 100–630 (depending on the gain group).
All of them are far above what this circuit uses.

With V_CEsat well below 0.1 V at these currents, the sensor GND sits
practically on board GND — no effect on the 3.3 V supply or the data line.

### Measured values / what a wrong topology looks like

The switch must sit in the **GND** path (low side). If the BC337 ends up in the
**VCC** path instead, it works as an emitter follower and the sensor never gets
the full 3.3 V:

| Measurement (at the sensor pins) | Low side (correct) | High side (wrong) |
|---|---|---|
| sensor supply while ON | **3.25 V** (Vcc − V_CEsat) | **2.26 V** (3.3 V − V_BE − I_B·R_B) |
| sensor supply while OFF | **0 V** | **3.26 V** (phantom feed, see below) |

2.26 V was actually measured on this build: the DHT22 then runs below its
minimum supply of 3.3 V, which shows up as random `no response` reads.

### Phantom powering through the data line

DHT22 **modules** carry a 10 kΩ pullup from DATA to VCC. With the supply
switched off but DATA still pulled up, the sensor is fed through
`3.3 V → pullup → DATA → module pullup → VCC` and keeps its state - a power
cycle that never resets anything (measured 3.26 V on a "powered off" sensor).

Two things are needed:

1. The switch in the GND path (see above).
2. The firmware holds DATA **low** while the supply is off
   (`DhtReader::set_power()`), so that path is closed.

Verification: with `/config?PowerCycle=1` triggered from the page, the voltage
at the sensor must drop to ~0 V for 2 s - measure at the sensor's own VCC/GND
pins, not against board GND.

### Pinout warning

The BC337-xBK is **C-B-E** in TO-92. Many other TO-92 NPN parts (BC547,
2N3904, ...) are **E-B-C** — verify the part before soldering, a swapped
collector/emitter still "works" but with much lower gain.

### Identify the legs and the topology with a multimeter

Two different mistakes look similar and are told apart by two measurements:

**1. Which leg is the base** (meter in diode mode): the leg that shows a diode
drop (~0.7 V) to *both* other legs, with the red probe on it, is the base. The
other two show no conduction between them.

**2. Is the switch in the GND path or in the VCC path?** Measure the voltage
across the transistor (collector to emitter) while it should be on:

| Reading | Meaning |
|---------|---------|
| 0.05 … 0.15 V | correct, the transistor is saturated (switch) |
| 0.5 … 0.8 V | **C and E swapped**: reverse-active mode, works but loses ~0.6 V and has almost no gain |
| ~1 V | **emitter follower**, the transistor sits in the +3.3 V line |
| ~3 V | transistor does not conduct at all (base drive problem) |

Both mistakes were seen on this build: 1.04 V (emitter follower, sensor at
2.26 V) and 0.62 V (C/E swapped, sensor at 2.68 V). The DHT22 needs 3.3 V, so
both leave the sensor below spec even though it sometimes answers.

Sanity check for a correct low-side switch with GPIO16 HIGH: base to board GND
is ~0.8 V (the B-E junction clamps it), not ~3 V.

An emitter follower loses V_BE by design: with the 1 kΩ/10 kΩ base divider the
base sits at 3.00 V, the emitter at 2.26 V - measured on this build. The sensor
then runs below its 3.3 V minimum.

**3. Confirm the direction:** with GPIO16 HIGH, measure base → board GND
(expect ~3.0 V) and base → sensor VCC (expect ~0.75 V). If the 0.75 V appears
between base and *sensor VCC*, then the sensor node is the emitter - wrong
topology.

The NPN must switch the **ground** side: collector to the sensor GND, emitter to
board GND, 3.3 V permanently on the sensor VCC. An NPN with the load on the
emitter (high side) cannot work, that is a job for a PNP or a P-channel MOSFET.

### Alternatives

- Logic-level N-MOSFET as a low-side switch on the DHT22 GND (drain to sensor
  GND, source to board GND, gate to GPIO16, 10 kΩ gate pulldown).
- Reuse the pi_sensor relay board (active-low: 0 = on, 1 = off). In that case
  invert the polarity in firmware and keep the boot state = off.

### Notes

- Both DHT22 sensors can share one switch: connect both GND pins to the
  collector, the total current stays at a few mA.
- Alternatively switch the 3.3 V side with a high-side PNP/PMOS; the low-side
  NPN above is simpler and needs no extra inversion.

### Pullup is required

The DHT22 data line needs an external 4.7–10 kΩ pullup to 3.3 V. The internal
~45 kΩ pullup the firmware enables is only a fallback - without the external
resistor reads fail or return checksum errors, typically only for the sensor
with the longer wire.

## Firmware usage

- On boot: drive GPIO16 HIGH after setup to power the sensors.
- After N failed DHT22 reads: drive GPIO16 LOW, wait a few seconds, drive HIGH,
  wait for the sensor to settle, then retry.
- Never leave the reset line floating; the base pulldown handles the
  unconfigured boot state.

## Current / power

- One NeoPixel can draw up to ~60 mA at full brightness; WiFi TX adds short
  current peaks.
- Two DHT22 sensors draw a few mA.
- The Dev Kit's USB 5 V regulator is normally sufficient for this load; verify
  if the board is powered from a different source.
