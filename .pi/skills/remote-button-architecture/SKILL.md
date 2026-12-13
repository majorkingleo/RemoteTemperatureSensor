---
name: remote-button-architecture
description: 'Understand, modify, or debug the UselessPope-RemoteButton project: an ESP32 Arduino sketch that reports a button via UDP and plays NeoPixel sequences on commands received over HTTP. Use when asked how this project works, to add features, fix bugs, change pins/WiFi, or explain the RemoteButton sketch, modules, or protocols.'
---

# UselessPope-RemoteButton Architecture

## Overview

An ESP32-WROOM-32 (AZ-Delivery Dev Kit V4) running an Arduino sketch. It has one
push button and one NeoPixel LED.

- **Outgoing:** when the button is pressed, released, or on a 10 s timer, the
  board sends a short UDP datagram to the local network.
- **Incoming:** a server (or anyone) opens an HTTP connection to the board on
  port 80 and sends a command that reprograms the LED blink sequence.

The board is stateless beyond what is described here: it does not persist any
configuration across reboots.

## Hardware / Pin Map

Defined at the top of [RemoteButton.ino](../../../RemoteButton/RemoteButton.ino).

| Signal | GPIO | Notes |
|--------|------|-------|
| Button | 19 | `PIN_BUTTON`, active-high: switch to 3V3, `INPUT_PULLDOWN`, `set_inverted(false)` |
| NeoPixel data | 32 | `PIN_LED1`, single LED at index 0 |
| Boot button | 0 | `PIN_BUTTON_BOOT_0`, only used by a commented-out `CountButton` |
| Debug UART | UART0 via CP2102 | 115200 baud |

The [README.md](../../../README.md) lists GPIO3 for the button and GPIO33/25 as
additional NeoPixel channels; the current code uses GPIO19 and a single LED on
GPIO32 only. Treat the code as authoritative and update the README if you move pins.

## Build & Flash

The project is a plain Arduino sketch. There is no `platformio.ini`; build with
Arduino IDE 2.3.5.

1. **Preferences → Additional Boards Manager URLs**:
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`
2. **Boards Manager**: install `esp32` by Espressif Systems.
3. **Board**: `ESP32 Dev Module` with **PSRAM disabled** (this module has none).
   Do **not** select a WROVER/uPesy variant — it enables PSRAM and logs
   `quad_psram: PSRAM ID read error` on every boot.
4. **Library**: install `Adafruit NeoPixel` (Library Manager).
5. **Verify** (checkmark) to compile, **Upload** (arrow) to flash.
6. Serial console at 115200 baud.

## Module Map

All sources live in [RemoteButton/](../../../RemoteButton/). The Arduino IDE
concatenates all `.ino` files into one translation unit; `.h` files provide the
class interfaces. Entry point (`setup`/`loop`) is
[RemoteButton.ino](../../../RemoteButton/RemoteButton.ino).

| File | Responsibility |
|------|----------------|
| [RemoteButton.ino](../../../RemoteButton/RemoteButton.ino) | Globals, `setup()`/`loop()`, WiFi init, reset-reason log, ping timer |
| [Button](../../../RemoteButton/Button.h) | Debounced digital button poll (`gather()`), inverted-logic support |
| [CountButton](../../../RemoteButton/CountButton.h) | `Button` subclass that counts presses in a range (currently unused) |
| [MultiWiFi](../../../RemoteButton/MultiWiFi.h) | Scans networks and connects to the first matching configured SSID |
| [SendAction](../../../RemoteButton/SendAction.h) | Builds and sends UDP datagrams to learned server IPs |
| [LedCommandSequence](../../../RemoteButton/LedCommandSequence.h) | Parses a color sequence command and plays it on the NeoPixel, non-blocking |
| [CommandSetButtonPressedLights](../../../RemoteButton/CommandSetButtonPressedLights.h) | `LedCommandSequence` for the `SetButtonPressedLights=` command + default |
| [CommandSetButtonReleasedLights](../../../RemoteButton/CommandSetButtonPressedLights.h) | `LedCommandSequence` for the `SetButtonReleasedLights=` command + default |
| [CommandClient](../../../RemoteButton/CommandClient.h) | TCP server (port 80), reads HTTP lines, routes them to LED commands |

## Data Flow: Button Press

`loop()` in [RemoteButton.ino](../../../RemoteButton/RemoteButton.ino):

1. `button.gather()` polls GPIO19 and accepts a level only after it has been
   stable for 30 ms, so one physical press yields exactly one event pair.
2. If `did_button_changed_state()`:
   - pressed → `send_action->send("ButtonPressed")`, print `pressed`, play the
     pressed LED sequence.
   - released → `send_action->send("ButtonReleased")`, print `released`, play
     the released LED sequence.
3. Every 10 s `send_action->send("Ping")` keeps the server's device list fresh.
4. `command_set_*_lights()` tick their current LED sequence (non-blocking).
5. `client()` accepts an HTTP connection; if a client connected, its IP is fed
   to `SendAction::add_server_ip()` so future UDP messages also reach it.

## Communication Protocols

### Outbound UDP (board → server)

[SendAction.ino](../../../RemoteButton/SendAction.ino) sends to **UDP port
22000** on every IP in `server_ips`. Text format, one line per message:

```
TIME=<millis>;SEQ=<counter>;MAC=<mac>;IP=<ip>;ACTION=<ButtonPressed|ButtonReleased|Ping>\n
```

- `server_ips` starts with the subnet broadcast address
  (`localIP | ~subnetMask`), computed in the `SendAction` constructor.
- New IPs are added from inbound HTTP connections (see below), so a server that
  talks to the board over TCP also receives UDP updates.

### Inbound HTTP/TCP (server → board)

[CommandClient.ino](../../../RemoteButton/CommandClient.ino) listens on **port
80**. It accepts one client at a time, accumulates bytes, sends a minimal
`HTTP/1.0 200 OK` response when it sees the end of the headers, then scans each
received line against the registered `LedCommandSequence` commands.

A command line looks like:

```
SetButtonPressedLights=FF00000064FF00000064
SetButtonReleasedLights=00FF00006400FF000064
```

Each command body is a concatenation of 8-hex-char chunks, each encoding
`RRGGBBDDDD`:
- `RR` `GG` `BB` — NeoPixel color (00–FF)
- `DDDD` — delay in milliseconds before the next step

Example: `FF00000064` = red for 100 ms. See
[test/test.sh](../../../test/test.sh) for live examples using `wget`.

## Useful Debug Output

- `boot, reset reason: ...` — printed in `setup()` from `esp_reset_reason()`.
- `playing: <RRGGBBDDDD>` — each step as the LED sequence runs.
- `command: <RRGGBBDDDD>` — each parsed chunk from an HTTP command.
- `Broadcastip=<ip>` — the UDP broadcast target computed at startup.
- `button pin idle level: <0|1>` — level read 50 ms after `INPUT_PULLDOWN` is
  configured; `0` is expected. `1` means the pin is driven high (button stuck
  or wired to 3V3 only) and no press can ever be detected.

## Tools

- [tools/serial_monitor.py](../../../tools/serial_monitor.py) — Linux-only serial
  console dump using raw termios (no pyserial). Usage:
  - `./tools/serial_monitor.py` — dump from the first `/dev/ttyUSB*`/`/dev/ttyACM*`
  - `./tools/serial_monitor.py --reset` — reboot the board first and capture the
    full boot log
  - `./tools/serial_monitor.py /dev/ttyUSB0 -b 115200 -o console.log` — tee to a file
  - Stop with Ctrl+C.
- [scripts/install_arduino_cli.sh](../../../scripts/install_arduino_cli.sh) — installs
  `arduino-cli` on CachyOS/Arch (pacman package, GitHub release fallback);
  `--with-esp32` also installs the core and `Adafruit NeoPixel`.
- [scripts/compile.sh](../../../scripts/compile.sh) — `arduino-cli compile` for
  `esp32:esp32:esp32`; `--upload -p /dev/ttyUSB0` also flashes. `FQBN`,
  `WARNINGS`, `SKETCH_DIR` and `ARDUINO_CLI` are overridable via environment.
- [.vscode/tasks.json](../../../.vscode/tasks.json) — VS Code tasks
  `Arduino: Compile` (default build), `Arduino: Clean & Compile` and
  `Arduino: Compile & Upload`; a problem matcher maps diagnostics to the
  Problems panel.

## Gotchas

- **Hardcoded WiFi credentials** live in `initMultiWiFi()` in
  [RemoteButton.ino](../../../RemoteButton/RemoteButton.ino) (`TKPapst` /
  `johannespaul`). There is also an unused single-network `initWiFi()`.
- **Board selection matters**: choosing a WROVER/uPesy board enables PSRAM and
  breaks boot with a PSRAM read error.
- **Serial port contention**: the Arduino IDE Serial Monitor holds the port;
  close it before using `serial_monitor.py`.
- **Button polarity**: the switch connects GPIO19 to **3V3** and the internal
  pull-down holds the pin low, so the sketch uses `INPUT_PULLDOWN` with
  `set_inverted(false)` (HIGH = pressed). `INPUT_PULLUP` + `set_inverted(true)`
  leaves the pin reading HIGH permanently and no press is ever detected.
- **`MultiWiFi` is vendored** (MPL 2.0, see
  [MultiWifi.LICENSE.txt](../../../RemoteButton/MultiWifi.LICENSE.txt)) and was
  modified because ESP32 status handling differs from stock Arduino.
- **LED sequences are non-blocking**: `LedCommandSequence::operator()()` must be
  called from `loop()` for steps to advance; delays use `millis()`, never
  `delay()`.
