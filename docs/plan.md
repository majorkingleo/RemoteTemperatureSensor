# Remote Temperature Sensor

## What I want

Build a remote sensor on an **ESP32-WROOM-32** Dev Kit with up to **2× DHT-22**
sensors. The ESP32 reads the DHT-22 values and broadcasts them via **UDP** to a
server.

- One **NeoPixel LED** indicates the server connection state.
- Optional: a second, simple single-color LED on another pin.
- Up to 2× DHT-22 sensors.
- Build everything on this machine with **VS Code**.
- Use the Arduino code base from `../UselessPope-RemoteButton` as a starting
  point.

## What I have

- ESP32 module, same as in `../UselessPope-RemoteButton`
  (AZ-Delivery ESP32 Dev Kit V4, ESP32-WROOM-32).
- DHT22 experience from `../DewPointVentilation` (STM32 bit-banging, not directly
  portable to Arduino).
- DHT22 experience from `../pi_sensor/get_data_from_sensors.py` on a Raspberry Pi 3
  (note: DHT22 sometimes locks up and needs a power cycle).

## Where the data goes

The RemoteButton data is caught by `../UselessPope-Broker`. The sensor data
should be caught in the same style:

- UDP port **22000** (`network.UDPListenPort` in the broker config).
- One line per message, `KEY=VALUE;...` separated by `;`, terminated by `\n`.
- Example today:
  `TIME=650922;SEQ=161;MAC=D8:BC:38:FA:EF:20;IP=192.168.1.137;ACTION=ButtonReleased`

The current `ButtonListener` in the broker rejects unknown keys, so the sensor
needs its own listener and table (do **not** overload `BUTTON_QUEUE`).

## Decision: one project or two?

**Keep them as two separate projects.**

- This project (`RemoteTemperatureSensor`): ESP32 Arduino firmware, VS Code
  tasks, and `arduino-cli` build scripts.
- `../UselessPope-Broker`: the server side. Add a `SensorListener` and a new DB
  table (e.g. `SENSOR_READING`) in the same style as `ButtonListener`.

Reason: the firmware is an Arduino sketch, the broker is a C++/autotools server
with its own DB layer and deployment target. Mixing both toolchains in one
repository would make the build and deployment more complicated. The broker
already exists and is reusable, so extend it instead of duplicating it.

## Message format for the sensor (implemented)

Implemented message, same `KEY=VALUE;...` style (`NAME` was inserted after
`SEQ` so a server can identify a device without knowing its MAC):

```
TIME=<millis>;SEQ=<n>;NAME=<name>;MAC=<mac>;IP=<ip>;ACTION=SensorReading;SENSOR=<0|1>;TEMP=<°C>;HUM=<%>;VALID=<0|1>
TIME=<millis>;SEQ=<n>;NAME=<name>;MAC=<mac>;IP=<ip>;ACTION=Log;LEVEL=<LEVEL>;MSG=<text>
```

- `NAME` is configurable (`/config?SetName=`, stored in NVS). Order of
  precedence: stored name, `SENSOR_NAME` from `secrets.h`, then the MAC address.
  `;` and `=` are stripped so the name cannot break the protocol.
- `TIME` is uptime in `millis()` (relative). The broker should timestamp on
  receipt, or the ESP32 gets NTP and sends a real timestamp.
- `VALID` marks a failed DHT22 checksum/read so the server can store or drop it.
  In practice only valid readings are sent; a failure is reported as a `Log`
  warning instead.
- `SENSOR` is the sensor index (0/1), independent of the device name.
- Add `DEWPOINT` optionally (broker or firmware can compute it; the
  DewPointVentilation project already has the Magnus formula).

## Logging strategy

Logging also goes over UDP, using the same `KEY=VALUE;...` line format and port
22000, so the existing listener/broker sees it without a second channel.

```
TIME=<millis>;SEQ=<n>;MAC=<mac>;IP=<ip>;ACTION=Log;LEVEL=<DEBUG|INFO|WARN|ERROR>;MSG=<text>
```

Rules:

- Serial (115200 baud) stays for boot logs and local debugging; UDP logging
  starts once WiFi is connected.
- Use UDP log messages for state changes and errors only — never for every
  measurement (that is what `ACTION=SensorReading` is for).
- Levels: `DEBUG`, `INFO`, `WARN`, `ERROR`.
- `MSG` must not contain `;` or `=` (they would break the keyvalue parser).
  Keep messages short and within one UDP datagram.
- Log lines go to the same target list as sensor readings (broadcast + learned
  server IPs), so the Python listener/broker receives them.
- UDP is lossy and unordered: it is a diagnostics channel, not a reliable audit
  log. The broker timestamps on receipt (`TIME` is uptime `millis()`).
- In the broker, the UDP listener must recognize `ACTION=Log` and ignore it
  (or print it), never insert it into `BUTTON_QUEUE`.

## Example Python listener (CSV)

For development, a minimal Python listener can log the sensor data to CSV and
print UDP log messages while keeping the `KEY=VALUE;...` message format. It
listens on UDP port 22000, appends one row per `ACTION=SensorReading` message,
and writes `ACTION=Log` messages to `sensor.log`.

```python
#!/usr/bin/env python3
"""Minimal UDP listener for the RemoteTemperatureSensor.

Receives the KEY=VALUE;... messages on port 22000:
- ACTION=SensorReading -> appended as one row in a CSV file.
- ACTION=Log            -> printed to stdout and appended to sensor.log.
- everything else       -> ignored.
"""

import csv
import os
import socket

UDP_IP = "0.0.0.0"          # listen on all interfaces
UDP_PORT = 22000            # same port the sensor sends to
CSV_FILE = "sensor_readings.csv"
LOG_FILE = "sensor.log"

# Column order for the CSV. Keys are kept from the keyvalue message.
FIELDS = ["TIME", "SEQ", "MAC", "IP", "ACTION", "SENSOR", "TEMP", "HUM", "VALID"]


def parse_keyvalue(line):
    """Parse 'K1=V1;K2=V2;...' into a dict."""
    message = {}
    for chunk in line.split(";"):
        if "=" not in chunk:
            continue
        key, _, value = chunk.partition("=")
        message[key.strip()] = value.strip()
    return message


def main():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((UDP_IP, UDP_PORT))
    print(f"listening on udp/{UDP_PORT}, csv={CSV_FILE}, log={LOG_FILE}")

    write_header = not (os.path.exists(CSV_FILE) and os.path.getsize(CSV_FILE) > 0)

    with open(CSV_FILE, "a", newline="") as csv_file, open(LOG_FILE, "a") as log_file:
        writer = csv.DictWriter(csv_file, fieldnames=FIELDS)

        if write_header:
            writer.writeheader()
            csv_file.flush()

        while True:
            data, addr = sock.recvfrom(4096)

            for line in data.decode("utf-8", "replace").splitlines():
                message = parse_keyvalue(line)
                action = message.get("ACTION")

                if action == "SensorReading":
                    row = {field: message.get(field, "") for field in FIELDS}
                    writer.writerow(row)
                    csv_file.flush()
                    print(f"{addr[0]}:{addr[1]} -> {row}")

                elif action == "Log":
                    entry = f"{message.get('LEVEL', 'INFO')} {message.get('MSG', '')}"
                    log_file.write(entry + "\n")
                    log_file.flush()
                    print(f"{addr[0]}:{addr[1]} [LOG] {entry}")


if __name__ == "__main__":
    main()
```

## LED states

UDP is connectionless, so "server connection" must be defined explicitly.
Proposal:

| State | NeoPixel | Simple LED |
|-------|----------|------------|
| Boot | yellow | off |
| WiFi connecting | red / blinking | off |
| WiFi connected | green | off |
| Server confirmed | green (steady) | on |
| Server lost / timeout | red / blinking | off |
| Sensor read error | magenta | off |

"Server confirmed" requires the broker to send something back (a UDP ACK or a
TCP registration like the existing `CommandClient`). Without that, the LED can
only show WiFi state, not server state. Not implemented: the LED shows WiFi
state and sensor errors.

## Return path / server config (implemented)

The RemoteButton had a hand written TCP server on port 80 (`CommandClient`) that
scanned incoming lines for `Command=Value`. For the sensor that is replaced by
the ESP32 `WebServer` library, which routes paths and parses query parameters -
less code, no custom protocol.

Currently implemented endpoints:

| Endpoint | Purpose |
|----------|---------|
| `GET /` | HTML status page: device state, sensors, UDP targets, WLANs, add/remove forms |
| `GET /config` | config actions, answers `303` back to `/` |
| `GET /status` | the same state as JSON, for scripts |
| `POST /update` | firmware upload (OTA), needs password + maintenance mode |

Config actions (all `GET`, so `curl`/`wget` and browser forms both work):

```
/config?Maintenance=1                     (required for every action below)

/config?SetRef=0&RefValue=21.5            temperature reference for sensor 0
/config?ClearRef=0
/config?SetPassword=<pw>
/config?ClearPassword=1

/config?SetName=balcony

/config?EnableSensor=0
/config?DisableSensor=1

/config?AddTargetIP=192.168.1.10
/config?DelTargetIP=192.168.1.10
/config?AddWlanSsid=MyWiFi&AddWlanPass=secret
/config?AddWlan=MyWiFi%7Csecret          (the '|' separator, url encoded)
/config?DelWlan=MyWiFi
```

Maintenance mode gates every action (auto-off after 10 minutes), and an optional
HTTP basic password protects the whole page. A temperature reference per sensor
gives a calibration offset: `offset = reference - raw_at_set`, applied to every
later reading.

Scope kept deliberately small: a device name, enabling/disabling the DHT22
sensors, and add/remove for explicit UDP targets (IP only, no port, no
interval) and WLAN credentials. Remove exists because a typo would otherwise
occupy a slot forever. `SENSOR_COUNT` is the compile time maximum; which
sensors are actually present is a runtime flag, so a missing sensor needs no
recompile and produces no warnings.

Behaviour:

- The compile time entries from `secrets.h` (`WIFI_NETWORKS`, `SERVER_TARGETS`)
  are read-only and are shown as `compiled` in the UI; the runtime entries are
  shown as `nvs`.
- Adding a target while connected takes effect immediately (the sender picks it
  up without a reboot); adding a WLAN becomes effective on the next connect
  attempt.
- Nothing is learned implicitly - the browser IP is not added automatically, it
  has to be configured.

Caveats:

- UDP broadcast to port 22000 already reaches the listener on a single subnet;
  explicit targets are mainly needed when the server is on another subnet or
  data must go to one specific host.
- No auth on the config endpoint. Anyone in the LAN can add a target or a WLAN.
  A token can be added later if needed.
- The page is built into a `String` per request (~4 KB transiently). Measured
  cost of the whole feature: ~56 KB flash, ~0.5 KB static RAM.

## WiFi provisioning without an initial WLAN (implemented)

Status: implemented. Without at least one network the device would retry every
30 s forever and only a serial reflash would help - the fallback access point
below removes that dead end.

Solution: a **fallback SoftAP with a captive portal**, plus a serial command as
the always-available rescue path.

### Trigger

Switch to access point mode when either

- there are **no credentials at all** (0 in `secrets.h` and 0 in NVS), or
- the **BOOT button is held for more than 5 s** (`AP_BUTTON_HOLD_MS`) -
  covers a changed router, a new WLAN password, a typo saved over the web form,
  or simply wanting to provision a device that was flashed with an old
  `secrets.h`.

An automatic fallback after N failed connection attempts was considered and
dropped: an AP that appears on its own during a router outage is surprising,
while the button is always physically there and makes the intent explicit.

### BOOT button (GPIO0)

The board has two buttons: **EN** (reset/reboot) and **BOOT**, which pulls
GPIO0 to ground.

- GPIO0 is a **strapping pin**: LOW during reset puts the chip into the ROM
  download mode. The firmware reads the button only after boot, and the press
  must happen after the device is up - do not hold it while powering on.
- Input with pullup: `pinMode( PIN_BUTTON_BOOT, INPUT_PULLUP )`; the Dev Kit
  already has a 10 kΩ pullup, pressed = LOW.
- Debounced, non-blocking hold detection in `loop()`: the level has to be LOW
  continuously for `AP_BUTTON_HOLD_MS` (5000 ms); releasing earlier resets the
  counter.
- Feedback while holding: the NeoPixel shows a provisioning colour (blue), so
  it is visible that the hold is being recognised; after the 5 s the AP starts
  without a reset.
- `PIN_BUTTON_BOOT` is debounced for 30 ms and logs `boot button pressed` /
  `boot button released`; the hold time is measured from the press and switches
  to AP mode at `AP_BUTTON_HOLD_MS` (serial + `ACTION=Log` over UDP).
- In AP mode the button is still polled for the log lines but no longer
  triggers anything.

### Access point

- SSID: `Sensor-<last 3 bytes of the MAC>` (prefix `AP_SSID_PREFIX`).
- WPA2 password: `AP_PASSWORD` from `SensorConfig.h` (no open AP). Optionally
  derive it and print it on the serial console at boot.
- IP: `192.168.4.1` (ESP32 default for `WiFi.softAP()`).
- `WiFi.mode(WIFI_AP)`; no STA attempt while in AP mode, so it cannot flap.
- The DHT22 measurement keeps running; UDP sending stays off (`send_action`
  does not exist without a connection).

### Captive portal

- `DNSServer` in `loop()` answers every DNS query with `192.168.4.1`, so the
  phone/laptop opens the config page by itself after joining.
- The **existing** `ConfigServer` page is served over the AP. It already has
  the "add wlan" form (`/config?AddWlanSsid=..&AddWlanPass=..`), which stores
  the credentials with `device_config.add_wlan()` into NVS.
- After a WLAN was added in AP mode: `ESP.restart()` and boot into STA mode.
- A banner marks the page as *provisioning mode* while the AP is up.
- Unknown URLs answer `302` to the config page while the AP is up, so the
  phone/laptop captive portal popup appears.
- The AP switches itself off after `AP_TIMEOUT_MS` (15 min) by rebooting.

### Serial rescue path

While not connected, the firmware accepts one line on the 115200 console:

```
wlan MyWiFi|secret
```

which calls `device_config.add_wlan()` and retries immediately. Works with
`tools/serial_monitor.py` and never depends on the AP or the router.

### Code impact

| File | Change |
|------|--------|
| `Sensor/Sensor.ino` | `has_credentials()`, BOOT button hold detection, `start_ap_mode()` (softAP + DNSServer + `config_server.begin()`), `poll_serial_command()` |
| `Sensor/ConfigServer.ino` | `local_ip()` helper (`WiFi.softAPIP()` while in AP mode), `set_ap_mode()`, provisioning banner, captive portal redirect, reboot after adding a WLAN in AP mode |
| `Sensor/StatusLed.*` | new state `PROVISIONING` (blue, blinking) |
| `Sensor/SensorConfig.h` | `AP_SSID_PREFIX`, `AP_PASSWORD`, `PIN_BUTTON_BOOT`, `AP_BUTTON_HOLD_MS`, `AP_TIMEOUT_MS`, `DNS_PORT` |

`WiFi.softAP()` and `DNSServer` are part of the Arduino-ESP32 core, no new
dependency.

### Cost / risks

- ~3-5 KB flash, ~10-20 KB heap while the AP is up (SoftAP buffers).
- An open AP would be unacceptable -> password protected; the config page keeps
  its own basic auth (and stays open to anyone who knows the AP password if no
  http password is set - same rule as today).
- The AP must not stay on forever: `AP_TIMEOUT_MS` (e.g. 15 min) or stay until
  provisioned. A timeout is safer.
- Recovery from a bad saved WLAN: hold BOOT for 5 s after the boot, the AP
  comes up and the WLAN can be replaced or removed. Without the button the
  device would need a serial reflash.
- GPIO0 is a strapping pin - the firmware must never drive it and must not read
  it before `setup()`; a press during reset is a normal flash-mode boot.

## Config / persistence (NVS)

Config received over the return path should survive a reboot. This works on the
ESP32-WROOM-32 with the Arduino-ESP32 `Preferences` library (NVS in the onboard
flash, no extra hardware):

```cpp
#include <Preferences.h>

Preferences prefs;

// write (only on config change, not on every measurement)
prefs.begin("sensor", false);                 // namespace "sensor", read-write
prefs.putString("target_ip_0", "192.168.1.10");
prefs.putString("wlan_ssid_0", "MyWiFi");
prefs.putString("wlan_pass_0", "secret");
prefs.putUInt("target_count", 1);
prefs.putUInt("wlan_count", 1);
prefs.end();

// read (with defaults)
prefs.begin("sensor", true);                  // read-only
String ip0 = prefs.getString("target_ip_0", "");
String ssid0 = prefs.getString("wlan_ssid_0", "");
String pass0 = prefs.getString("wlan_pass_0", "");
unsigned target_count = prefs.getUInt("target_count", 0);
unsigned wlan_count = prefs.getUInt("wlan_count", 0);
prefs.end();
```

Rules:

- Write config **only when it changes** (flash has limited write cycles). Never
  write sensor readings to NVS.
- Use a namespace (e.g. `"sensor"`) and `prefs.remove()` / `prefs.clear()` for
  individual keys or a full reset.
- The default partition scheme includes an `nvs` partition; keep it if using a
  custom partition table.
- `secrets.h` holds the initial compile-time WiFi credentials (`.gitignore`d);
  runtime-added target IPs and WLAN credentials go through `Preferences`.

## Hardware / pins

From the AZ-Delivery ESP32 Dev Kit C V4 datasheet/pinout in `docs/`:

- GPIO 34–39 are input-only (no pull-ups).
- GPIO 6–11 are the flash SPI pins — avoid.
- Strapping pins (datasheet list): GPIO0, GPIO2, GPIO4, GPIO5, GPIO12, GPIO15.
- Pins that go HIGH / output PWM at boot: GPIO1, GPIO3, GPIO5, GPIO14, GPIO15.

Proposed pin map:

| Function | GPIO | Notes |
|----------|------|-------|
| NeoPixel data | 32 | RMT-capable, same as RemoteButton |
| Simple LED | 33 | output, optional |
| DHT22 #1 data | 4 | matches pi_sensor indoor; 4.7–10 kΩ pullup to 3.3 V |
| DHT22 #2 data | 23 | board layout; 4.7–10 kΩ pullup to 3.3 V |
| DHT22 power reset | 16 | output to a BC337 low-side switch that switches the DHT22 GND |

Reset line notes:

- GPIO16 is the power-cycle/reset output for the DHT22 (same purpose as the
  pi_sensor watchdog relay).
- Circuit: **BC337-xBK** (NPN, TO-92, C-B-E) as a low-side switch on the DHT22
  GND: collector to sensor GND, emitter to board GND, base via 1 kΩ to GPIO16
  plus 10 kΩ base-to-GND. GPIO16 HIGH = sensor powered on, LOW = off.
- The 10 kΩ base pulldown keeps the sensor **powered off during boot/reset**
  until the firmware drives the pin.
- If reusing a relay board like the pi_sensor one instead (which was active-low,
  0 = on, 1 = off), adapt the polarity in firmware and keep the boot state
  = power off.
- Details and component values: [pinning.md](pinning.md).

NeoPixel current (one LED ≈ up to 60 mA) plus WiFi TX plus 2× DHT22; the
Dev-Kit USB supply is usually fine, verify if powered differently.

## DHT22 reading

- Use a ready-made Arduino DHT library (e.g. Adafruit DHT sensor library)
  instead of porting the STM32 bit-banging code.
- DHT22 minimum sample interval is ~2 s. With two sensors, read them
  sequentially with spacing, not simultaneously.
- Verify NeoPixel (RMT) and DHT22 (µs timing) work together; if not, read the
  sensor on the other core or serialize the operations.
- Robustness: implement read timeout + retry and a "sensor error" LED state.
- The pi_sensor notes say the DHT22 sometimes locks up and needs a power cycle.
  Use the GPIO16 reset line (BC337 low-side switch on the DHT22 GND, or a relay
  on VCC) to power-cycle a stuck sensor after N failed reads.

## Measurement cadence

- Read the sensor(s) every few seconds (≥ 2 s).
- Broadcast every N seconds (e.g. 10–60 s).
- Optionally average several valid samples before broadcasting, like
  `DewPointVentilation` does, to filter out bad readings.

## Build / VS Code

- Copy `scripts/compile.sh`, `scripts/install_arduino_cli.sh`, and
  `.vscode/tasks.json` from `../UselessPope-RemoteButton` and adapt the sketch
  path.
- Board: `esp32:esp32:esp32` (ESP32 Dev Module). Do **not** select a
  WROVER/uPesy variant (PSRAM error on every boot).
- Initial WiFi credentials go into a `secrets.h`, added to `.gitignore`
  (RemoteButton currently hardcodes them). Additional credentials and target
  IPs can be added at runtime and stored in `Preferences` (see above).

## Open questions

- Exact GPIO pins.
- Which DHT22 Arduino library.
- Whether "server confirmed" should use the TCP return path (recommended) or a
  UDP ACK.
- DB table schema for sensor readings (if using `../UselessPope-Broker`).
- Exact `AddWlan` encoding (separator, and how to handle `=`, `;`, `|` inside
  SSID/password).
