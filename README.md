# RemoteTemperatureSensor

Remote temperature/humidity sensor on an **ESP32-WROOM-32**
(AZ-Delivery ESP32 Dev Kit C V4) with up to two **DHT-22** sensors. The ESP32
broadcasts the values as UDP datagrams to a server, a NeoPixel shows the device
state.

Derived from [UselessPope-RemoteButton](../UselessPope-RemoteButton): the WiFi
handling, the UDP message format and the NeoPixel code were reused from there.

## Status

Phase 1 (firmware MVP) and Phase 3 (HTTP config interface) are implemented: the
ESP32 connects to WiFi, samples the DHT22 sensors, broadcasts readings and log
lines over UDP, and serves a small admin page on port 80 for additional UDP
targets and WLAN credentials. Phase 2 (broker integration) is planned only, see
[docs/implementation-plan-low-cost-agent.md](docs/implementation-plan-low-cost-agent.md).

## Documentation

| Document | Content |
|----------|---------|
| [docs/plan.md](docs/plan.md) | Goal, protocol, LED states, logging strategy |
| [docs/pinning.md](docs/pinning.md) | Pin assignment and reset circuit |
| [docs/implementation-plan-low-cost-agent.md](docs/implementation-plan-low-cost-agent.md) | Phased implementation plan |

## Hardware

| Signal | GPIO |
|--------|------|
| NeoPixel data | 32 |
| Simple LED (optional) | 33 |
| DHT22 #1 data | 4 |
| DHT22 #2 data | 23 |
| DHT22 power reset | 16 |

Details, constraints and the reset circuit: [docs/pinning.md](docs/pinning.md).

## Build

```bash
./scripts/install_arduino_cli.sh --with-esp32   # arduino-cli + esp32 core + libraries
cp Sensor/secrets.h.example Sensor/secrets.h    # edit WiFi credentials + UDP targets
./scripts/compile.sh                            # compile
./scripts/compile.sh --upload -p /dev/ttyUSB0   # compile and flash
```

VS Code: `Ctrl+Shift+B` runs `Arduino: Compile` from `.vscode/tasks.json`; the
further tasks compile clean and upload.

Board: `esp32:esp32:esp32` (ESP32 Dev Module). Do **not** select a WROVER/uPesy
variant, that enables PSRAM and logs `quad_psram: PSRAM ID read error` on every
boot.

Libraries: `Adafruit NeoPixel`. The DHT22 is bit banged in `Sensor/DhtReader.ino`
on purpose - see [Sensor lockup recovery](#sensor-lockup-recovery).

## Protocol

Every datagram is one line of `;` separated `KEY=VALUE` pairs on **UDP port
22000**:

```
TIME=650922;SEQ=161;NAME=balcony;MAC=D8:BC:38:FA:EF:20;IP=192.168.1.137;ACTION=SensorReading;SENSOR=0;TEMP=21.30;HUM=45.60;VALID=1
TIME=650922;SEQ=162;NAME=balcony;MAC=D8:BC:38:FA:EF:20;IP=192.168.1.137;ACTION=Log;LEVEL=INFO;MSG=alive name=balcony uptime=650 rssi=-58 power_cycles=0
```

- `NAME` is the configurable device name (see [Web configuration](#web-configuration)).
- `TIME` is the uptime in milliseconds, the server timestamps on receipt.
- One `SensorReading` is sent per valid sensor every `SEND_INTERVAL_MS`
  (default 10 s), plus a `Log` heartbeat with uptime, RSSI, the UDP target
  count and the number of send failures. A failed read is reported as a `Log`
  warning instead of a reading.
- The first message is sent immediately after connecting, and every send is
  logged at `DEBUG` level on the serial console (`sent reading ...`,
  `sent log: alive ...`). If a datagram cannot be queued or transmitted,
  `beginPacket failed` / `endPacket failed` is printed with the target.
- `Data` messages go to the subnet broadcast address.

## Debug output

Serial console at 115200 baud:

```bash
./tools/serial_monitor.py            # dump the console
./tools/serial_monitor.py --reset    # reboot and capture the boot log
```

Log lines are `[LEVEL] message` on serial and `INFO`/`WARN`/`ERROR` are
additionally sent as `ACTION=Log` once WiFi is connected. `DEBUG` stays on the
serial console unless `LOG_DEBUG_OVER_UDP` is enabled in `Sensor/SensorConfig.h`.

## Web configuration

The device serves a status page and accepts configuration over HTTP on port 80:

| Endpoint | Purpose |
|----------|---------|
| `GET /` | status page: device, sensors, UDP targets, WLANs, add/remove forms |
| `GET /status` | the same state as JSON, for scripts |
| `GET /config` | config actions, answers `303` back to `/` |

### Maintenance mode

The page uses the full browser width; the action cards flow into as many
columns as fit.

The page opens **read-only**. Every config button is disabled until maintenance
mode is switched on with **unlock** in the top right corner. It switches itself
off again after 10 minutes, so it cannot stay open by accident. The check is
also enforced server-side: `/config` refuses every action except the maintenance
toggle while the mode is off.

### Temperature calibration

Each sensor can be calibrated against a reference measurement:

1. Measure the real temperature next to the sensor.
2. Enter it in the *reference* column of that sensor.

The firmware takes the current raw reading, stores `offset = reference - raw`
in NVS and adds it to every later reading. Temperature values on the page, in
`/status` and in the UDP datagrams are the corrected ones; the raw value stays
visible next to the offset. **Set reference** / **clear** are the two actions.

```
/config?SetRef=0&RefValue=21.5
/config?ClearRef=0
```

### Password

Optionally protect the page with HTTP basic auth (user `admin`):

```
/config?SetPassword=<password>
/config?ClearPassword=1
```

Only a SHA-256 hash is stored in NVS. The protection is basic auth over plain
HTTP: it keeps casual visitors out of the config, it does not stop anyone who
can sniff the LAN. Without a password the page is open to everyone in the
network, which is why maintenance mode exists.

```
http://192.168.1.166/

http://192.168.1.166/config?SetName=balcony
http://192.168.1.166/config?EnableSensor=0
http://192.168.1.166/config?DisableSensor=1

http://192.168.1.166/config?AddTargetIP=192.168.1.19
http://192.168.1.166/config?DelTargetIP=192.168.1.19
http://192.168.1.166/config?AddWlanSsid=MyWiFi&AddWlanPass=secret
http://192.168.1.166/config?AddWlan=MyWiFi%7Csecret
http://192.168.1.166/config?DelWlan=MyWiFi

curl -s http://192.168.1.166/status | python3 -m json.tool
```

- The **device name** is sent as `NAME=` in every datagram. Precedence: name set
  over HTTP, then `SENSOR_NAME` from `secrets.h`, then the MAC address.
- **Sensors can be enabled/disabled** at runtime. `SENSOR_COUNT` in
  `SensorConfig.h` is the compile time maximum; a disabled sensor is not read at
  all, so it produces no warnings and does not paint the LED magenta. This
  replaces recompiling with `SENSOR_COUNT = 1`.
- Runtime entries are stored in NVS (`Preferences`, namespace `sensor`) and
  survive a reboot; max 8 WLANs and 8 targets.
- Entries from `Sensor/secrets.h` are compile time and read-only, they show up
  as `compiled` in the page.
- A target added while connected takes effect immediately; a WLAN is used on the
  next connect attempt.
- The browser's IP is **not** added automatically - configure it explicitly.
- Without a configured password the page is open; maintenance mode prevents
  accidental changes, not deliberate ones.

Cost of the whole feature: ~57 KB flash and ~0.5 KB static RAM (plus ~4 KB heap
per active HTTP request).

## Local listener (no broker needed)

`tools/sensor_listener.py` verifies the firmware without any server:

```bash
./tools/sensor_listener.py                    # writes sensor_readings.csv + sensor.log
./tools/sensor_listener.py --raw              # print every datagram before parsing
./tools/sensor_listener.py --quiet            # no per datagram output
./tools/sensor_listener.py --port 22000 --csv /tmp/readings.csv
```

The listener prints its local addresses and a firewall reminder on startup, and
reports datagrams whose action it does not know instead of dropping them
silently.

### Nothing arrives on the PC

The firmware reports every send on the serial console, so compare the two sides:

```bash
# on the PC: do the datagrams reach the interface at all?
sudo tcpdump -ni any udp port 22000
```

- `sent ...` lines on serial and nothing in tcpdump: the packet is lost on the
  way - firewall on the PC (`sudo ufw allow 22000/udp`), or the AP blocks
  client-to-client traffic.
- nothing in tcpdump but no `failed` line either: the sensor is not connected to
  the WiFi you think, check `wifi: <ip>` and `broadcast: <ip>`.
- `beginPacket failed` / `endPacket failed` on serial: the target list is
  invalid, compare it with the listener's `local address` output.

## Configuration

Compile time settings live in `Sensor/SensorConfig.h` (pins, intervals, sensor
count). The bootstrap WiFi credentials and UDP targets come from
`Sensor/secrets.h`, which is git-ignored; `Sensor/secrets.h.example` is the
template. Everything else is added at runtime over HTTP (see
[Web configuration](#web-configuration)) and stored in NVS.

```cpp
constexpr WifiCredential WIFI_NETWORKS[] = {
  { "MyWiFi", "secret" },
};

// unicast targets on top of the broadcast address
const char *const SERVER_TARGETS[] = {
  "192.168.1.10",
};
```

If only one DHT22 is wired you do not need to recompile: disable the missing one
over HTTP (`/config?DisableSensor=1`), it is stored in NVS. `SENSOR_COUNT` in
`SensorConfig.h` only sets how many sensors the firmware knows about, and
`SENSOR_LABELS` gives them a label for the status page.

## Sensor lockup recovery

The DHT22 occasionally stops answering and only recovers after a power cycle
(same problem as in `../pi_sensor`). After `DHT_FAILURES_BEFORE_RESET` failed
reads in a row the firmware switches `PIN_DHT_POWER` off for
`DHT_POWER_OFF_MS`, turns it back on, waits `DHT_POWER_ON_SETTLE_MS` and
resumes sampling. The number of power cycles is part of the heartbeat log line.

A sensor that never answered since boot is treated as "not connected": after
`DHT_NEVER_ANSWERED_READS` attempts it is disabled and only re-probed every
`DHT_REPROBE_MS` (5 min), so an unwired second sensor neither interrupts the
working one nor floods the log and the UDP link. A sensor that worked before is
power cycled instead.

### Diagnosing a failing read

The first failure of a run logs the plain reason, every retry adds the measured
timings, so it is visible whether the sensor is missing, the line is marginal or
the data is corrupted:

```
sensor 1 read failed (1/4): no response (check wiring and the 4.7-10 kOhm pullup)
sensor 1 read failed (2/4): no response, line stayed high for 301 us after the start signal
sensor 0 read failed (2/4): checksum mismatch got 0x2A expected 0x3C, bit timing margin 3 us
sensor 0 read failed (3/4): timeout in the middle of the transfer at bit 17 (bit high pulse), 17 bits received, 151 us
sensor 0 read failed (2/4): response pulses too long, response high pulse was longer than 150 us (weak pullup, long wire?)
```

| Field | Meaning |
|-------|---------|
| `line stayed high for N us` | the sensor never answered at all |
| `response ... pulse` | it answered, but the start/response pulses are too long |
| `at bit N (<phase>)` | the transfer broke off; `bit high/low pulse` says which half |
| `bit timing margin N us` | closest a bit came to the 0/1 threshold - small means smeared pulses (weak pullup, long/loose wire, capacitance) |
| `checksum mismatch got/expected` | 40 bits arrived but corrupted |

The same text, plus `response_us`, `min_margin_us` and `failed_bit`, is shown on
the status page column *detail* and in `/status`.

When a sensor comes back, the downtime and the number of power cycles it took
are logged:

```
sensor 0 recovered after 810 s and 69 power cycle(s)
```

If cycling does not help, that is reported too - it means the switch is not
cutting the supply:

```
sensor 0: still silent after 4 power cycles - the power switch may not actually cut the sensor supply
```

`/config?PowerCycle=1` triggers a power cycle immediately, so the supply can be
measured with a multimeter while it happens. While a sensor is down, the status
page shows how long and how many cycles it has taken.

### Why the DHT22 is read by hand

The Adafruit DHT library uses a cycle counter timeout calibrated for AVR. On an
ESP32 the loop body of `expectPulse()` is roughly 30x slower than the assumed
one cycle, so a sensor that does not answer keeps the CPU inside
`noInterrupts()` for up to ~20 seconds per failed read. That trips the ESP32
interrupt watchdog and reboots the board - visible as
`reset reason: interrupt watchdog` with no UDP traffic, because the reboot
happens before the first message is sent.

`Sensor/DhtReader.ino` implements the 40 bit transaction with microsecond
timeouts instead: a missing sensor aborts after ~200 us, a half finished
transfer after a few milliseconds.
